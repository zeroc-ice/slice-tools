// Copyright (c) ZeroC, Inc.

#include "LanguageServer.h"
#include "Formatter.h"
#include "Ice/FileUtil.h"
#include "Slice/DocCommentParser.h"
#include "Slice/Preprocessor.h"
#include "Slice/Util.h"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <ranges>
#include <set>
#include <sstream>
#include <stdexcept>

using namespace std;
using namespace Slice;
using namespace IceLanguageServer;

namespace
{
    // JSON-RPC and LSP error codes.
    constexpr int ParseError = -32700;
    constexpr int InvalidRequest = -32600;
    constexpr int MethodNotFound = -32601;
    constexpr int InternalError = -32603;
    constexpr int ServerNotInitialized = -32002;
    constexpr int RequestFailed = -32803;

    // A request failure, sent to the client as the response's error.
    struct ResponseError
    {
        int code;
        string message;
    };

    // The LSP MessageType value of an informational message.
    constexpr int MessageInfo = 3;

    // The LSP FileChangeType value of a deleted file.
    constexpr int FileDeleted = 3;

    // The LSP TextDocumentSyncKind value for a server that gets a document's whole text with each change.
    constexpr int SyncFull = 1;

    // Returns the LSP DiagnosticSeverity value of @p severity.
    int lspSeverity(Diagnostic::Severity severity)
    {
        switch (severity)
        {
            case Diagnostic::Severity::Error:
                return 1;
            case Diagnostic::Severity::Warning:
                return 2;
        }
        return 1; // Unreachable, for compilers that don't see that the switch names every severity.
    }

    // Formats doc comments as Markdown, the format editors render in hovers.
    class MarkdownDocCommentFormatter final : public DocCommentFormatter
    {
        string formatLink(const string& rawLink, const ContainedPtr&, const SyntaxTreeBasePtr&) final
        {
            return formatCode(rawLink);
        }
    };

    string joinLines(const StringList& lines)
    {
        string result;
        for (const auto& line : lines)
        {
            if (!result.empty())
            {
                result += '\n';
            }
            result += line;
        }
        return result;
    }

    string renderHover(const ContainedPtr& contained)
    {
        string hover = "```ice\n" + contained->kindOf() + ' ' + contained->scoped() + "\n```\n";
        const auto& doc = contained->docComment();
        if (!doc)
        {
            return hover;
        }
        if (doc->isDeprecated())
        {
            hover += "\n**Deprecated** " + joinLines(doc->deprecated()) + '\n';
        }
        if (!doc->overview().empty())
        {
            hover += '\n' + joinLines(doc->overview()) + '\n';
        }
        for (const auto& [name, description] : doc->parameters())
        {
            hover += "\n*@param* `" + name + "` — " + joinLines(description);
        }
        if (!doc->returns().empty())
        {
            hover += "\n\n*@return* — " + joinLines(doc->returns());
        }
        for (const auto& [name, description] : doc->exceptions())
        {
            hover += "\n\n*@throws* `" + name + "` — " + joinLines(description);
        }
        if (!doc->remarks().empty())
        {
            hover += "\n\n" + joinLines(doc->remarks());
        }
        for (const auto& link : doc->seeAlso())
        {
            hover += "\n\n*@see* " + link;
        }
        return hover;
    }

    // Collects every named definition, including those in included files. A forward declaration stands in for a
    // class or interface that the file and the files it includes don't define.
    class DefinitionCollector final : public ParserVisitor
    {
    public:
        bool visitModuleStart(const ModulePtr& p) final { return add(p); }
        bool visitClassDefStart(const ClassDefPtr& p) final { return add(p); }
        bool visitInterfaceDefStart(const InterfaceDefPtr& p) final { return add(p); }
        bool visitExceptionStart(const ExceptionPtr& p) final { return add(p); }
        bool visitStructStart(const StructPtr& p) final { return add(p); }
        void visitDataMember(const DataMemberPtr& p) final { add(p); }
        void visitSequence(const SequencePtr& p) final { add(p); }

        void visitClassDecl(const ClassDeclPtr& p) final
        {
            if (!p->definition())
            {
                add(p);
                definitions.back().isForwardDeclaration = true;
            }
        }

        void visitInterfaceDecl(const InterfaceDeclPtr& p) final
        {
            if (!p->definition())
            {
                add(p);
                definitions.back().isForwardDeclaration = true;
            }
        }

        void visitDictionary(const DictionaryPtr& p) final { add(p); }
        void visitConst(const ConstPtr& p) final { add(p); }

        void visitOperation(const OperationPtr& p) final
        {
            add(p);
            // Operations don't visit their parameters.
            for (const auto& parameter : p->parameters())
            {
                add(parameter);
            }
        }

