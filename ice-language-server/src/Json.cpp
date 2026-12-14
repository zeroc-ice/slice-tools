// Copyright (c) ZeroC, Inc.

#include "Json.h"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <limits>
#include <stdexcept>

using namespace std;
using namespace IceLanguageServer;

namespace
{
    // LSP messages nest a few levels deep. The limit keeps the parser's recursion well within the 1 MiB stack of a
    // Windows thread.
    constexpr int MaxDepth = 100;

    // A recursive-descent parser for RFC 8259 JSON.
    class Parser
    {
    public:
        explicit Parser(string_view text) : _text(text) {}

        JsonValue parseDocument()
        {
            JsonValue value = parseValue();
            skipWhitespace();
            if (_pos != _text.size())
            {
                fail("unexpected trailing characters");
            }
            return value;
        }

    private:
        JsonValue parseValue()
        {
            skipWhitespace();
            if (_pos == _text.size())
            {
                fail("unexpected end of input");
            }
            switch (_text[_pos])
            {
                case '{':
                case '[':
                {
                    if (++_depth > MaxDepth)
                    {
                        fail("nested too deeply");
                    }
                    JsonValue value = _text[_pos] == '{' ? parseObject() : parseArray();
                    _depth--;
                    return value;
                }
                case '"':
                    return parseString();
                case 't':
                    expectLiteral("true");
                    return true;
                case 'f':
                    expectLiteral("false");
                    return false;
                case 'n':
                    expectLiteral("null");
                    return nullptr;
                default:
                    return parseNumber();
            }
        }

        JsonValue parseObject()
        {
            JsonObject object;
            _pos++; // '{'
            skipWhitespace();
            if (consume('}'))
            {
                return object;
            }
            do
            {
                skipWhitespace();
                if (_pos == _text.size() || _text[_pos] != '"')
                {
                    fail("expected a member name");
                }
                string key = parseString();
                skipWhitespace();
                if (!consume(':'))
                {
                    fail("expected ':'");
                }
                object.insert_or_assign(std::move(key), parseValue());
                skipWhitespace();
            } while (consume(','));
            if (!consume('}'))
            {
                fail("expected ',' or '}'");
            }
            return object;
        }

        JsonValue parseArray()
        {
            JsonArray array;
            _pos++; // '['
            skipWhitespace();
            if (consume(']'))
            {
                return array;
            }
            do
            {
                array.push_back(parseValue());
                skipWhitespace();
            } while (consume(','));
            if (!consume(']'))
            {
                fail("expected ',' or ']'");
            }
            return array;
        }

        string parseString()
        {
            string result;
            _pos++; // '"'
            while (true)
            {
                if (_pos == _text.size())
                {
                    fail("unterminated string");
                }
                char c = _text[_pos++];
                if (c == '"')
                {
                    return result;
                }
                if (static_cast<unsigned char>(c) < 0x20)
                {
                    fail("unescaped control character");
                }
                if (c != '\\')
                {
                    result += c;
                    continue;
                }
                if (_pos == _text.size())
                {
                    fail("unterminated string");
                }
                switch (char escape = _text[_pos++])
                {
                    case '"':
                    case '\\':
                    case '/':
                        result += escape;
                        break;
                    case 'b':
                        result += '\b';
                        break;
                    case 'f':
                        result += '\f';
                        break;
                    case 'n':
                        result += '\n';
                        break;
                    case 'r':
                        result += '\r';
                        break;
                    case 't':
                        result += '\t';
                        break;
                    case 'u':
                        appendUtf8(result, parseCodePoint());
                        break;
                    default:
                        fail("invalid escape sequence");
                }
            }
        }

        // Parses the hex digits of a \u escape, and the low surrogate that must follow a high one.
        uint32_t parseCodePoint()
        {
            uint32_t codePoint = parseHex4();
            if (codePoint >= 0xDC00 && codePoint <= 0xDFFF)
            {
                fail("unpaired surrogate");
            }
            if (codePoint >= 0xD800 && codePoint <= 0xDBFF)
            {
                if (_text.substr(_pos, 2) != "\\u")
                {
                    fail("unpaired surrogate");
                }
                _pos += 2;
                uint32_t low = parseHex4();
                if (low < 0xDC00 || low > 0xDFFF)
                {
                    fail("unpaired surrogate");
                }
                codePoint = 0x10000 + ((codePoint - 0xD800) << 10) + (low - 0xDC00);
            }
            return codePoint;
        }

        uint32_t parseHex4()
        {
            if (_pos + 4 > _text.size())
            {
                fail("invalid \\u escape");
            }
            uint32_t value = 0;
            for (int i = 0; i < 4; ++i)
            {
                char c = _text[_pos++];
                value <<= 4;
                if (c >= '0' && c <= '9')
                {
                    value |= static_cast<uint32_t>(c - '0');
                }
                else if (c >= 'a' && c <= 'f')
                {
                    value |= static_cast<uint32_t>(c - 'a' + 10);
                }
                else if (c >= 'A' && c <= 'F')
                {
                    value |= static_cast<uint32_t>(c - 'A' + 10);
                }
                else
                {
                    fail("invalid \\u escape");
                }
            }
            return value;
        }

