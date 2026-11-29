#include "AudioKey.h"

#include <cstdio>
#include <cstring>

namespace App {

const char* keyOutcomeName(KeyOutcome outcome)
{
    switch (outcome) {
    case KeyOutcome::Pending: return "pending";
    case KeyOutcome::Key: return "key given";
    case KeyOutcome::Refused: return "refused";
    case KeyOutcome::Timeout: return "no answer";
    case KeyOutcome::Truncated: return "bad answer";
    }
    return "?";
}

std::vector<uint8_t> encodeKeyRequest(const uint8_t fileId[20], const uint8_t gid[16], uint32_t sequence)
{
    std::vector<uint8_t> out(42, 0);
    memcpy(out.data(), fileId, 20);
    memcpy(out.data() + 20, gid, 16);
    out[36] = static_cast<uint8_t>(sequence >> 24);
    out[37] = static_cast<uint8_t>(sequence >> 16);
    out[38] = static_cast<uint8_t>(sequence >> 8);
    out[39] = static_cast<uint8_t>(sequence);
    return out;
}

AudioKeyClient::AudioKeyClient(Clock& clock, Send send)
    : m_clock(clock)
    , m_send(std::move(send))
{
}

void AudioKeyClient::log(const std::string& line)
{
    if (m_log)
        m_log(line);
}

uint32_t AudioKeyClient::request(const uint8_t fileId[20], const uint8_t gid[16])
{
    uint32_t handle = m_nextHandle++;
    if (!m_nextHandle)
        m_nextHandle = 1;
    Request& request = m_requests[handle];
    memcpy(request.fileId, fileId, 20);
    memcpy(request.gid, gid, 16);
    request.startedAt = m_clock.monotonicMs();
    send(request);
    return handle;
}

void AudioKeyClient::send(Request& request)
{
    request.sequence = m_sequence++;
    ++request.result.attempts;
    ++m_sent;
    request.retryAt = 0;
    request.deadline = m_clock.monotonicMs() + kKeyTimeoutMs;
    if (!m_send || !m_send(kPacketRequestKey, encodeKeyRequest(request.fileId, request.gid, request.sequence))) {
        // Not signed in: the try runs out like one that got no answer.
        log("key: request " + std::to_string(request.result.attempts) + " couldn't be sent");
    }
}

void AudioKeyClient::cancel(uint32_t handle)
{
    auto found = m_requests.find(handle);
    if (found == m_requests.end())
        return;
    memset(found->second.result.key, 0, sizeof(found->second.result.key));
    m_requests.erase(found);
}

void AudioKeyClient::finish(Request& request, KeyOutcome outcome)
{
    request.result.outcome = outcome;
    request.result.elapsedMs = static_cast<uint32_t>(m_clock.monotonicMs() - request.startedAt);
    request.deadline = 0;
    request.retryAt = 0;
}

bool AudioKeyClient::packet(uint8_t cmd, const std::vector<uint8_t>& payload)
{
    if (cmd != kPacketAesKey && cmd != kPacketAesKeyError)
        return false;
    if (payload.size() < 4) {
        ++m_strays;
        log("key: answer " + std::to_string(cmd) + " of " + std::to_string(payload.size()) + " bytes, too short for a sequence");
        return true;
    }
    uint32_t sequence = (uint32_t(payload[0]) << 24) | (uint32_t(payload[1]) << 16) | (uint32_t(payload[2]) << 8) | payload[3];
    Request* match = nullptr;
    for (auto& entry : m_requests) {
        if (entry.second.result.outcome == KeyOutcome::Pending && entry.second.deadline && entry.second.sequence == sequence)
            match = &entry.second;
    }
    if (!match) {
        ++m_strays;
        log("key: answer for no request we're waiting on, " + std::to_string(payload.size()) + " bytes");
        return true;
    }
    if (cmd == kPacketAesKey) {
        if (payload.size() != 20) {
            log("key: AesKey of " + std::to_string(payload.size()) + " bytes, not 20");
            finish(*match, KeyOutcome::Truncated);
            return true;
        }
        memcpy(match->result.key, payload.data() + 4, 16);
        finish(*match, KeyOutcome::Key);
        return true;
    }
    if (payload.size() != 6) {
        log("key: AesKeyError of " + std::to_string(payload.size()) + " bytes, not 6");
        finish(*match, KeyOutcome::Truncated);
        return true;
    }
    uint16_t code = static_cast<uint16_t>((payload[4] << 8) | payload[5]);
    match->result.code = code;
    char line[96];
    snprintf(line, sizeof(line), "key: AesKeyError code 0x%04x on try %d", code, match->result.attempts);
    log(line);
    if (code == kKeyErrorTransient && match->result.attempts < kKeyAttempts) {
        match->deadline = 0;
        match->retryAt = m_clock.monotonicMs() + kKeyRetryDelayMs;
        return true;
    }
    finish(*match, KeyOutcome::Refused);
    return true;
}

void AudioKeyClient::step()
{
    uint64_t now = m_clock.monotonicMs();
    for (auto& entry : m_requests) {
        Request& request = entry.second;
        if (request.result.outcome != KeyOutcome::Pending)
            continue;
        if (request.retryAt && now >= request.retryAt)
            send(request);
        else if (request.deadline && now >= request.deadline) {
            log("key: no answer in " + std::to_string(kKeyTimeoutMs) + " ms on try " + std::to_string(request.result.attempts));
            if (request.result.attempts < kKeyAttempts) {
                request.deadline = 0;
                request.retryAt = now + kKeyRetryDelayMs;
            } else
                finish(request, KeyOutcome::Timeout);
        }
    }
}

bool AudioKeyClient::result(uint32_t handle, KeyResult& out)
{
    auto found = m_requests.find(handle);
    if (found == m_requests.end() || found->second.result.outcome == KeyOutcome::Pending)
        return false;
    out = found->second.result;
    memset(found->second.result.key, 0, sizeof(found->second.result.key));
    m_requests.erase(found);
    return true;
}

} // namespace App
