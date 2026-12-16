#include "json.h"

#include <cmath>
#include <cstdio>
#include <cstdlib>

namespace Netmusic::Json {

namespace {

struct Parser
{
    const std::string& s;
    size_t i = 0;
    std::string error;

    explicit Parser (const std::string& text) : s (text) {}

    void skipWs ()
    {
        while (i < s.size ())
        {
            const char c = s[i];
            if (c == ' ' || c == '\t' || c == '\n' || c == '\r')
                ++i;
            else
                break;
        }
    }

    bool fail (const char* msg)
    {
        if (error.empty ())
            error = std::string (msg) + " at offset " + std::to_string (i);
        return false;
    }

    static void appendUtf8 (std::string& out, uint32_t cp)
    {
        if (cp < 0x80)
            out.push_back (static_cast<char> (cp));
        else if (cp < 0x800)
        {
            out.push_back (static_cast<char> (0xC0 | (cp >> 6)));
            out.push_back (static_cast<char> (0x80 | (cp & 0x3F)));
        }
        else if (cp < 0x10000)
        {
            out.push_back (static_cast<char> (0xE0 | (cp >> 12)));
            out.push_back (static_cast<char> (0x80 | ((cp >> 6) & 0x3F)));
            out.push_back (static_cast<char> (0x80 | (cp & 0x3F)));
        }
        else
        {
            out.push_back (static_cast<char> (0xF0 | (cp >> 18)));
            out.push_back (static_cast<char> (0x80 | ((cp >> 12) & 0x3F)));
            out.push_back (static_cast<char> (0x80 | ((cp >> 6) & 0x3F)));
            out.push_back (static_cast<char> (0x80 | (cp & 0x3F)));
        }
    }

    bool parseHex4 (uint32_t& out)
    {
        if (i + 4 > s.size ())
            return false;
        out = 0;
        for (int k = 0; k < 4; ++k)
        {
            const char c = s[i + k];
            uint32_t v;
            if (c >= '0' && c <= '9')
                v = static_cast<uint32_t> (c - '0');
            else if (c >= 'a' && c <= 'f')
                v = static_cast<uint32_t> (c - 'a' + 10);
            else if (c >= 'A' && c <= 'F')
                v = static_cast<uint32_t> (c - 'A' + 10);
            else
                return false;
            out = (out << 4) | v;
        }
        i += 4;
        return true;
    }

    bool parseString (std::string& out)
    {
        if (i >= s.size () || s[i] != '"')
            return fail ("expected string");
        ++i;
        out.clear ();
        while (true)
        {
            if (i >= s.size ())
                return fail ("unterminated string");
            const unsigned char c = static_cast<unsigned char> (s[i++]);
            if (c == '"')
                return true;
            if (c != '\\')
            {
                out.push_back (static_cast<char> (c));
                continue;
            }
            if (i >= s.size ())
                return fail ("unterminated escape");
            const char e = s[i++];
            switch (e)
            {
                case '"': out.push_back ('"'); break;
                case '\\': out.push_back ('\\'); break;
                case '/': out.push_back ('/'); break;
                case 'b': out.push_back ('\b'); break;
                case 'f': out.push_back ('\f'); break;
                case 'n': out.push_back ('\n'); break;
                case 'r': out.push_back ('\r'); break;
                case 't': out.push_back ('\t'); break;
                case 'u':
                {
                    uint32_t cp = 0;
                    if (!parseHex4 (cp))
                        return fail ("bad \\u escape");
                    if (cp >= 0xD800 && cp <= 0xDBFF)
                    {
                        if (i + 1 < s.size () && s[i] == '\\' && s[i + 1] == 'u')
                        {
                            i += 2;
                            uint32_t low = 0;
                            if (!parseHex4 (low))
                                return fail ("bad low surrogate");
                            if (low >= 0xDC00 && low <= 0xDFFF)
                                cp = 0x10000 + ((cp - 0xD800) << 10) + (low - 0xDC00);
                        }
                    }
                    appendUtf8 (out, cp);
                    break;
                }
                default: return fail ("bad escape");
            }
        }
    }