        void visitEnum(const EnumPtr& p) final
        {
            add(p);
            // Enums don't visit their enumerators.
            for (const auto& enumerator : p->enumerators())
            {
                add(enumerator);
            }
        }

        [[nodiscard]] bool shouldVisitIncludedDefinitions() const final { return true; }

        vector<LanguageServer::Definition> definitions;

    private:
        bool add(const ContainedPtr& p)
        {
            SourceSpan span = p->span();
            // The span names the file as the preprocessor did, which can be a relative path.
            span.filename = p->definitionContext()->resolvedFilename();
            definitions.push_back({p->scoped(), std::move(span), renderHover(p)});
            return true;
        }
    };

    // Returns whether the index leaves out the files under a directory named @p name: hidden directories, such as
    // '.git', and installed packages hold copies of other projects' files.
    bool isUnindexedDirectory(string_view name) { return name.starts_with('.') || name == "node_modules"; }

    // Converts a UTF-8 path to a filesystem path. On Windows, a filesystem path built from a narrow string takes it
    // to be in the system code page.
    filesystem::path toFilesystemPath(const string& path) { return IceInternal::streamFilename(path); }

    // Converts a filesystem path to a UTF-8 path.
    string toUtf8Path(const filesystem::path& path)
    {
        u8string utf8 = path.u8string();
        return {utf8.begin(), utf8.end()};
    }

    // Returns how many leading directories the files @p a and @p b share.
    size_t sharedDirectories(const filesystem::path& a, const filesystem::path& b)
    {
        filesystem::path aDirectory = a.parent_path();
        filesystem::path bDirectory = b.parent_path();
        auto mismatch = std::mismatch(aDirectory.begin(), aDirectory.end(), bDirectory.begin(), bDirectory.end());
        return static_cast<size_t>(distance(aDirectory.begin(), mismatch.first));
    }

    int hexValue(char c)
    {
        if (c >= '0' && c <= '9')
        {
            return c - '0';
        }
        if (c >= 'a' && c <= 'f')
        {
            return c - 'a' + 10;
        }
        if (c >= 'A' && c <= 'F')
        {
            return c - 'A' + 10;
        }
        return -1;
    }

    // Converts a 'file' URI to a path, such as 'file:///c%3A/a.ice' to 'c:/a.ice', and a URI with a server, such as
    // 'file://server/share/a.ice', to a UNC path, '//server/share/a.ice'.
    string uriToPath(string_view uri)
    {
        constexpr string_view scheme = "file://";
        string_view server;
        if (uri.starts_with(scheme))
        {
            uri.remove_prefix(scheme.size());
            server = uri.substr(0, uri.find('/'));
            uri.remove_prefix(server.size());
        }

        string path;
        for (size_t i = 0; i < uri.size(); ++i)
        {
            if (uri[i] == '%' && i + 2 < uri.size() && hexValue(uri[i + 1]) >= 0 && hexValue(uri[i + 2]) >= 0)
            {
                path += static_cast<char>(hexValue(uri[i + 1]) * 16 + hexValue(uri[i + 2]));
                i += 2;
            }
            else
            {
                path += uri[i];
            }
        }

        if (!server.empty())
        {
            return "//" + string{server} + path;
        }

        // A Windows path keeps its drive letter but loses the slash before it.
        if (path.size() >= 3 && path[0] == '/' && isalpha(static_cast<unsigned char>(path[1])) && path[2] == ':')
        {
            path.erase(0, 1);
        }
        return path;
    }

    // Converts a path to a 'file' URI. libSlice resolves symbolic links in the paths it reports, as mcpp does, so a
    // file the editor reaches through a symbolic link gets a URI of its own: Go to Definition opens it in a second tab,
    // and its diagnostics appear twice when the editor also has it open.
    string pathToUri(string_view path)
    {
        string normalized{path};
        replace(normalized.begin(), normalized.end(), '\\', '/');

        // A UNC path, '//server/share/a.ice', already starts with the URI's '//server', and a Windows path, 'c:/a.ice',
        // needs a '/' before its drive letter.
        string uri = "file:";
        if (!normalized.starts_with("//"))
        {
            uri += normalized.starts_with('/') ? "//" : "///";
        }
        for (char c : normalized)
        {
            if (isalnum(static_cast<unsigned char>(c)) || string_view{"-._~/"}.find(c) != string_view::npos)
            {
                uri += c;
            }
            else
            {
                auto byte = static_cast<unsigned char>(c);
                uri += '%';
                uri += "0123456789ABCDEF"[byte >> 4];
                uri += "0123456789ABCDEF"[byte & 0xF];
            }
        }
        return uri;
    }

