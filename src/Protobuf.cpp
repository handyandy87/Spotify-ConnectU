#include "Protobuf.h"

#include <cstring>

namespace App {

void ProtoWriter::rawVarint(uint64_t value)
{
    while (value >= 0x80) {
        m_out.push_back(static_cast<uint8_t>(value | 0x80));
        value >>= 7;
    }
    m_out.push_back(static_cast<uint8_t>(value));
}

void ProtoWriter::varint(uint32_t field, uint64_t value)
{
    rawVarint(uint64_t(field) << 3);
    rawVarint(value);
}

void ProtoWriter::bytes(uint32_t field, const uint8_t* data, size_t size)
{
    rawVarint(uint64_t(field) << 3 | 2);
    rawVarint(size);
    m_out.insert(m_out.end(), data, data + size);
}

void ProtoWriter::string(uint32_t field, const std::string& text)
{
    bytes(field, reinterpret_cast<const uint8_t*>(text.data()), text.size());
}

void ProtoWriter::fixed64(uint32_t field, uint64_t value)
{
    rawVarint(uint64_t(field) << 3 | 1);
    for (int i = 0; i < 8; ++i)
        m_out.push_back(static_cast<uint8_t>(value >> (8 * i)));
}

void ProtoWriter::doubleValue(uint32_t field, double value)
{
    uint64_t bits;
    memcpy(&bits, &value, sizeof(bits));
    fixed64(field, bits);
}

bool ProtoReader::readVarint(uint64_t& out)
{
    out = 0;
    for (int shift = 0; shift < 64; shift += 7) {
        if (m_at >= m_size)
            return false;
        uint8_t byte = m_data[m_at++];
        out |= uint64_t(byte & 0x7f) << shift;
        if (!(byte & 0x80))
            return true;
    }
    return false;
}

bool ProtoReader::next(ProtoField& field)
{
    if (m_failed || m_at >= m_size)
        return false;
    uint64_t key;
    if (!readVarint(key) || key >> 32 || !(key >> 3)) {
        m_failed = true;
        return false;
    }
    field = ProtoField();
    field.number = static_cast<uint32_t>(key >> 3);
    field.wireType = static_cast<uint32_t>(key & 7);
    switch (field.wireType) {
    case 0:
        if (!readVarint(field.value))
            m_failed = true;
        break;
    case 1:
    case 5: {
        size_t width = field.wireType == 1 ? 8 : 4;
        if (m_size - m_at < width) {
            m_failed = true;
            break;
        }
        for (size_t i = 0; i < width; ++i)
            field.value |= uint64_t(m_data[m_at + i]) << (8 * i);
        m_at += width;
        break;
    }
    case 2: {
        uint64_t length;
        if (!readVarint(length) || length > m_size - m_at) {
            m_failed = true;
            break;
        }
        field.data = m_data + m_at;
        field.size = static_cast<size_t>(length);
        m_at += field.size;
        break;
    }
    default:
        m_failed = true;
        break;
    }
    return !m_failed;
}

bool protoFindBytes(const uint8_t* data, size_t size, uint32_t number, ProtoField& out)
{
    ProtoReader reader(data, size);
    ProtoField field;
    bool found = false;
    while (reader.next(field)) {
        if (!found && field.number == number && field.wireType == 2) {
            out = field;
            found = true;
        }
    }
    return found && !reader.failed();
}

bool protoFindVarint(const uint8_t* data, size_t size, uint32_t number, uint64_t& out)
{
    ProtoReader reader(data, size);
    ProtoField field;
    bool found = false;
    while (reader.next(field)) {
        if (!found && field.number == number && field.wireType == 0) {
            out = field.value;
            found = true;
        }
    }
    return found && !reader.failed();
}

} // namespace App
