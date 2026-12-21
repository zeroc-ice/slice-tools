// Copyright (c) ZeroC, Inc.

#include "LanguageServer.h"

#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <map>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

using namespace std;
using namespace IceLanguageServer;

namespace
{
    void check(bool condition, string_view what)
    {
        if (!condition)
        {
            cerr << "failed: " << what << endl;
            exit(EXIT_FAILURE);
        }
    }

    void checkEqual(const string& actual, const string& expected)
    {
        if (actual != expected)
        {
            cerr << "failed: got '" << actual << "', expected '" << expected << "'" << endl;
            exit(EXIT_FAILURE);
        }
    }

    // An editor with one workspace folder, the directory of the test files, and a server of its own.
    class Client
    {
    public:
        explicit Client(filesystem::path folder) : _folder(std::move(folder))
        {
            JsonArray folders{JsonObject{{"uri", uri("")}, {"name", "tests"}}};
            request("initialize", JsonObject{{"workspaceFolders", folders}, {"capabilities", JsonObject{}}});
            notify("initialized", JsonObject{});
        }

        // Opens a test file.
        void open(const string& file) { open(file, text(file)); }

        // Opens a document that the editor holds and no file does.
        void open(const string& file, const string& unsavedText)
        {
            JsonObject document{{"uri", uri(file)}, {"languageId", "ice"}, {"version", 1}, {"text", unsavedText}};
            notify("textDocument/didOpen", JsonObject{{"textDocument", document}});
            _editorText[file] = unsavedText;
        }

        // Types @p inserted at the start of an open document, without saving it.
        void insertAtStart(const string& file, const string& inserted)
        {
            _editorText[file] = inserted + _editorText[file];
            JsonArray changes{JsonObject{{"text", _editorText[file]}}};
            notify(
                "textDocument/didChange",
                JsonObject{
                    {"textDocument", JsonObject{{"uri", uri(file)}, {"version", 2}}},
                    {"contentChanges", changes}});
        }

        // Returns the text that formatting @p file replaces the document with, or an empty string if it changes
        // nothing.
        string format(const string& file)
        {
            JsonValue response =
                request("textDocument/formatting", JsonObject{{"textDocument", JsonObject{{"uri", uri(file)}}}});
            const JsonArray& edits = response["result"].asArray();
            return edits.empty() ? "" : edits[0]["newText"].asString();
        }

        // Returns the first line of the hover on @p word in the line of @p file that holds @p lineText, such as
        // 'struct ::A::Item', or an empty string if there's no hover.
        string hover(const string& file, string_view lineText, string_view word)
        {
            JsonValue response = request("textDocument/hover", positionOf(file, lineText, word));
            istringstream markdown{response["result"]["contents"]["value"].asString()};
            string fence;
            string firstLine;
            getline(markdown, fence);
            getline(markdown, firstLine);
            return firstLine;
        }

        // Returns where Go to Definition leads from @p word, as a file name and a 1-based line, such as 'Names.ice:5',
        // or an empty string if it leads nowhere.
        string definition(const string& file, string_view lineText, string_view word)
        {
            JsonValue response = request("textDocument/definition", positionOf(file, lineText, word));
            const string& target = response["result"]["uri"].asString();
            if (target.empty())
            {
                return "";
            }
            int line = response["result"]["range"]["start"]["line"].asInt() + 1;
            return target.substr(target.rfind('/') + 1) + ':' + to_string(line);
        }

        // Returns where Find References leads from @p word, declaration left out, as file names and 1-based lines in
        // the order the server gives them, such as 'Names.ice:11 Names.ice:16'.
        string references(const string& file, string_view lineText, string_view word)
        {
            JsonObject params = positionOf(file, lineText, word);
            params["context"] = JsonObject{{"includeDeclaration", false}};
            JsonValue response = request("textDocument/references", params);
            string found;
            for (const auto& location : response["result"].asArray())
            {
                const string& target = location["uri"].asString();
                int line = location["range"]["start"]["line"].asInt() + 1;
                found += (found.empty() ? "" : " ") + target.substr(target.rfind('/') + 1) + ':' + to_string(line);
            }
            return found;
        }

        // Returns the diagnostics the server last published for @p file.
        JsonArray diagnostics(const string& file)
        {
            JsonArray diagnostics;
            for (const auto& message : _received)
            {
                if (message["method"].asString() == "textDocument/publishDiagnostics" &&
                    message["params"]["uri"].asString() == uri(file))
                {
                    diagnostics = message["params"]["diagnostics"].asArray();
                }
            }
            return diagnostics;
        }