    // Returns the lines of the file @p path, without their line terminators, or no lines if it can't be read.
    vector<string> readLines(istream& in)
    {
        vector<string> lines;
        string line;
        while (getline(in, line))
        {
            if (!line.empty() && line.back() == '\r')
            {
                line.pop_back();
            }
            lines.push_back(std::move(line));
        }
        return lines;
    }

    // Returns the text of the line at the 0-based index @p line, or an empty string if there's no such line.
    vector<string> readLines(const string& path)
    {
        ifstream in{IceInternal::streamFilename(path)};
        return readLines(in);
    }

    string_view lineText(const vector<string>& lines, int line)
    {
        return line >= 0 && static_cast<size_t>(line) < lines.size() ? string_view{lines[static_cast<size_t>(line)]}
                                                                     : string_view{};
    }

    // LSP positions count UTF-16 code units; UTF-8 continuation bytes count as nothing, 4-byte sequences as two.
    int utf16Length(string_view text)
    {
        int length = 0;
        for (char c : text)
        {
            auto byte = static_cast<unsigned char>(c);
            if ((byte & 0xC0) != 0x80)
            {
                length += byte >= 0xF0 ? 2 : 1;
            }
        }
        return length;
    }

    size_t utf16ToByteOffset(string_view text, int character)
    {
        size_t offset = 0;
        while (offset < text.size() && character > 0)
        {
            character -= utf16Length(text.substr(offset, 1));
            offset++;
            while (offset < text.size() && (static_cast<unsigned char>(text[offset]) & 0xC0) == 0x80)
            {
                offset++;
            }
        }
        return offset;
    }

    JsonObject position(int line, int character) { return {{"line", line}, {"character", character}}; }

    // Returns the range that @p span covers in a file with the given @p lines. An empty span, such as the span of a
    // preprocessor diagnostic, covers the text of its line, and a span with no line covers the text of the first line.
    JsonObject range(const vector<string>& lines, const SourceSpan& span)
    {
        int firstLine = max(span.firstLine - 1, 0);
        string_view firstText = lineText(lines, firstLine);
        if (span.firstLine == span.lastLine && span.firstColumn == span.lastColumn)
        {
            size_t start = firstText.find_first_not_of(" \t");
            int startCharacter = start == string::npos ? 0 : static_cast<int>(start);
            return {
                {"start", position(firstLine, startCharacter)},
                {"end", position(firstLine, utf16Length(firstText))}};
        }

        int lastLine = span.lastLine - 1;
        string_view lastText = lineText(lines, lastLine);
        auto character = [](string_view text, int column)
        { return utf16Length(text.substr(0, static_cast<size_t>(column))); };
        return {
            {"start", position(firstLine, character(firstText, span.firstColumn))},
            {"end", position(lastLine, character(lastText, span.lastColumn))}};
    }

    // Returns the scope, such as '::Ice', that encloses the byte at @p offset of line @p line, from the braces in the
    // text before it.
    string enclosingScope(const vector<string>& lines, size_t line, size_t offset)
    {
        static const set<string_view> scopeKeywords{"module", "class", "interface", "struct", "exception", "enum"};
        auto isNameChar = [](char c) { return isalnum(static_cast<unsigned char>(c)) || c == '_' || c == ':'; };

        vector<string> scopes;
        string name;
        bool nameIsNext = false;
        bool inComment = false;
        for (size_t i = 0; i <= line && i < lines.size(); ++i)
        {
            string_view text = lines[i];
            if (i == line)
            {
                text = text.substr(0, offset);
            }
            size_t pos = 0;
            while (pos < text.size())
            {
                string_view rest = text.substr(pos);
                if (inComment)
                {
                    size_t end = rest.find("*/");
                    if (end == string_view::npos)
                    {
                        break;
                    }
                    inComment = false;
                    pos += end + 2;
                }
                else if (rest.starts_with("//"))
                {
                    break;
                }
                else if (rest.starts_with("/*"))
                {
                    inComment = true;
                    pos += 2;
                }
                else if (rest[0] == '"')
                {
                    // Skip a string literal, which can hold a brace.
                    pos++;
                    while (pos < text.size() && text[pos] != '"')
                    {
                        pos += text[pos] == '\\' ? size_t{2} : size_t{1};
                    }
                    pos++;
                }
                else if (isNameChar(rest[0]))
                {
                    size_t length = 1;
                    while (length < rest.size() && isNameChar(rest[length]))
                    {
                        length++;
                    }
                    string_view word = rest.substr(0, length);
                    if (nameIsNext)
                    {
                        name = word;
                        nameIsNext = false;
                    }
                    else if (scopeKeywords.contains(word))
                    {
                        nameIsNext = true;
                    }
                    pos += length;
                }
                else
                {
                    if (rest[0] == '{')
                    {
                        scopes.push_back(name);
                    }
                    else if (rest[0] == '}' && !scopes.empty())
                    {
                        scopes.pop_back();
                    }
                    pos++;
                }
            }
        }

        string scope;
        for (const auto& scopeName : scopes)
        {
            scope += "::" + scopeName;
        }
        return scope;
    }

