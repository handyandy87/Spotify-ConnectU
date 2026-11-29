#include "Dns.h"

namespace App::Dns {

namespace {

// At most this many pointers in one name; each also has to point before the one it came from.
constexpr int kMaxJumps = 32;
// More records than fit in a 9000-byte packet means the counts are lies.
constexpr unsigned kMaxEntries = 512;

class Reader {
public:
    Reader(const uint8_t* data, size_t size)
        : m_data(data)
        , m_size(size)
    {
    }

    bool u8(uint8_t& out)
    {
        if (m_at + 1 > m_size)
            return false;
        out = m_data[m_at++];
        return true;
    }
    bool u16(uint16_t& out)
    {
        if (m_at + 2 > m_size)
            return false;
        out = static_cast<uint16_t>(m_data[m_at] << 8 | m_data[m_at + 1]);
        m_at += 2;
        return true;
    }
    bool u32(uint32_t& out)
    {
        if (m_at + 4 > m_size)
            return false;
        out = uint32_t(m_data[m_at]) << 24 | uint32_t(m_data[m_at + 1]) << 16 | uint32_t(m_data[m_at + 2]) << 8 | m_data[m_at + 3];
        m_at += 4;
        return true;
    }
    // A name at the reader's place, which moves past it: past the first pointer when there is one.
    bool name(std::string& out) { return nameAt(m_at, out, &m_at); }

    // A name starting at offset, compression pointers followed. end gets the offset just past the
    // name's bytes at offset, when it isn't null.
    bool nameAt(size_t offset, std::string& out, size_t* end) const
    {
        out.clear();
        size_t at = offset;
        size_t lowest = offset;
        bool jumped = false;
        int jumps = 0;
        size_t length = 0;
        while (true) {
            if (at >= m_size)
                return false;
            uint8_t label = m_data[at];
            if (label == 0) {
                if (!jumped && end)
                    *end = at + 1;
                return true;
            }
            if ((label & 0xc0) == 0xc0) {
                if (at + 2 > m_size || ++jumps > kMaxJumps)
                    return false;
                size_t target = (label & 0x3fu) << 8 | m_data[at + 1];
                if (target >= lowest)
                    return false;
                if (!jumped && end)
                    *end = at + 2;
                jumped = true;
                lowest = target;
                at = target;
                continue;
            }
            // 0x40 and 0x80 are label types nobody uses.
            if (label & 0xc0)
                return false;
            if (at + 1 + label > m_size)
                return false;
            length += label + 1;
            if (length > kMaxName)
                return false;
            if (!out.empty())
                out += '.';
            out.append(reinterpret_cast<const char*>(m_data + at + 1), label);
            at += 1 + label;
        }
    }

