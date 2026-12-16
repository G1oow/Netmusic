// Minimal UTF-8 JSON reader/writer helpers used by the Netease backend.
#pragma once

#include <cstdint>
#include <string>
#include <utility>
#include <vector>

namespace Netmusic::Json {

enum class Type { Null, Bool, Number, String, Array, Object };

struct Value
{
    Type type = Type::Null;
    bool boolean = false;
    double number = 0.0;
    std::string string;
    std::vector<Value> array;
    std::vector<std::pair<std::string, Value>> object;

    bool isNull () const { return type == Type::Null; }
    bool isObject () const { return type == Type::Object; }
    bool isArray () const { return type == Type::Array; }
    bool isString () const { return type == Type::String; }
    bool isNumber () const { return type == Type::Number; }

    const Value* find (const char* key) const;
    const Value* at (size_t index) const;
    // String value, or empty string when absent / not a string.
    std::string str () const;
    // Numeric value (numbers only), fallback otherwise.
    double num (double fallback = 0.0) const;
    int64_t integer (int64_t fallback = 0) const;
};

bool Parse (const std::string& text, Value& out, std::string* error = nullptr);

// Returns the JSON-quoted form of a UTF-8 string (including the quotes).
std::string Quote (const std::string& utf8);

} // namespace Netmusic::Json