    // Returns whether @p scoped is @p name with one more scope before its last identifier, as '::B::Color::Red' is for
    // '::B::Red'.
    bool hasOneMoreScope(string_view scoped, string_view name)
    {
        size_t separator = name.rfind("::");
        string_view scope = name.substr(0, separator + 2);
        string_view identifier = name.substr(separator);
        if (scoped.size() <= scope.size() + identifier.size() || !scoped.starts_with(scope) ||
            !scoped.ends_with(identifier))
        {
            return false;
        }
        string_view added = scoped.substr(scope.size(), scoped.size() - scope.size() - identifier.size());
        return added.find("::") == string_view::npos;
    }

    // Returns the identifier at @p character with the scopes before it: 'Ice::Identity' on 'Identity' in
    // 'Ice::Identity', and 'Ice' on 'Ice'.
    string identifierAt(string_view line, int character)
    {
        auto isIdentifierChar = [](char c) { return isalnum(static_cast<unsigned char>(c)) || c == '_'; };
        size_t offset = utf16ToByteOffset(line, character);
        size_t start = offset;
        while (start > 0 && (isIdentifierChar(line[start - 1]) || line[start - 1] == ':'))
        {
            start--;
        }
        size_t end = offset;
        while (end < line.size() && isIdentifierChar(line[end]))
        {
            end++;
        }
        string_view identifier = line.substr(start, end - start);
        while (identifier.ends_with(':'))
        {
            identifier.remove_suffix(1);
        }
        return string{identifier};
    }
}

LanguageServer::LanguageServer(function<void(const JsonValue&)> send) : _send(std::move(send)) {}

void
LanguageServer::handle(string_view content)
{
    JsonValue message;
    try
    {
        message = JsonValue::parse(content);
    }
    catch (const runtime_error& ex)
    {
        // The id of a message that can't be parsed is unknown, so JSON-RPC has the response carry a null id.
        JsonObject error{{"code", ParseError}, {"message", ex.what()}};
        _send(JsonObject{{"jsonrpc", "2.0"}, {"id", nullptr}, {"error", error}});
        return;
    }

    // A message with no method is a response. The server's only requests are for its configuration, and only the
    // response to the latest one counts.
    if (message["method"].isNull())
    {
        if (_configurationRequestId != 0 && message["id"].asInt() == _configurationRequestId)
        {
            applyConfiguration(message["result"].asArray());
        }
        return;
    }

    const string& method = message["method"].asString();
    const JsonValue& id = message["id"];
    if (id.isNull())
    {
        handleNotification(method, message["params"]);
        return;
    }

    JsonObject response{{"jsonrpc", "2.0"}, {"id", id}};
    try
    {
        response["result"] = handleRequest(method, message["params"]);
    }
    catch (const ResponseError& error)
    {
        response["error"] = JsonObject{{"code", error.code}, {"message", error.message}};
    }
    catch (const exception& ex)
    {
        response["error"] = JsonObject{{"code", InternalError}, {"message", ex.what()}};
    }
    _send(response);
}

JsonValue
LanguageServer::handleRequest(const string& method, const JsonValue& params)
{
    if (_state == State::ShutDown)
    {
        throw ResponseError{InvalidRequest, "the server is shutting down"};
    }
    if (method == "initialize")
    {
        if (_state != State::NotInitialized)
        {
            throw ResponseError{InvalidRequest, "the server is already initialized"};
        }
        _state = State::Running;
        for (const auto& directory : params["initializationOptions"]["includeDirectories"].asArray())
        {
            _builtInIncludeDirectories.push_back(directory.asString());
        }
        // Until the client gives its settings, only the built-in directories are searched.
        _includeDirectories = _builtInIncludeDirectories;
        for (const auto& folder : params["workspaceFolders"].asArray())
        {
            _workspaceFolders.push_back({folder["uri"].asString(), _builtInIncludeDirectories});
        }
        _clientHasConfiguration = params["capabilities"]["workspace"]["configuration"].asBool();

        JsonObject sync{{"openClose", true}, {"change", SyncFull}, {"save", true}};
        JsonObject workspaceFolders{{"supported", true}, {"changeNotifications", true}};
        JsonObject capabilities{
            {"textDocumentSync", sync},
            {"hoverProvider", true},
            {"definitionProvider", true},
            {"documentFormattingProvider", true},
            {"workspace", JsonObject{{"workspaceFolders", workspaceFolders}}}};
        JsonObject serverInfo{{"name", "ice-language-server"}, {"version", ICE_LANGUAGE_SERVER_VERSION}};
        return JsonObject{{"capabilities", capabilities}, {"serverInfo", serverInfo}};
    }
    if (_state == State::NotInitialized)
    {
        throw ResponseError{ServerNotInitialized, "the server is not initialized"};
    }
    if (method == "shutdown")
    {
        _state = State::ShutDown;
        return nullptr;
    }
    if (method == "textDocument/hover")
    {
        const Definition* definition = findDefinition(params);
        if (!definition)
        {
            return nullptr;
        }
        return JsonObject{{"contents", JsonObject{{"kind", "markdown"}, {"value", definition->hover}}}};
    }
    if (method == "textDocument/definition")
    {
        const Definition* definition = findDefinition(params);
        if (!definition)
        {
            return nullptr;
        }
        const string& file = definition->span.filename;
        return JsonObject{{"uri", pathToUri(file)}, {"range", range(readLines(file), definition->span)}};
    }
    if (method == "textDocument/formatting")
    {
        return format(params["textDocument"]["uri"].asString());
    }
    throw ResponseError{MethodNotFound, "unsupported method '" + method + "'"};
}

