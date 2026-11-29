// The audio key over the access point: RequestKey (0x0c) with the file id, the track's gid and a
// sequence number, answered by AesKey (0x0d, the sequence and 16 key bytes) or AesKeyError (0x0e,
// the sequence and a 2-byte code). Runs on the network thread: request() sends, packet() takes the
// answers the session hands over, and step() runs out the timeouts.
//
// Code 0x0002 and a timeout get kKeyAttempts tries in all, kKeyRetryDelayMs apart, each with a new
// sequence number. Code 0x0001, any other code and a short or long answer end it at once. A send
// that fails, since the session isn't signed in, counts as a try that timed out. An answer for a
// sequence nobody waits for is dropped.
// The packets follow librespot's audio key manager, and what each code means follows go-librespot's.
#pragma once

#include "Clock.h"

#include <cstdint>
#include <functional>
#include <map>
#include <string>
#include <vector>

namespace App {

enum : uint8_t {
    kPacketRequestKey = 0x0c,
    kPacketAesKey = 0x0d,
    kPacketAesKeyError = 0x0e,
};

constexpr uint32_t kKeyTimeoutMs = 2000;
constexpr uint32_t kKeyRetryDelayMs = 1000;
constexpr int kKeyAttempts = 3;
// The codes the references have seen: 1 never succeeds, 2 does on a later try.
constexpr uint16_t kKeyErrorPersistent = 0x0001;
constexpr uint16_t kKeyErrorTransient = 0x0002;

enum class KeyOutcome {
    Pending,
    Key,
    Refused,
    Timeout,
    Truncated,
};
const char* keyOutcomeName(KeyOutcome);

struct KeyResult {
    KeyOutcome outcome { KeyOutcome::Pending };
    // The last AesKeyError code, 0 when none came.
    uint16_t code { 0 };
    uint8_t key[16] { };
    int attempts { 0 };
    uint32_t elapsedMs { 0 };
};

// The 42-byte payload: file id, gid, the sequence big-endian, then two zero bytes.
std::vector<uint8_t> encodeKeyRequest(const uint8_t fileId[20], const uint8_t gid[16], uint32_t sequence);

class AudioKeyClient {
public:
    using Send = std::function<bool(uint8_t cmd, const std::vector<uint8_t>& payload)>;

    AudioKeyClient(Clock&, Send);

    // A handle for result(); never 0.
    uint32_t request(const uint8_t fileId[20], const uint8_t gid[16]);
    void cancel(uint32_t handle);
    // AesKey and AesKeyError from the session; anything else is left alone. True when it was one.
    bool packet(uint8_t cmd, const std::vector<uint8_t>& payload);
    void step();
    // False while it's pending or the handle isn't known. The key is wiped from here once read.
    bool result(uint32_t handle, KeyResult&);

    // For the log and the tests: answers that matched nothing, and requests sent.
    int strays() const { return m_strays; }
    int sent() const { return m_sent; }
    void setLog(std::function<void(const std::string&)> log) { m_log = std::move(log); }

private:
    struct Request {
        uint8_t fileId[20];
        uint8_t gid[16];
        uint32_t sequence { 0 };
        uint64_t startedAt { 0 };
        uint64_t deadline { 0 };
        uint64_t retryAt { 0 };
        KeyResult result;
    };
    void send(Request&);
    void finish(Request&, KeyOutcome);
    void log(const std::string&);

    Clock& m_clock;
    Send m_send;
    uint32_t m_sequence { 0 };
    uint32_t m_nextHandle { 1 };
    std::map<uint32_t, Request> m_requests;
    int m_strays { 0 };
    int m_sent { 0 };
    std::function<void(const std::string&)> m_log;
};

} // namespace App
