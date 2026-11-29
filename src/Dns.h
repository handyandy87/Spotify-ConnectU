// The DNS message format, as much of it as an mDNS responder needs: the header, questions and
// resource records, with the names compressed or not on the way in and plain on the way out. The
// parser checks every length against the end of the packet, follows a compression pointer only
// backward and caps a name at 255 bytes, so no packet can make it read outside the buffer or loop.

#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace App::Dns {

enum Type : uint16_t { A = 1, PTR = 12, TXT = 16, AAAA = 28, SRV = 33, NSEC = 47, ANY = 255 };
constexpr uint16_t kClassIn = 1;
// The top bit of a question's class asks for a unicast answer; in a record's class it's mDNS's
// cache-flush bit.
constexpr uint16_t kTopBit = 0x8000;
constexpr uint16_t kFlagResponse = 0x8000;
constexpr uint16_t kFlagAuthoritative = 0x0400;
constexpr size_t kMaxName = 255;

struct Question {
    // Dotted, without the trailing dot, as it was sent (compare with sameName).
    std::string name;
    uint16_t type { 0 };
    uint16_t klass { kClassIn };
    bool unicastResponse { false };
};

struct Record {
    std::string name;
    uint16_t type { 0 };
    uint16_t klass { kClassIn };
    bool cacheFlush { false };
    uint32_t ttl { 0 };
    // For PTR the name pointed at, for SRV the target; both decompressed. For TXT the strings.
    std::string target;
    uint16_t priority { 0 };
    uint16_t weight { 0 };
    uint16_t port { 0 };
    std::vector<std::string> text;
    // For A the four bytes; for a type this doesn't know, the data as it came.
    std::vector<uint8_t> data;

    // Whether the data is the same as the other's, whatever the TTL and flags.
    bool sameData(const Record&) const;
};

struct Message {
    uint16_t id { 0 };
    uint16_t flags { 0 };
    std::vector<Question> questions;
    std::vector<Record> answers;
    std::vector<Record> authorities;
    std::vector<Record> additionals;

    bool isResponse() const { return flags & kFlagResponse; }
};

// False for anything malformed, with message holding whatever came before the problem.
bool parse(const uint8_t* data, size_t size, Message&);
// The wire bytes, names written out whole. Records of a type this doesn't know go out with data.
std::vector<uint8_t> write(const Message&);

// DNS names compare without case, for ASCII.
bool sameName(const std::string& a, const std::string& b);

} // namespace App::Dns
