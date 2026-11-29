#include "Json.h"

#include <cmath>
#include <cstdio>
#include <cstdlib>

namespace App {

namespace {

const std::string kEmpty;
const JsonValue kNull;

} // namespace

const std::string& JsonValue::string() const
{
    return m_type == Type::String ? m_string : kEmpty;
}

int64_t JsonValue::integer(int64_t fallback) const
{
    if (m_type == Type::Number) {
        if (!std::isfinite(m_number) || std::fabs(m_number) > 9.2e18)
            return fallback;
        return static_cast<int64_t>(m_number);
    }
    if (m_type != Type::String || m_string.empty())
        return fallback;
    size_t at = m_string[0] == '-' ? 1 : 0;
    if (at == m_string.size() || m_string.size() - at > 18)
        return fallback;
    int64_t value = 0;
    for (; at < m_string.size(); ++at) {
        char c = m_string[at];
        if (c < '0' || c > '9')
            return fallback;
        value = value * 10 + (c - '0');
    }
    return m_string[0] == '-' ? -value : value;
}

const JsonValue& JsonValue::operator[](const char* key) const
{
    for (size_t i = m_members.size(); i-- > 0;) {
        if (m_members[i].first == key)
            return m_members[i].second;
    }
    return kNull;
}

bool JsonValue::has(const char* key) const
{
    for (auto& member : m_members) {
        if (member.first == key)
            return true;
    }
    return false;
}

class JsonParser {
public:
    JsonParser(const std::string& text, const JsonLimits& limits)
        : m_text(text)
        , m_limits(limits)
    {
    }

    bool parse(JsonValue& out)
    {
        skipSpace();
        if (!value(out, 0))
            return false;
        skipSpace();
        if (m_at != m_text.size())
            return fail("text after the value");
        return true;
    }

    std::string error;

private:
    bool fail(const char* why)
    {
        if (error.empty())
            error = std::string(why) + " at " + std::to_string(m_at);
        return false;
    }

    void skipSpace()
    {
        while (m_at < m_text.size() && (m_text[m_at] == ' ' || m_text[m_at] == '\t' || m_text[m_at] == '\n' || m_text[m_at] == '\r'))
            ++m_at;
    }

    bool literal(const char* word)
    {
        for (size_t i = 0; word[i]; ++i) {
            if (m_at + i >= m_text.size() || m_text[m_at + i] != word[i])
                return fail("bad literal");
        }
        while (*word++)
            ++m_at;
        return true;
    }

    bool value(JsonValue& out, int depth)
    {
        if (++m_values > m_limits.maxValues)
            return fail("too many values");
        if (m_at >= m_text.size())
            return fail("end of text");
        char c = m_text[m_at];
        switch (c) {
        case '{':
            return object(out, depth + 1);
        case '[':
            return array(out, depth + 1);
        case '"':
            out.m_type = JsonValue::Type::String;
            return string(out.m_string);
        case 't':
            out.m_type = JsonValue::Type::Bool;
            out.m_bool = true;
            return literal("true");
        case 'f':
            out.m_type = JsonValue::Type::Bool;
            out.m_bool = false;
            return literal("false");
        case 'n':
            out.m_type = JsonValue::Type::Null;
            return literal("null");
        default:
            if (c == '-' || (c >= '0' && c <= '9'))
                return number(out);
            return fail("unexpected character");
        }
    }

    bool object(JsonValue& out, int depth)
    {
        if (depth > m_limits.maxDepth)
            return fail("too deep");
        out.m_type = JsonValue::Type::Object;
        ++m_at;
        skipSpace();
        if (m_at < m_text.size() && m_text[m_at] == '}') {
            ++m_at;
            return true;
        }
        while (true) {
            skipSpace();
            if (m_at >= m_text.size() || m_text[m_at] != '"')
                return fail("expected a key");
            std::string key;
            if (!string(key))
                return false;
            skipSpace();
            if (m_at >= m_text.size() || m_text[m_at] != ':')
                return fail("expected a colon");
            ++m_at;
            skipSpace();
            out.m_members.emplace_back(std::move(key), JsonValue());
            if (!value(out.m_members.back().second, depth))
                return false;
            skipSpace();
            if (m_at >= m_text.size())
                return fail("unclosed object");
            if (m_text[m_at] == ',') {
                ++m_at;
                continue;
            }
            if (m_text[m_at] == '}') {
                ++m_at;
                return true;
            }
            return fail("expected a comma or a brace");
        }
    }

    bool array(JsonValue& out, int depth)
    {
        if (depth > m_limits.maxDepth)
            return fail("too deep");
        out.m_type = JsonValue::Type::Array;
        ++m_at;
        skipSpace();
        if (m_at < m_text.size() && m_text[m_at] == ']') {
            ++m_at;
            return true;
        }
        while (true) {
            skipSpace();
            out.m_items.emplace_back();
            if (!value(out.m_items.back(), depth))
                return false;
            skipSpace();
            if (m_at >= m_text.size())
                return fail("unclosed array");
            if (m_text[m_at] == ',') {
                ++m_at;
                continue;
            }
            if (m_text[m_at] == ']') {
                ++m_at;
                return true;
            }
            return fail("expected a comma or a bracket");
        }
    }

