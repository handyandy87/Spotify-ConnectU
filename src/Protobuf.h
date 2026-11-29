// The protobuf wire format, as much as the access point's messages use: varints, length-delimited
// fields and nested messages to write, and a reader that walks a message's fields without trusting
// a single length in it. Field numbers are the ones the schema gives; nothing here knows a schema.

#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace App {

class ProtoWriter {
public:
    void varint(uint32_t field, uint64_t value);
    void bytes(uint32_t field, const uint8_t* data, size_t size);
    void bytes(uint32_t field, const std::vector<uint8_t>& data) { bytes(field, data.data(), data.size()); }
    void string(uint32_t field, const std::string& text);
    // Wire type 1, eight bytes little-endian, which a double goes out as.
    void fixed64(uint32_t field, uint64_t value);
    void doubleValue(uint32_t field, double value);
    // A nested message, written out by the caller first. An empty one still goes on the wire as its
    // tag and a zero length.
    void message(uint32_t field, const ProtoWriter& nested) { bytes(field, nested.m_out); }

    const std::vector<uint8_t>& data() const { return m_out; }
    std::vector<uint8_t>& data() { return m_out; }

private:
    void rawVarint(uint64_t value);
    std::vector<uint8_t> m_out;
};

// One field as the reader found it. data and size are the bytes of a length-delimited field and
// point into the message; value is a varint's or a fixed field's number.
struct ProtoField {
    uint32_t number { 0 };
    uint32_t wireType { 0 };
    uint64_t value { 0 };
    const uint8_t* data { nullptr };
    size_t size { 0 };
};

class ProtoReader {
public:
    ProtoReader(const uint8_t* data, size_t size)
        : m_data(data)
        , m_size(size)
    {
    }
    explicit ProtoReader(const ProtoField& field)
        : ProtoReader(field.data, field.size)
    {
    }

    // The next field, false at the end or at the first thing that isn't well formed, after which
    // failed() says which. Groups (wire types 3 and 4) are refused, since no message here has one.
    bool next(ProtoField&);
    bool failed() const { return m_failed; }

private:
    bool readVarint(uint64_t&);

    const uint8_t* m_data;
    size_t m_size;
    size_t m_at { 0 };
    bool m_failed { false };
};

// The first length-delimited field with the number, or false. A message that isn't well formed
// gives false too.
bool protoFindBytes(const uint8_t* data, size_t size, uint32_t number, ProtoField& out);
bool protoFindVarint(const uint8_t* data, size_t size, uint32_t number, uint64_t& out);

// A length-delimited field's bytes as a string.
inline std::string protoText(const ProtoField& field)
{
    return std::string(reinterpret_cast<const char*>(field.data), field.size);
}

} // namespace App
