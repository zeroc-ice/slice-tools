// Copyright (c) ZeroC, Inc.

#include "LanguageServer.h"

#include <algorithm>
#include <cctype>
#include <charconv>
#include <cstdio>
#include <cstdlib>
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
    // Reads a header line, including its "\r\n", or nullopt at end of input.
    optional<string> readHeader()
    {
        string header;
        int c;
        while ((c = fgetc(stdin)) != EOF)
        {
            header += static_cast<char>(c);
            if (header.ends_with("\r\n"))
            {
                return header;
            }
        }
        return nullopt;
    }

    // Returns the value of a 'Content-Length: <n>\r\n' header, or nullopt if @p header isn't one. The header name is
    // case-insensitive, as in HTTP.
    optional<size_t> contentLength(string_view header)
    {
        constexpr string_view name = "content-length:";
        auto sameLetter = [](char a, char b) { return a == tolower(static_cast<unsigned char>(b)); };
        if (header.size() < name.size() || !equal(name.begin(), name.end(), header.begin(), sameLetter))
        {
            return nullopt;
        }
        string_view value = header.substr(name.size(), header.size() - name.size() - 2);
        value.remove_prefix(min(value.find_first_not_of(' '), value.size()));
        size_t length;
        auto [end, error] = from_chars(value.data(), value.data() + value.size(), length);
        if (error != errc{} || end != value.data() + value.size())
        {
            return nullopt;
        }
        return length;
    }

    // Reads one 'Content-Length: <n>\r\n\r\n<n bytes>' message from standard input. Returns nullopt at end of input,
    // or when a message has no valid Content-Length header, after which the input can't be split into messages.
    optional<string> readMessage()
    {
        optional<size_t> length;
        while (optional<string> header = readHeader())
        {
            if (*header != "\r\n")
            {
                // Other headers, such as Content-Type, need no action.
                if (optional<size_t> value = contentLength(*header))
                {
                    length = value;
                }
                continue;
            }
            if (!length)
            {
                return nullopt;
            }

            // The content is read as it arrives, so a length larger than the input doesn't allocate it all up front.
            string content;
            char buffer[4096];
            while (content.size() < *length)
            {
                size_t count = fread(buffer, 1, min(sizeof(buffer), *length - content.size()), stdin);
                if (count == 0)
                {
                    return nullopt;
                }
                content.append(buffer, count);
            }
            return content;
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