    private:
        // Sends a request and returns the server's response.
        JsonValue request(const string& method, const JsonValue& params)
        {
            int id = ++_lastId;
            _server.handle(JsonValue{JsonObject{{"jsonrpc", "2.0"}, {"id", id}, {"method", method}, {"params", params}}}
                               .serialize());
            for (const auto& message : _received)
            {
                if (message["method"].isNull() && message["id"].asInt() == id)
                {
                    return message;
                }
            }
            return nullptr;
        }

        void notify(const string& method, const JsonValue& params)
        {
            _server.handle(
                JsonValue{JsonObject{{"jsonrpc", "2.0"}, {"method", method}, {"params", params}}}.serialize());
        }

        [[nodiscard]] string uri(const string& file) const
        {
            string path = (_folder / file).lexically_normal().generic_string();
            // A Windows path, 'C:/a.ice', has no leading slash.
            return (path.starts_with('/') ? "file://" : "file:///") + path;
        }

        [[nodiscard]] string text(const string& file) const
        {
            ifstream in{_folder / file, ios::binary};
            ostringstream text;
            text << in.rdbuf();
            return text.str();
        }

        [[nodiscard]] JsonObject positionOf(const string& file, string_view lineText, string_view word) const
        {
            istringstream in{_editorText.at(file)};
            string line;
            for (int number = 0; getline(in, line); ++number)
            {
                size_t column = line.find(lineText);
                if (column != string::npos)
                {
                    int character = static_cast<int>(column + lineText.find(word));
                    return {
                        {"textDocument", JsonObject{{"uri", uri(file)}}},
                        {"position", JsonObject{{"line", number}, {"character", character}}}};
                }
            }
            cerr << "failed: no line with '" << lineText << "' in " << file << endl;
            exit(EXIT_FAILURE);
        }

        filesystem::path _folder;
        map<string, string> _editorText;
        vector<JsonValue> _received;
        LanguageServer _server{[this](const JsonValue& message) { _received.push_back(message); }};
        int _lastId{0};
    };

    void validFileHasNoDiagnostics(const filesystem::path& folder)
    {
        Client client{folder};

        client.open("Names.ice");

        check(client.diagnostics("Names.ice").empty(), "a valid file has no diagnostics");
    }

    void syntaxErrorIsReportedOnItsLine(const filesystem::path& folder)
    {
        Client client{folder};

        client.open("Broken.ice");

        JsonArray diagnostics = client.diagnostics("Broken.ice");
        check(diagnostics.size() == 1, "a file with one syntax error has one diagnostic");
        check(diagnostics[0]["range"]["start"]["line"].asInt() == 4, "the diagnostic is on the line of the error");
        check(diagnostics[0]["severity"].asInt() == 1, "the diagnostic is an error");
    }

    void nameIsLookedUpInTheScopeAroundIt(const filesystem::path& folder)
    {
        Client client{folder};
        client.open("Names.ice");

        checkEqual(client.hover("Names.ice", "sequence<Item> Items", "Item"), "struct ::B::Item");
        checkEqual(client.definition("Names.ice", "sequence<Item> Items", "Item"), "Names.ice:10");
    }

    void scopedNameIsLookedUpFromItsFirstScope(const filesystem::path& folder)
    {
        Client client{folder};
        client.open("Names.ice");

        checkEqual(client.hover("Names.ice", "sequence<A::Item>", "Item"), "struct ::A::Item");
        checkEqual(client.hover("Names.ice", "sequence<A::Item>", "A"), "module ::A");
    }

    void nameIsTheOneUnderTheCursor(const filesystem::path& folder)
    {
        Client client{folder};
        client.open("Names.ice");

        checkEqual(client.hover("Names.ice", "A::Item convert(B::Item item)", "Item convert"), "struct ::A::Item");
        checkEqual(client.hover("Names.ice", "A::Item convert(B::Item item)", "Item item"), "struct ::B::Item");
    }

    void parameterIsTheOneOfItsOperation(const filesystem::path& folder)
    {
        Client client{folder};
        client.open("Names.ice");

        checkEqual(client.hover("Names.ice", "put(Item item)", "item"), "parameter ::B::Store::put::item");
        checkEqual(client.hover("Names.ice", "remove(string item)", "item"), "parameter ::B::Store::remove::item");
    }

    void enumeratorIsFoundWithoutItsEnumeration(const filesystem::path& folder)
    {
        Client client{folder};
        client.open("Names.ice");

        checkEqual(client.definition("Names.ice", "const Color favorite = Red;", "Red"), "Names.ice:20");
        checkEqual(client.hover("Names.ice", "preferred = Red", "Red"), "enumerator ::C::Color::Red");
        checkEqual(client.hover("Names.ice", "other = B::Blue", "Blue"), "enumerator ::B::Color::Blue");
    }