void
LanguageServer::handleNotification(const string& method, const JsonValue& params)
{
    if (method == "exit")
    {
        _exitCode = _state == State::ShutDown ? 0 : 1;
        return;
    }
    // The protocol has a server drop every other notification that arrives before 'initialize'.
    if (_state == State::NotInitialized)
    {
        return;
    }

    if (method == "initialized")
    {
        JsonObject message{{"type", MessageInfo}, {"message", "Ice Language Server has fully initialized."}};
        _send(JsonObject{{"jsonrpc", "2.0"}, {"method", "window/logMessage"}, {"params", message}});
        requestConfiguration();
        return;
    }
    if (method == "workspace/didChangeConfiguration")
    {
        requestConfiguration();
        return;
    }
    if (method == "workspace/didChangeWatchedFiles")
    {
        for (const auto& change : params["changes"].asArray())
        {
            const string& changedUri = change["uri"].asString();
            if (change["type"].asInt() == FileDeleted)
            {
                _index.erase(uriToPath(changedUri));
            }
            else
            {
                indexFile(changedUri);
            }
        }
        // Open documents can include the files that changed.
        for (const auto& [openUri, _] : _documents)
        {
            compile(openUri);
        }
        return;
    }
    if (method == "workspace/didChangeWorkspaceFolders")
    {
        for (const auto& removed : params["event"]["removed"].asArray())
        {
            erase_if(
                _workspaceFolders,
                [&removed](const WorkspaceFolder& folder) { return folder.uri == removed["uri"].asString(); });
        }
        for (const auto& added : params["event"]["added"].asArray())
        {
            _workspaceFolders.push_back({added["uri"].asString(), _builtInIncludeDirectories});
        }
        requestConfiguration();
        return;
    }

    const string& uri = params["textDocument"]["uri"].asString();
    if (method == "textDocument/didOpen")
    {
        _documents[uri].text = params["textDocument"]["text"].asString();
        compile(uri);
    }
    else if (method == "textDocument/didChange")
    {
        // The server asks for each change to carry the document's whole text, so the last change is its text.
        const JsonArray& changes = params["contentChanges"].asArray();
        if (!changes.empty())
        {
            _documents[uri].text = changes.back()["text"].asString();
        }
    }
    else if (method == "textDocument/didSave")
    {
        indexFile(uri);
        // Other open documents can include the saved file, so every open document is compiled again.
        for (const auto& [openUri, _] : _documents)
        {
            compile(openUri);
        }
    }
    else if (method == "textDocument/didClose")
    {
        close(uri);
    }
    // Other notifications, such as '$/cancelRequest', need no action.
}

vector<LanguageServer::Definition>
LanguageServer::definitionsOf(const string& uri, vector<Diagnostic>& diagnostics) const
{
    string path = uriToPath(uri);
    auto diagnosticHandler = [&diagnostics](const Diagnostic& diagnostic) { diagnostics.push_back(diagnostic); };

    vector<Definition> definitions;
    try
    {
        const vector<string>& directories = includeDirectories(uri);
        vector<string> args;
        args.reserve(directories.size());
        for (const auto& directory : directories)
        {
            args.push_back("-I" + Preprocessor::normalizeIncludePath(directory));
        }
        Preprocessor preprocessor{path, args, diagnosticHandler};
        FILE* preprocessed = preprocessor.preprocess("-D__ICE_LANGUAGE_SERVER__");
        if (preprocessed)
        {
            UnitPtr unit = Unit::createUnit("", {.diagnosticHandler = diagnosticHandler});
            unit->parse(path, preprocessed, false);
            MarkdownDocCommentFormatter formatter;
            parseAllDocComments(unit, formatter);

            // A diagnostic names its file as the preprocessor did, which can be a relative path.
            for (auto& diagnostic : diagnostics)
            {
                if (DefinitionContextPtr dc = unit->findDefinitionContext(diagnostic.span.filename))
                {
                    diagnostic.span.filename = dc->resolvedFilename();
                }
            }

            DefinitionCollector collector;
            unit->visit(&collector);
            definitions = std::move(collector.definitions);
            unit->destroy();
        }
    }
    catch (const exception& ex)
    {
        diagnostics.push_back({Diagnostic::Severity::Error, SourceSpan{path}, ex.what()});
    }
    return definitions;
}

