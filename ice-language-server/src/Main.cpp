// Copyright (c) ZeroC, Inc.

#include "LanguageServer.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <optional>
#include <string>

#ifdef _WIN32
#    include <fcntl.h>
#    include <io.h>
#endif

using namespace std;
using namespace IceLanguageServer;

namespace
{
    // Reads one 'Content-Length: <n>\r\n\r\n<n bytes>' message from standard input, or nullopt at end of input.
    optional<string> readMessage()
    {
        size_t contentLength = 0;
        char header[256];
        while (fgets(header, sizeof(header), stdin))
        {
            if (strcmp(header, "\r\n") == 0)
            {
                string content(contentLength, '\0');
                if (fread(content.data(), 1, contentLength, stdin) != contentLength)
                {
                    return nullopt;
                }
                return content;
            }

            constexpr string_view lengthHeader = "Content-Length:";
            if (strncmp(header, lengthHeader.data(), lengthHeader.size()) == 0)
            {
                contentLength = strtoul(header + lengthHeader.size(), nullptr, 10);
            }
            // Other headers, such as Content-Type, need no action.
        }
        return nullopt;
    }

    void writeMessage(const JsonValue& message)
    {
        string content = message.serialize();
        fprintf(stdout, "Content-Length: %zu\r\n\r\n", content.size());
        fwrite(content.data(), 1, content.size(), stdout);
        fflush(stdout);
    }
}

int
main()
{
#ifdef _WIN32
    // The protocol counts bytes, so newlines must not be translated.
    _setmode(_fileno(stdin), _O_BINARY);
    _setmode(_fileno(stdout), _O_BINARY);
#endif

    LanguageServer server{writeMessage};
    while (optional<string> content = readMessage())
    {
        try
        {
            server.handle(JsonValue::parse(*content));
        }
        catch (const exception& ex)
        {
            cerr << "ice-language-server: " << ex.what() << endl;
        }

        if (optional<int> exitCode = server.exitCode())
        {
            return *exitCode;
        }
    }

    // The client closed the connection without sending 'exit'.
    return EXIT_FAILURE;
}