    void hoverWorksOnTheTextInTheEditor(const filesystem::path& folder)
    {
        Client client{folder};
        client.open("Names.ice");

        client.insertAtStart("Names.ice", "// A comment.\n");

        checkEqual(client.hover("Names.ice", "sequence<Item> Items", "Item"), "struct ::B::Item");
    }

    void forwardDeclarationStandsInForItsDefinition(const filesystem::path& folder)
    {
        Client client{folder};
        client.open("Names.ice");

        checkEqual(client.hover("Names.ice", "Target* get()", "Target"), "interface ::Outer::Inner::Target");
    }

    void definitionIsFoundInAFileThatIsNotIncluded(const filesystem::path& folder)
    {
        Client client{folder};
        client.open("Client.ice");

        // Client.ice declares Registry and doesn't include the file that defines it.
        checkEqual(client.definition("Client.ice", "Registry* registry()", "Registry"), "Registry.ice:5");
    }

    void definitionIsFoundInAnIncludedFile(const filesystem::path& folder)
    {
        Client client{folder};
        client.open("Includes.ice");

        checkEqual(client.definition("Includes.ice", "Registry* registry()", "Registry"), "Registry.ice:5");
    }

    void referencesAreThoseToTheDefinition(const filesystem::path& folder)
    {
        Client client{folder};
        client.open("Names.ice");

        // 'A::Item', on lines 12 and 30, is another definition. Line 30 also has 'B::Item'.
        checkEqual(
            client.references("Names.ice", "struct Item { string s; }", "Item"),
            "Names.ice:11 Names.ice:16 Names.ice:30");
    }

    void referencesAreFoundInOtherFiles(const filesystem::path& folder)
    {
        Client client{folder};
        client.open("lib/Registry.ice");

        // Client.ice declares Registry without including the file that defines it, and Includes.ice includes it.
        checkEqual(
            client.references("lib/Registry.ice", "interface Registry", "Registry"),
            "Client.ice:9 Includes.ice:9");
    }

    void formattingWorksOnTheTextInTheEditor(const filesystem::path& folder)
    {
        Client client{folder};
        client.open("Unsaved.ice", "module M {\nstruct S { int x; }\n}\n");

        checkEqual(client.format("Unsaved.ice"), "module M\n{\n    struct S { int x; }\n}\n");
    }
}

int
main(int argc, char* argv[])
{
    if (argc != 3)
    {
        cerr << "usage: " << argv[0] << " <test> <directory of the test files>" << endl;
        return EXIT_FAILURE;
    }
    string_view selected = argv[1];
    filesystem::path folder = filesystem::absolute(argv[2]);

    // CMakeLists.txt registers each of these names with CTest.
    const pair<string_view, void (*)(const filesystem::path&)> tests[] = {
        {"validFileHasNoDiagnostics", validFileHasNoDiagnostics},
        {"syntaxErrorIsReportedOnItsLine", syntaxErrorIsReportedOnItsLine},
        {"nameIsLookedUpInTheScopeAroundIt", nameIsLookedUpInTheScopeAroundIt},
        {"scopedNameIsLookedUpFromItsFirstScope", scopedNameIsLookedUpFromItsFirstScope},
        {"nameIsTheOneUnderTheCursor", nameIsTheOneUnderTheCursor},
        {"parameterIsTheOneOfItsOperation", parameterIsTheOneOfItsOperation},
        {"enumeratorIsFoundWithoutItsEnumeration", enumeratorIsFoundWithoutItsEnumeration},
        {"hoverWorksOnTheTextInTheEditor", hoverWorksOnTheTextInTheEditor},
        {"forwardDeclarationStandsInForItsDefinition", forwardDeclarationStandsInForItsDefinition},
        {"definitionIsFoundInAFileThatIsNotIncluded", definitionIsFoundInAFileThatIsNotIncluded},
        {"definitionIsFoundInAnIncludedFile", definitionIsFoundInAnIncludedFile},
        {"referencesAreThoseToTheDefinition", referencesAreThoseToTheDefinition},
        {"referencesAreFoundInOtherFiles", referencesAreFoundInOtherFiles},
        {"formattingWorksOnTheTextInTheEditor", formattingWorksOnTheTextInTheEditor},
    };
    for (const auto& [name, test] : tests)
    {
        if (name == selected)
        {
            test(folder);
            return EXIT_SUCCESS;
        }
    }
    cerr << "unknown test '" << selected << "'" << endl;
    return EXIT_FAILURE;
}