void
LanguageServer::compile(const string& uri)
{
    string path = uriToPath(uri);

    vector<Diagnostic> diagnostics;
    Document document;
    document.definitions = definitionsOf(uri, diagnostics);

    // The parser reports the file it was given by its canonical path, which can differ from the editor's.
    string canonicalPath = fullPath(path);
    map<string, vector<string>> fileLines;
    for (const auto& diagnostic : diagnostics)
    {
        const string& diagnosticFile = diagnostic.span.filename;
        string file = diagnosticFile.empty() || diagnosticFile == canonicalPath ? path : diagnosticFile;
        string fileUri = file == path ? uri : pathToUri(file);
        auto lines = fileLines.find(file);
        if (lines == fileLines.end())
        {
            lines = fileLines.emplace(file, readLines(file)).first;
        }
        document.diagnostics[fileUri].emplace_back(JsonObject{
            {"range", range(lines->second, diagnostic.span)},
            {"severity", lspSeverity(diagnostic.severity)},
            {"source", "slice"},
            {"message", diagnostic.message}});
    }

    // Republish the files this document reported in before or reports in now, and always the document itself.
    set<string> fileUris{uri};
    for (const auto& [fileUri, _] : _documents[uri].diagnostics)
    {
        fileUris.insert(fileUri);
    }
    for (const auto& [fileUri, _] : document.diagnostics)
    {
        fileUris.insert(fileUri);
    }
    document.text = std::move(_documents[uri].text);
    _documents[uri] = std::move(document);
    for (const auto& fileUri : fileUris)
    {
        publishDiagnostics(fileUri);
    }
}

void
LanguageServer::indexFile(const string& uri)
{
    // The index holds the files of the workspace folders, as indexWorkspace finds them.
    const WorkspaceFolder* folder = workspaceFolder(uri);
    if (!folder)
    {
        return;
    }
    string path = uriToPath(uri);
    string_view directories = string_view{path}.substr(uriToPath(folder->uri).size());
    size_t lastSlash = directories.rfind('/');
    directories = directories.substr(0, lastSlash == string_view::npos ? 0 : lastSlash);
    for (auto directory : views::split(directories, '/'))
    {
        if (isUnindexedDirectory(string_view{directory.begin(), directory.end()}))
        {
            return;
        }
    }

    vector<Diagnostic> diagnostics;
    vector<Definition> definitions = definitionsOf(uri, diagnostics);

    // The files this one includes are indexed on their own, and a forward declaration isn't a definition.
    string canonicalPath = fullPath(path);
    erase_if(
        definitions,
        [&canonicalPath](const Definition& definition)
        { return definition.isForwardDeclaration || definition.span.filename != canonicalPath; });
    _index[path] = std::move(definitions);
}

void
LanguageServer::indexWorkspace()
{
    _index.clear();
    for (const auto& folder : _workspaceFolders)
    {
        error_code error;
        filesystem::recursive_directory_iterator entry{
            toFilesystemPath(uriToPath(folder.uri)),
            filesystem::directory_options::skip_permission_denied,
            error};
        for (; !error && entry != filesystem::recursive_directory_iterator{}; entry.increment(error))
        {
            string name = toUtf8Path(entry->path().filename());
            // A broken symbolic link is no directory, and the walk goes on.
            error_code ignored;
            if (entry->is_directory(ignored))
            {
                if (isUnindexedDirectory(name))
                {
                    entry.disable_recursion_pending();
                }
            }
            else if (name.ends_with(".ice"))
            {
                indexFile(pathToUri(toUtf8Path(entry->path())));
            }
        }
    }
}

void
LanguageServer::close(const string& uri)
{
    auto it = _documents.find(uri);
    if (it == _documents.end())
    {
        return;
    }
    map<string, JsonArray> diagnostics = std::move(it->second.diagnostics);
    _documents.erase(it);
    for (const auto& [fileUri, _] : diagnostics)
    {
        publishDiagnostics(fileUri);
    }
}