    bool hex4(uint32_t& out)
    {
        if (m_text.size() - m_at < 4)
            return fail("short escape");
        out = 0;
        for (int i = 0; i < 4; ++i) {
            char c = m_text[m_at++];
            out <<= 4;
            if (c >= '0' && c <= '9')
                out |= c - '0';
            else if (c >= 'a' && c <= 'f')
                out |= c - 'a' + 10;
            else if (c >= 'A' && c <= 'F')
                out |= c - 'A' + 10;
            else
                return fail("bad escape");
        }
        return true;
    }

    static void appendUtf8(std::string& out, uint32_t code)
    {
        if (code < 0x80)
            out += static_cast<char>(code);
        else if (code < 0x800) {
            out += static_cast<char>(0xc0 | code >> 6);
            out += static_cast<char>(0x80 | (code & 0x3f));
        } else if (code < 0x10000) {
            out += static_cast<char>(0xe0 | code >> 12);
            out += static_cast<char>(0x80 | (code >> 6 & 0x3f));
            out += static_cast<char>(0x80 | (code & 0x3f));
        } else {
            out += static_cast<char>(0xf0 | code >> 18);
            out += static_cast<char>(0x80 | (code >> 12 & 0x3f));
            out += static_cast<char>(0x80 | (code >> 6 & 0x3f));
            out += static_cast<char>(0x80 | (code & 0x3f));
        }
    }

    bool string(std::string& out)
    {
        ++m_at;
        while (true) {
            if (m_at >= m_text.size())
                return fail("unclosed string");
            unsigned char c = static_cast<unsigned char>(m_text[m_at++]);
            if (c == '"')
                return true;
            if (c < 0x20)
                return fail("control character in a string");
            if (c != '\\') {
                out += static_cast<char>(c);
                continue;
            }
            if (m_at >= m_text.size())
                return fail("unclosed string");
            char e = m_text[m_at++];
            switch (e) {
            case '"': out += '"'; break;
            case '\\': out += '\\'; break;
            case '/': out += '/'; break;
            case 'b': out += '\b'; break;
            case 'f': out += '\f'; break;
            case 'n': out += '\n'; break;
            case 'r': out += '\r'; break;
            case 't': out += '\t'; break;
            case 'u': {
                uint32_t code;
                if (!hex4(code))
                    return false;
                if (code >= 0xd800 && code < 0xdc00) {
                    uint32_t low;
                    if (m_text.size() - m_at < 6 || m_text[m_at] != '\\' || m_text[m_at + 1] != 'u')
                        return fail("lone surrogate");
                    m_at += 2;
                    if (!hex4(low))
                        return false;
                    if (low < 0xdc00 || low >= 0xe000)
                        return fail("lone surrogate");
                    code = 0x10000 + ((code - 0xd800) << 10) + (low - 0xdc00);
                } else if (code >= 0xdc00 && code < 0xe000)
                    return fail("lone surrogate");
                appendUtf8(out, code);
                break;
            }
            default:
                return fail("bad escape");
            }
        }
    }

    bool number(JsonValue& out)
    {
        size_t start = m_at;
        if (m_text[m_at] == '-')
            ++m_at;
        auto digits = [&] {
            size_t from = m_at;
            while (m_at < m_text.size() && m_text[m_at] >= '0' && m_text[m_at] <= '9')
                ++m_at;
            return m_at > from;
        };
        if (m_at < m_text.size() && m_text[m_at] == '0')
            ++m_at;
        else if (!digits())
            return fail("bad number");
        if (m_at < m_text.size() && m_text[m_at] == '.') {
            ++m_at;
            if (!digits())
                return fail("bad number");
        }
        if (m_at < m_text.size() && (m_text[m_at] == 'e' || m_text[m_at] == 'E')) {
            ++m_at;
            if (m_at < m_text.size() && (m_text[m_at] == '+' || m_text[m_at] == '-'))
                ++m_at;
            if (!digits())
                return fail("bad number");
        }
        if (m_at - start > 64)
            return fail("number too long");
        out.m_type = JsonValue::Type::Number;
        out.m_number = strtod(m_text.substr(start, m_at - start).c_str(), nullptr);
        return true;
    }

    const std::string& m_text;
    JsonLimits m_limits;
    size_t m_at { 0 };
    size_t m_values { 0 };
};

bool parseJson(const std::string& text, JsonValue& out, const JsonLimits& limits, std::string* error)
{
    out = JsonValue();
    if (text.size() > limits.maxBytes) {
        if (error)
            *error = "text too long";
        return false;
    }
    JsonParser parser(text, limits);
    if (parser.parse(out))
        return true;
    out = JsonValue();
    if (error)
        *error = parser.error;
    return false;
}

void jsonAppendString(std::string& out, const std::string& text)
{
    out += '"';
    for (unsigned char c : text) {
        if (c == '"' || c == '\\') {
            out += '\\';
            out += static_cast<char>(c);
        } else if (c < 0x20) {
            char escaped[8];
            snprintf(escaped, sizeof(escaped), "\\u%04x", c);
            out += escaped;
        } else
            out += static_cast<char>(c);
    }
    out += '"';
}

} // namespace App