    size_t at() const { return m_at; }
    void skip(size_t count) { m_at += count; }
    size_t left() const { return m_size - m_at; }
    const uint8_t* here() const { return m_data + m_at; }

private:
    const uint8_t* m_data;
    size_t m_size;
    size_t m_at { 0 };
};

bool parseRecord(Reader& reader, Record& record)
{
    uint16_t klass;
    uint16_t length;
    if (!reader.name(record.name) || !reader.u16(record.type) || !reader.u16(klass) || !reader.u32(record.ttl) || !reader.u16(length))
        return false;
    record.cacheFlush = klass & kTopBit;
    record.klass = klass & ~kTopBit;
    if (length > reader.left())
        return false;
    size_t start = reader.at();
    size_t end = start + length;
    bool ok = true;
    switch (record.type) {
    case PTR: {
        size_t after = 0;
        ok = reader.nameAt(start, record.target, &after) && after == end;
        break;
    }
    case SRV: {
        ok = length >= 7 && reader.u16(record.priority) && reader.u16(record.weight) && reader.u16(record.port);
        size_t after = 0;
        ok = ok && reader.nameAt(reader.at(), record.target, &after) && after == end;
        break;
    }
    case TXT: {
        size_t at = 0;
        const uint8_t* data = reader.here();
        while (ok && at < length) {
            uint8_t size = data[at];
            if (at + 1 + size > length)
                ok = false;
            else
                record.text.emplace_back(reinterpret_cast<const char*>(data + at + 1), size);
            at += 1 + size;
        }
        break;
    }
    default:
        record.data.assign(reader.here(), reader.here() + length);
        ok = record.type != A || length == 4;
        break;
    }
    if (!ok)
        return false;
    // Back to the start of the data, then past it, whatever the type's own reads did.
    reader.skip(end - reader.at());
    return true;
}

void putU16(std::vector<uint8_t>& out, uint16_t value)
{
    out.push_back(static_cast<uint8_t>(value >> 8));
    out.push_back(static_cast<uint8_t>(value));
}

void putU32(std::vector<uint8_t>& out, uint32_t value)
{
    putU16(out, static_cast<uint16_t>(value >> 16));
    putU16(out, static_cast<uint16_t>(value));
}

// Labels longer than 63 bytes are cut there; an empty label ends the name.
void putName(std::vector<uint8_t>& out, const std::string& name)
{
    size_t at = 0;
    while (at < name.size()) {
        size_t dot = name.find('.', at);
        if (dot == std::string::npos)
            dot = name.size();
        size_t size = dot - at;
        if (!size)
            break;
        if (size > 63)
            size = 63;
        out.push_back(static_cast<uint8_t>(size));
        out.insert(out.end(), name.begin() + at, name.begin() + at + size);
        at = dot + 1;
    }
    out.push_back(0);
}

void putRecord(std::vector<uint8_t>& out, const Record& record)
{
    putName(out, record.name);
    putU16(out, record.type);
    putU16(out, static_cast<uint16_t>(record.klass | (record.cacheFlush ? kTopBit : 0)));
    putU32(out, record.ttl);
    size_t lengthAt = out.size();
    putU16(out, 0);
    switch (record.type) {
    case PTR:
        putName(out, record.target);
        break;
    case SRV:
        putU16(out, record.priority);
        putU16(out, record.weight);
        putU16(out, record.port);
        putName(out, record.target);
        break;
    case TXT:
        for (const auto& text : record.text) {
            size_t size = text.size() > 255 ? 255 : text.size();
            out.push_back(static_cast<uint8_t>(size));
            out.insert(out.end(), text.begin(), text.begin() + size);
        }
        // An empty TXT record is one empty string.
        if (record.text.empty())
            out.push_back(0);
        break;
    default:
        out.insert(out.end(), record.data.begin(), record.data.end());
        break;
    }
    size_t length = out.size() - lengthAt - 2;
    out[lengthAt] = static_cast<uint8_t>(length >> 8);
    out[lengthAt + 1] = static_cast<uint8_t>(length);
}

char lower(char c)
{
    return c >= 'A' && c <= 'Z' ? static_cast<char>(c + 32) : c;
}

} // namespace

bool sameName(const std::string& a, const std::string& b)
{
    if (a.size() != b.size())
        return false;
    for (size_t i = 0; i < a.size(); ++i) {
        if (lower(a[i]) != lower(b[i]))
            return false;
    }
    return true;
}

bool Record::sameData(const Record& other) const
{
    if (type != other.type || klass != other.klass)
        return false;
    switch (type) {
    case PTR:
        return sameName(target, other.target);
    case SRV:
        return priority == other.priority && weight == other.weight && port == other.port && sameName(target, other.target);
    case TXT:
        return text == other.text;
    default:
        return data == other.data;
    }
}

bool parse(const uint8_t* data, size_t size, Message& message)
{
    message = { };
    Reader reader(data, size);
    uint16_t counts[4];
    if (!reader.u16(message.id) || !reader.u16(message.flags))
        return false;
    for (auto& count : counts) {
        if (!reader.u16(count))
            return false;
    }
    if (unsigned(counts[0]) + counts[1] + counts[2] + counts[3] > kMaxEntries)
        return false;
    for (unsigned i = 0; i < counts[0]; ++i) {
        Question question;
        uint16_t klass;
        if (!reader.name(question.name) || !reader.u16(question.type) || !reader.u16(klass))
            return false;
        question.unicastResponse = klass & kTopBit;
        question.klass = klass & ~kTopBit;
        message.questions.push_back(std::move(question));
    }
    std::vector<Record>* sections[3] = { &message.answers, &message.authorities, &message.additionals };
    for (int s = 0; s < 3; ++s) {
        for (unsigned i = 0; i < counts[s + 1]; ++i) {
            Record record;
            if (!parseRecord(reader, record))
                return false;
            sections[s]->push_back(std::move(record));
        }
    }
    return true;
}

std::vector<uint8_t> write(const Message& message)
{
    std::vector<uint8_t> out;
    putU16(out, message.id);
    putU16(out, message.flags);
    putU16(out, static_cast<uint16_t>(message.questions.size()));
    putU16(out, static_cast<uint16_t>(message.answers.size()));
    putU16(out, static_cast<uint16_t>(message.authorities.size()));
    putU16(out, static_cast<uint16_t>(message.additionals.size()));
    for (const auto& question : message.questions) {
        putName(out, question.name);
        putU16(out, question.type);
        putU16(out, static_cast<uint16_t>(question.klass | (question.unicastResponse ? kTopBit : 0)));
    }
    for (const auto* section : { &message.answers, &message.authorities, &message.additionals }) {
        for (const auto& record : *section)
            putRecord(out, record);
    }
    return out;
}

} // namespace App::Dns
