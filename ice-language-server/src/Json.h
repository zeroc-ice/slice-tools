// Copyright (c) ZeroC, Inc.

#ifndef ICE_LANGUAGE_SERVER_JSON_H
#define ICE_LANGUAGE_SERVER_JSON_H

#include <map>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

namespace IceLanguageServer
{
    class JsonValue;
    using JsonArray = std::vector<JsonValue>;
    using JsonObject = std::map<std::string, JsonValue, std::less<>>;

    /// A JSON value, the payload of every Language Server Protocol message.
    class JsonValue
    {
    public:
        JsonValue() = default;
        JsonValue(std::nullptr_t) {}
        JsonValue(bool value) : _value(value) {}
        JsonValue(int value) : _value(static_cast<double>(value)) {}
        JsonValue(double value) : _value(value) {}
        JsonValue(const char* value) : _value(std::string{value}) {}
        JsonValue(std::string value) : _value(std::move(value)) {}
        JsonValue(JsonArray value) : _value(std::move(value)) {}
        JsonValue(JsonObject value) : _value(std::move(value)) {}

        /// Parses a JSON document. Throws std::runtime_error if @p text isn't valid JSON.
        static JsonValue parse(std::string_view text);

        /// Returns the compact JSON text of this value.
        [[nodiscard]] std::string serialize() const;

        [[nodiscard]] bool isNull() const { return std::holds_alternative<std::nullptr_t>(_value); }

        /// Returns the member named @p key, or null if this isn't an object or has no such member.
        const JsonValue& operator[](std::string_view key) const;

        /// Returns the boolean, or false if this isn't a boolean.
        [[nodiscard]] bool asBool() const;

        /// Returns the string, or an empty string if this isn't a string.
        [[nodiscard]] const std::string& asString() const;

        /// Returns the number truncated to an int and clamped to the range of int, or 0 if this isn't a number.
        [[nodiscard]] int asInt() const;

        /// Returns the elements, or an empty array if this isn't an array.
        [[nodiscard]] const JsonArray& asArray() const;

    private:
        void serialize(std::string& out) const;

        std::variant<std::nullptr_t, bool, double, std::string, JsonArray, JsonObject> _value;
    };
}

#endif