        static void appendUtf8(string& out, uint32_t codePoint)
        {
            if (codePoint < 0x80)
            {
                out += static_cast<char>(codePoint);
            }
            else if (codePoint < 0x800)
            {
                out += static_cast<char>(0xC0 | (codePoint >> 6));
                out += static_cast<char>(0x80 | (codePoint & 0x3F));
            }
            else if (codePoint < 0x10000)
            {
                out += static_cast<char>(0xE0 | (codePoint >> 12));
                out += static_cast<char>(0x80 | ((codePoint >> 6) & 0x3F));
                out += static_cast<char>(0x80 | (codePoint & 0x3F));
            }
            else
            {
                out += static_cast<char>(0xF0 | (codePoint >> 18));
                out += static_cast<char>(0x80 | ((codePoint >> 12) & 0x3F));
                out += static_cast<char>(0x80 | ((codePoint >> 6) & 0x3F));
                out += static_cast<char>(0x80 | (codePoint & 0x3F));
            }
        }

        // Parses '[-] int [frac] [exp]', where int is 0 or doesn't start with 0.
        JsonValue parseNumber()
        {
            size_t start = _pos;
            consume('-');
            if (!consume('0'))
            {
                expectDigits();
            }
            if (consume('.'))
            {
                expectDigits();
            }
            if (consume('e') || consume('E'))
            {
                if (!consume('+'))
                {
                    consume('-');
                }
                expectDigits();
            }

            string number{_text.substr(start, _pos - start)};
            double value = strtod(number.c_str(), nullptr);
            // strtod returns infinity for a number too large for a double, and JSON has no representation for it.
            if (!isfinite(value))
            {
                fail("number out of range");
            }
            return value;
        }

        // Skips one or more digits.
        void expectDigits()
        {
            size_t start = _pos;
            while (_pos < _text.size() && _text[_pos] >= '0' && _text[_pos] <= '9')
            {
                _pos++;
            }
            if (_pos == start)
            {
                fail("invalid value");
            }
        }

        void expectLiteral(string_view literal)
        {
            if (_text.substr(_pos, literal.size()) != literal)
            {
                fail("invalid value");
            }
            _pos += literal.size();
        }

        bool consume(char c)
        {
            if (_pos < _text.size() && _text[_pos] == c)
            {
                _pos++;
                return true;
            }
            return false;
        }

        void skipWhitespace()
        {
            while (_pos < _text.size() && string_view{" \t\r\n"}.find(_text[_pos]) != string_view::npos)
            {
                _pos++;
            }
        }

        [[noreturn]] void fail(const string& reason) const
        {
            throw runtime_error("invalid JSON at offset " + to_string(_pos) + ": " + reason);
        }

        string_view _text;
        size_t _pos{0};
        int _depth{0};
    };

    void serializeString(string& out, string_view s)
    {
        out += '"';
        for (char c : s)
        {
            switch (c)
            {
                case '"':
                    out += "\\\"";
                    break;
                case '\\':
                    out += "\\\\";
                    break;
                case '\n':
                    out += "\\n";
                    break;
                case '\r':
                    out += "\\r";
                    break;
                case '\t':
                    out += "\\t";
                    break;
                default:
                    if (static_cast<unsigned char>(c) < 0x20)
                    {
                        out += "\\u00";
                        out += "0123456789abcdef"[c >> 4];
                        out += "0123456789abcdef"[c & 0xF];
                    }
                    else
                    {
                        out += c;
                    }
            }
        }
        out += '"';
    }
}

JsonValue
JsonValue::parse(string_view text)
{
    return Parser{text}.parseDocument();
}

string
JsonValue::serialize() const
{
    string out;
    serialize(out);
    return out;
}

void
JsonValue::serialize(string& out) const
{
    if (isNull())
    {
        out += "null";
    }
    else if (const auto* b = get_if<bool>(&_value))
    {
        out += *b ? "true" : "false";
    }
    else if (const auto* d = get_if<double>(&_value))
    {
        // The shortest text that parses back to the same double, which is at most 24 characters.
        char number[32];
        char* end = to_chars(number, number + sizeof(number), *d).ptr;
        out.append(number, end);
    }
    else if (const auto* s = get_if<string>(&_value))
    {
        serializeString(out, *s);
    }
    else if (const auto* array = get_if<JsonArray>(&_value))
    {
        out += '[';
        for (size_t i = 0; i < array->size(); ++i)
        {
            if (i > 0)
            {
                out += ',';
            }
            (*array)[i].serialize(out);
        }
        out += ']';
    }
    else
    {
        out += '{';
        bool first = true;
        for (const auto& [key, value] : get<JsonObject>(_value))
        {
            if (!first)
            {
                out += ',';
            }
            first = false;
            serializeString(out, key);
            out += ':';
            value.serialize(out);
        }
        out += '}';
    }
}

const JsonValue&
JsonValue::operator[](string_view key) const
{
    static const JsonValue null;
    if (const auto* object = get_if<JsonObject>(&_value))
    {
        if (auto it = object->find(key); it != object->end())
        {
            return it->second;
        }
    }
    return null;
}

bool
JsonValue::asBool() const
{
    const auto* b = get_if<bool>(&_value);
    return b && *b;
}

const string&
JsonValue::asString() const
{
    static const string empty;
    const auto* s = get_if<string>(&_value);
    return s ? *s : empty;
}

int
JsonValue::asInt() const
{
    const auto* d = get_if<double>(&_value);
    if (!d)
    {
        return 0;
    }
    // The parser rejects non-finite numbers, so the clamped value converts to int.
    constexpr auto lowest = static_cast<double>(numeric_limits<int>::min());
    constexpr auto highest = static_cast<double>(numeric_limits<int>::max());
    return static_cast<int>(clamp(*d, lowest, highest));
}

const JsonArray&
JsonValue::asArray() const
{
    static const JsonArray empty;
    const auto* array = get_if<JsonArray>(&_value);
    return array ? *array : empty;
}