// Publishes the diagnostics every open document reports in the file @p uri. Documents that include the same file
// report the same diagnostics in it, which are published once.
void
LanguageServer::publishDiagnostics(const string& uri)
{
    JsonArray diagnostics;
    set<string> published;
    for (const auto& [_, document] : _documents)
    {
        auto it = document.diagnostics.find(uri);
        if (it == document.diagnostics.end())
        {
            continue;
        }
        for (const auto& diagnostic : it->second)
        {
            if (published.insert(diagnostic.serialize()).second)
            {
                diagnostics.push_back(diagnostic);
            }
        }
    }
    _send(JsonObject{
        {"jsonrpc", "2.0"},
        {"method", "textDocument/publishDiagnostics"},
        {"params", JsonObject{{"uri", uri}, {"diagnostics", std::move(diagnostics)}}}});
}

const LanguageServer::Definition*
LanguageServer::findDefinition(const JsonValue& params)
{
    const string& uri = params["textDocument"]["uri"].asString();
    auto document = _documents.find(uri);
    if (document == _documents.end())
    {
        return nullptr;
    }

    const JsonValue& pos = params["position"];
    // The position counts lines in the editor's text, which has the edits that aren't saved yet.
    istringstream editorText{document->second.text};
    vector<string> lines = readLines(editorText);
    string_view line = lineText(lines, pos["line"].asInt());
    string identifier = identifierAt(line, pos["character"].asInt());
    if (identifier.empty() || identifier == "::")
    {
        return nullptr;
    }

    // The names the identifier can stand for, in the order the Slice compiler looks them up: a relative name such as
    // 'Ice::Identity' is looked up in the scope around it, then in each enclosing scope.
    vector<string> candidates;
    if (identifier.starts_with("::"))
    {
        candidates.push_back(identifier);
    }
    else
    {
        string scope = enclosingScope(
            lines,
            static_cast<size_t>(pos["line"].asInt()),
            utf16ToByteOffset(line, pos["character"].asInt()));
        while (true)
        {
            candidates.push_back(scope + "::" + identifier);
            if (scope.empty())
            {
                break;
            }
            scope.erase(scope.rfind("::"));
        }
    }

    // First what the document and the files it includes define.
    const vector<Definition>& definitions = document->second.definitions;
    const Definition* found = nullptr;
    for (const auto& candidate : candidates)
    {
        auto it = find_if(
            definitions.begin(),
            definitions.end(),
            [&candidate](const Definition& definition) { return definition.scoped == candidate; });
        if (it != definitions.end())
        {
            found = &*it;
            break;
        }
    }
    if (found && !found->isForwardDeclaration)
    {
        return found;
    }

    // Then the other files of the workspace. A forward declaration names the definition to look for.
    if (found)
    {
        candidates = {found->scoped};
    }
    string documentPath = uriToPath(uri);
    const Definition* indexed = findInIndex(candidates, documentPath);
    if (indexed && !filesystem::exists(toFilesystemPath(indexed->span.filename)))
    {
        // The client doesn't report the files of a directory that is deleted or renamed, so the index is rebuilt
        // when it names a file that is gone.
        indexWorkspace();
        indexed = findInIndex(candidates, documentPath);
    }
    if (indexed)
    {
        return indexed;
    }
    if (found)
    {
        return found;
    }

    // Last, a name declared one scope further in: an enumerator, which can be named without its enumeration, and a
    // parameter, which its operation scopes. Operations often share a parameter name, so one declared on this line
    // wins.
    string canonicalPath = fullPath(documentPath);
    int cursorLine = pos["line"].asInt() + 1;
    for (const auto& candidate : candidates)
    {
        const Definition* first = nullptr;
        for (const auto& definition : definitions)
        {
            if (!hasOneMoreScope(definition.scoped, candidate))
            {
                continue;
            }
            if (definition.span.firstLine == cursorLine && definition.span.filename == canonicalPath)
            {
                return &definition;
            }
            if (!first)
            {
                first = &definition;
            }
        }
        if (first)
        {
            return first;
        }
    }
    return nullptr;
}

const LanguageServer::Definition*
LanguageServer::findInIndex(const vector<string>& names, const string& documentPath) const
{
    filesystem::path document = toFilesystemPath(documentPath);
    for (const auto& name : names)
    {
        // Several files can define the same name, as test directories do, and the one that shares the most
        // directories with the document wins.
        const Definition* nearest = nullptr;
        size_t nearestShared = 0;
        for (const auto& [file, fileDefinitions] : _index)
        {
            for (const auto& definition : fileDefinitions)
            {
                if (definition.scoped != name)
                {
                    continue;
                }
                size_t shared = sharedDirectories(document, toFilesystemPath(file));
                if (!nearest || shared > nearestShared)
                {
                    nearest = &definition;
                    nearestShared = shared;
                }
            }
        }
        if (nearest)
        {
            return nearest;
        }
    }
    return nullptr;
}

