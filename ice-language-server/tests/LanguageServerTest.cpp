// Copyright (c) ZeroC, Inc.

#include "LanguageServer.h"

#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <sstream>
#include <string>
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

    // An editor with one workspace folder, the directory of the test files.
    class Client
    {
    public:
        explicit Client(filesystem::path folder) : _folder(std::move(folder)) {}

        void initialize()
        {
            JsonArray folders{JsonObject{{"uri", uri("")}, {"name", "tests"}}};
            request("initialize", JsonObject{{"workspaceFolders", folders}, {"capabilities", JsonObject{}}});
            notify("initialized", JsonObject{});
        }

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

        void open(const string& file)
        {
            JsonObject document{{"uri", uri(file)}, {"languageId", "ice"}, {"version", 1}, {"text", text(file)}};
            notify("textDocument/didOpen", JsonObject{{"textDocument", document}});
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

        [[nodiscard]] string uri(const string& file) const
        {
            string path = (_folder / file).lexically_normal().generic_string();
            // A Windows path, 'C:/a.ice', has no leading slash.
            return (path.starts_with('/') ? "file://" : "file:///") + path;
        }

    private:
        [[nodiscard]] string text(const string& file) const
        {
            ifstream in{_folder / file, ios::binary};
            ostringstream text;
            text << in.rdbuf();
            return text.str();
        }

        [[nodiscard]] JsonObject positionOf(const string& file, string_view lineText, string_view word) const
        {
            istringstream in{text(file)};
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
        vector<JsonValue> _received;
        LanguageServer _server{[this](const JsonValue& message) { _received.push_back(message); }};
        int _lastId{0};
    };

    void testDiagnostics(Client& client)
    {
        client.initialize();
        client.open("Names.ice");
        check(client.diagnostics("Names.ice").empty(), "a valid file has no diagnostics");

        client.open("Broken.ice");
        JsonArray diagnostics = client.diagnostics("Broken.ice");
        check(diagnostics.size() == 1, "a file with one syntax error has one diagnostic");
        check(diagnostics[0]["range"]["start"]["line"].asInt() == 4, "the diagnostic is on the line of the error");
        check(diagnostics[0]["severity"].asInt() == 1, "the diagnostic is an error");
    }

    void testNames(Client& client)
    {
        client.initialize();
        client.open("Names.ice");

        // A name is looked up in the scope around it, then in each enclosing scope.
        checkEqual(client.hover("Names.ice", "sequence<Item> Items", "Item"), "struct ::B::Item");
        checkEqual(client.hover("Names.ice", "sequence<A::Item>", "Item"), "struct ::A::Item");
        checkEqual(client.hover("Names.ice", "sequence<A::Item>", "A"), "module ::A");
        checkEqual(client.definition("Names.ice", "sequence<Item> Items", "Item"), "Names.ice:10");

        // Operations can share a parameter name.
        checkEqual(client.hover("Names.ice", "put(Item item)", "item"), "parameter ::B::Store::put::item");
        checkEqual(client.hover("Names.ice", "remove(string item)", "item"), "parameter ::B::Store::remove::item");

        // An enumerator can be named without its enumeration.
        checkEqual(client.definition("Names.ice", "const Color favorite = Red;", "Red"), "Names.ice:20");
        checkEqual(client.hover("Names.ice", "other = B::Blue", "Blue"), "enumerator ::B::Color::Blue");
        checkEqual(client.hover("Names.ice", "preferred = Red", "Red"), "enumerator ::C::Color::Red");

        // A forward declaration stands in for an interface that nothing defines.
        checkEqual(client.hover("Names.ice", "Target* get()", "Target"), "interface ::Outer::Inner::Target");
    }

    void testIndex(Client& client)
    {
        client.initialize();
        client.open("Client.ice");

        // Client.ice declares Registry and doesn't include the file that defines it.
        checkEqual(client.definition("Client.ice", "Registry* registry()", "Registry"), "Registry.ice:5");
    }

    void testFormatting(Client& client)
    {
        client.initialize();
        JsonObject document{{"uri", client.uri("Unsaved.ice")}, {"languageId", "ice"}, {"version", 1}};
        document["text"] = "module M {\nstruct S { int x; }\n}\n";
        client.notify("textDocument/didOpen", JsonObject{{"textDocument", document}});

        JsonValue response = client.request(
            "textDocument/formatting",
            JsonObject{{"textDocument", JsonObject{{"uri", client.uri("Unsaved.ice")}}}});
        const JsonArray& edits = response["result"].asArray();
        check(edits.size() == 1, "formatting replaces the document with one edit");
        checkEqual(edits[0]["newText"].asString(), "module M\n{\n    struct S { int x; }\n}\n");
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

    string test = argv[1];
    Client client{argv[2]};
    if (test == "diagnostics")
    {
        testDiagnostics(client);
    }
    else if (test == "names")
    {
        testNames(client);
    }
    else if (test == "index")
    {
        testIndex(client);
    }
    else if (test == "formatting")
    {
        testFormatting(client);
    }
    else
    {
        cerr << "unknown test '" << test << "'" << endl;
        return EXIT_FAILURE;
    }
    return EXIT_SUCCESS;
}