    bool parseValue (Value& out, int depth)
    {
        if (depth > 64)
            return fail ("too deep");
        skipWs ();
        if (i >= s.size ())
            return fail ("unexpected end");
        const char c = s[i];
        if (c == '"')
        {
            out.type = Type::String;
            return parseString (out.string);
        }
        if (c == '{')
        {
            ++i;
            out.type = Type::Object;
            skipWs ();
            if (i < s.size () && s[i] == '}')
            {
                ++i;
                return true;
            }
            while (true)
            {
                skipWs ();
                std::string key;
                if (!parseString (key))
                    return false;
                skipWs ();
                if (i >= s.size () || s[i] != ':')
                    return fail ("expected ':'");
                ++i;
                Value v;
                if (!parseValue (v, depth + 1))
                    return false;
                out.object.emplace_back (std::move (key), std::move (v));
                skipWs ();
                if (i < s.size () && s[i] == ',')
                {
                    ++i;
                    continue;
                }
                if (i < s.size () && s[i] == '}')
                {
                    ++i;
                    return true;
                }
                return fail ("expected ',' or '}'");
            }
        }
        if (c == '[')
        {
            ++i;
            out.type = Type::Array;
            skipWs ();
            if (i < s.size () && s[i] == ']')
            {
                ++i;
                return true;
            }
            while (true)
            {
                Value v;
                if (!parseValue (v, depth + 1))
                    return false;
                out.array.push_back (std::move (v));
                skipWs ();
                if (i < s.size () && s[i] == ',')
                {
                    ++i;
                    continue;
                }
                if (i < s.size () && s[i] == ']')
                {
                    ++i;
                    return true;
                }
                return fail ("expected ',' or ']'");
            }
        }
        if (c == 't' && s.compare (i, 4, "true") == 0)
        {
            i += 4;
            out.type = Type::Bool;
            out.boolean = true;
            return true;
        }
        if (c == 'f' && s.compare (i, 5, "false") == 0)
        {
            i += 5;
            out.type = Type::Bool;
            out.boolean = false;
            return true;
        }
        if (c == 'n' && s.compare (i, 4, "null") == 0)
        {
            i += 4;
            out.type = Type::Null;
            return true;
        }
        if (c == '-' || (c >= '0' && c <= '9'))
        {
            const char* begin = s.c_str () + i;
            char* end = nullptr;
            const double d = std::strtod (begin, &end);
            if (end == begin)
                return fail ("bad number");
            out.type = Type::Number;
            out.number = d;
            i = static_cast<size_t> (end - s.c_str ());
            return true;
        }
        return fail ("unexpected character");
    }
};

} // namespace

const Value* Value::find (const char* key) const
{
    if (type != Type::Object)
        return nullptr;
    for (const auto& kv : object)
        if (kv.first == key)
            return &kv.second;
    return nullptr;
}

const Value* Value::at (size_t index) const
{
    if (type != Type::Array || index >= array.size ())
        return nullptr;
    return &array[index];
}

std::string Value::str () const
{
    return type == Type::String ? string : std::string ();
}

double Value::num (double fallback) const
{
    return type == Type::Number ? number : fallback;
}

int64_t Value::integer (int64_t fallback) const
{
    return type == Type::Number ? static_cast<int64_t> (number) : fallback;
}

bool Parse (const std::string& text, Value& out, std::string* error)
{
    Parser p (text);
    out = Value ();
    if (!p.parseValue (out, 0))
    {
        if (error)
            *error = p.error;
        return false;
    }
    p.skipWs ();
    if (p.i != text.size ())
    {
        if (error)
            *error = "trailing characters at offset " + std::to_string (p.i);
        return false;
    }
    return true;
}

std::string Quote (const std::string& utf8)
{
    std::string out;
    out.reserve (utf8.size () + 2);
    out.push_back ('"');
    for (const unsigned char c : utf8)
    {
        switch (c)
        {
            case '"': out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\b': out += "\\b"; break;
            case '\f': out += "\\f"; break;
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            case '\t': out += "\\t"; break;
            default:
                if (c < 0x20)
                {
                    char buf[8];
                    std::snprintf (buf, sizeof buf, "\\u%04x", c);
                    out += buf;
                }
                else
                {
                    out.push_back (static_cast<char> (c));
                }
        }
    }
    out.push_back ('"');
    return out;
}

} // namespace Netmusic::Json