const LanguageServer::WorkspaceFolder*
LanguageServer::workspaceFolder(string_view uri) const
{
    // Paths are compared, since one path has several URIs: 'file:///c:/a' and 'file:///c%3A/a'.
    string path = uriToPath(uri);

    // Workspace folders can be nested, and the innermost one that holds the file wins.
    const WorkspaceFolder* innermost = nullptr;
    size_t innermostSize = 0;
    for (const auto& folder : _workspaceFolders)
    {
        string folderPath = uriToPath(folder.uri);
        // The path of a root folder, such as '/', ends with the slash that others need after them.
        bool holds = path.starts_with(folderPath) &&
                     (folderPath.ends_with('/') || string_view{path}.substr(folderPath.size()).starts_with('/'));
        if (holds && (!innermost || folderPath.size() > innermostSize))
        {
            innermost = &folder;
            innermostSize = folderPath.size();
        }
    }
    return innermost;
}

const vector<string>&
LanguageServer::includeDirectories(string_view uri) const
{
    const WorkspaceFolder* folder = workspaceFolder(uri);
    return folder ? folder->includeDirectories : _includeDirectories;
}

void
LanguageServer::requestConfiguration()
{
    if (!_clientHasConfiguration)
    {
        // The include directories are the ones the client gave at startup.
        indexWorkspace();
        return;
    }

    constexpr const char* section = "slice.ice.includeDirectories";
    JsonArray items;
    for (const auto& folder : _workspaceFolders)
    {
        items.emplace_back(JsonObject{{"scopeUri", folder.uri}, {"section", section}});
    }
    items.emplace_back(JsonObject{{"section", section}});

    _send(JsonObject{
        {"jsonrpc", "2.0"},
        {"id", ++_configurationRequestId},
        {"method", "workspace/configuration"},
        {"params", JsonObject{{"items", std::move(items)}}}});
}

void
LanguageServer::applyConfiguration(const JsonArray& settings)
{
    if (settings.size() != _workspaceFolders.size() + 1)
    {
        return;
    }

    // A relative directory is resolved against its workspace folder.
    for (size_t i = 0; i < _workspaceFolders.size(); ++i)
    {
        WorkspaceFolder& folder = _workspaceFolders[i];
        filesystem::path folderPath = toFilesystemPath(uriToPath(folder.uri));
        folder.includeDirectories.clear();
        for (const auto& directory : settings[i].asArray())
        {
            filesystem::path directoryPath = folderPath / toFilesystemPath(directory.asString());
            folder.includeDirectories.push_back(toUtf8Path(directoryPath.lexically_normal()));
        }
        folder.includeDirectories.insert(
            folder.includeDirectories.end(),
            _builtInIncludeDirectories.begin(),
            _builtInIncludeDirectories.end());
    }

    // Outside every workspace folder, there is no folder to resolve a relative directory against.
    _includeDirectories.clear();
    for (const auto& directory : settings.back().asArray())
    {
        if (toFilesystemPath(directory.asString()).is_absolute())
        {
            _includeDirectories.push_back(directory.asString());
        }
    }
    _includeDirectories.insert(
        _includeDirectories.end(),
        _builtInIncludeDirectories.begin(),
        _builtInIncludeDirectories.end());

    indexWorkspace();
    for (const auto& [uri, _] : _documents)
    {
        compile(uri);
    }
}

// Returns the edits that format the document @p uri: none when it is already formatted, and otherwise one edit that
// replaces its whole text.
JsonValue
LanguageServer::format(const string& uri) const
{
    auto document = _documents.find(uri);
    if (document == _documents.end())
    {
        return nullptr;
    }

    const string& text = document->second.text;
    string formatted;
    try
    {
        formatted = IceFmt::formatSlice(text);
    }
    catch (const IceFmt::SyntaxError& error)
    {
        throw ResponseError{RequestFailed, "line " + to_string(error.line) + ": " + error.what()};
    }
    if (formatted == text)
    {
        return JsonArray{};
    }

    // The text ends on the line after its last line feed.
    size_t lastLineFeed = text.rfind('\n');
    string_view lastLine = string_view{text}.substr(lastLineFeed == string::npos ? 0 : lastLineFeed + 1);
    int lastLineIndex = static_cast<int>(count(text.begin(), text.end(), '\n'));
    JsonObject whole{{"start", position(0, 0)}, {"end", position(lastLineIndex, utf16Length(lastLine))}};
    return JsonArray{JsonObject{{"range", whole}, {"newText", std::move(formatted)}}};
}
