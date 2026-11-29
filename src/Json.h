// JSON as the dealer and spclient send it: a tree read with limits on the text's size, the depth and
// the number of values, so a hostile answer can't take the heap. Strings come out as UTF-8 with the
// escapes undone, numbers as doubles, which hold every u32 and millisecond time exactly.
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

namespace App {

class JsonValue {
public:
    enum class Type { Null, Bool, Number, String, Array, Object };

    Type type() const { return m_type; }
    bool isNull() const { return m_type == Type::Null; }
    bool isObject() const { return m_type == Type::Object; }
    bool isArray() const { return m_type == Type::Array; }
    bool isString() const { return m_type == Type::String; }

    // The value, or the fallback when it is of another type.
    bool boolean(bool fallback = false) const { return m_type == Type::Bool ? m_bool : fallback; }
    double number(double fallback = 0) const { return m_type == Type::Number ? m_number : fallback; }
    // Empty when it isn't a string.
    const std::string& string() const;
    // A number, or a string holding a whole number the way protobuf's JSON writes int64, as an
    // integer. The fallback for anything else.
    int64_t integer(int64_t fallback = 0) const;

    // An array's items; empty for anything else.
    const std::vector<JsonValue>& items() const { return m_items; }
    // An object's members in the order they came.
    const std::vector<std::pair<std::string, JsonValue>>& members() const { return m_members; }
    // The member with the key, the last one when it's there twice, or a null value.
    const JsonValue& operator[](const char* key) const;
    bool has(const char* key) const;

private:
    friend class JsonParser;

    Type m_type { Type::Null };
    bool m_bool { false };
    double m_number { 0 };
    std::string m_string;
    std::vector<JsonValue> m_items;
    std::vector<std::pair<std::string, JsonValue>> m_members;
};

struct JsonLimits {
    size_t maxBytes { 4 * 1024 * 1024 };
    int maxDepth { 32 };
    // Every value counts, nested or not.
    size_t maxValues { 200000 };
};

// False when the text isn't exactly one JSON value with only whitespace around it, or it breaks a
// limit, with error saying where when it's given.
bool parseJson(const std::string& text, JsonValue& out, const JsonLimits& limits = { }, std::string* error = nullptr);

// The text as a JSON string, quotes included.
void jsonAppendString(std::string& out, const std::string& text);

} // namespace App
