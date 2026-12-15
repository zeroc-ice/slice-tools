// Copyright (c) ZeroC, Inc.

#ifndef ICE_LANGUAGE_SERVER_LANGUAGE_SERVER_H
#define ICE_LANGUAGE_SERVER_LANGUAGE_SERVER_H

#include "Json.h"
#include "Slice/Parser.h"

#include <functional>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace IceLanguageServer
{
    /// Answers Language Server Protocol messages about .ice files, by compiling each open file with the Slice parser
    /// when it is opened or saved. The parser reads files from disk, so unsaved changes are not seen. Formatting works
    /// on the text in the editor.
    class LanguageServer final
    {
    public:
        /// @param send Sends a message to the client.
        explicit LanguageServer(std::function<void(const JsonValue&)> send);

        /// Handles a message from the client.
        /// @param content The JSON text of the message.
        void handle(std::string_view content);

        /// Returns the exit code once the client has sent the 'exit' notification.
        [[nodiscard]] std::optional<int> exitCode() const { return _exitCode; }

        /// A definition the client can hover over or navigate to.
        struct Definition
        {
            /// The definition's fully scoped name, such as '::Ice::Identity'.
            std::string scoped;

            /// The span of the definition's name, in a file named by its absolute path.
            Slice::SourceSpan span;

            /// The Markdown shown when hovering over a reference to this definition.
            std::string hover;

            /// Whether this is the forward declaration of a class or interface.
            bool isForwardDeclaration{false};
        };

    private:
        /// The server's state in the protocol's lifecycle. The 'initialize' request moves it to Running, and the
        /// 'shutdown' request to ShutDown.
        enum class State
        {
            NotInitialized,
            Running,
            ShutDown
        };

        struct Document
        {
            /// The document's text in the editor.
            std::string text;

            std::vector<Definition> definitions;

            /// The diagnostics from compiling this document, by the URI of the file they're in.
            std::map<std::string, JsonArray> diagnostics;
        };

        JsonValue handleRequest(const std::string& method, const JsonValue& params);
        void handleNotification(const std::string& method, const JsonValue& params);

        /// Compiles a file and returns its definitions and those of the files it includes.
        /// @param uri The file's URI.
        /// @param diagnostics Receives the Slice compiler's diagnostics.
        [[nodiscard]] std::vector<Definition>
        definitionsOf(const std::string& uri, std::vector<Slice::Diagnostic>& diagnostics) const;

        void compile(const std::string& uri);

        /// Indexes the definitions of every '.ice' file in the workspace folders.
        void indexWorkspace();

        /// Indexes the definitions of one file, in place of the ones it had. A file outside the workspace folders, or
        /// in a directory the index leaves out, isn't indexed.
        void indexFile(const std::string& uri);

        void close(const std::string& uri);
        void publishDiagnostics(const std::string& uri);
        [[nodiscard]] const Definition* findDefinition(const JsonValue& params);

        /// Returns the indexed definition of the first of several scoped names that the index holds, or null.
        /// @param names The scoped names, in the order to look them up.
        /// @param documentPath The path of the document that refers to the name.
        [[nodiscard]] const Definition*
        findInIndex(const std::vector<std::string>& names, const std::string& documentPath) const;
        [[nodiscard]] JsonValue format(const std::string& uri) const;

        std::function<void(const JsonValue&)> _send;

        /// A workspace folder of the client.
        struct WorkspaceFolder
        {
            /// The folder's URI.
            std::string uri;

            /// The directories that '#include' searches in the folder's documents.
            std::vector<std::string> includeDirectories;
        };

        /// Returns the innermost workspace folder that holds a file, or null if none does.
        /// @param uri The file's URI.
        [[nodiscard]] const WorkspaceFolder* workspaceFolder(std::string_view uri) const;

        /// Returns the directories that '#include' searches in a document.
        /// @param uri The document's URI.
        [[nodiscard]] const std::vector<std::string>& includeDirectories(std::string_view uri) const;

        /// Asks the client for the 'slice.ice.includeDirectories' setting of each workspace folder.
        void requestConfiguration();

        /// Applies the client's response to the latest configuration request, then indexes the workspace and compiles
        /// every open document.
        /// @param settings The value of the setting for each workspace folder, then its value outside every workspace
        /// folder.
        void applyConfiguration(const JsonArray& settings);

        // The directories the client gave at startup. They are searched after the configured ones.
        std::vector<std::string> _builtInIncludeDirectories;

        std::vector<WorkspaceFolder> _workspaceFolders;

        // The directories that '#include' searches in a document outside every workspace folder.
        std::vector<std::string> _includeDirectories;

        // The definitions of each '.ice' file in the workspace folders, by the file's path. Hover and Go to Definition
        // fall back on them for a name that the document and the files it includes don't define.
        std::map<std::string, std::vector<Definition>> _index;

        // Whether the client answers 'workspace/configuration' requests.
        bool _clientHasConfiguration{false};

        // The id of the latest configuration request. It asked about the workspace folders as they are now, in order.
        int _configurationRequestId{0};

        std::map<std::string, Document> _documents;
        State _state{State::NotInitialized};
        std::optional<int> _exitCode;
    };
}

#endif
