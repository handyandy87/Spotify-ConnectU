// Which access point to connect to: apresolve's list, asked for once a run over HTTPS, put in the
// order to try, with a fallback when the answer is missing or useless.
//
// The answer is a JSON object whose "accesspoint" key is an array of "host:port" strings, best
// first. The order to try keeps the service's, except port 443 moves to the front, since 4070 is
// often blocked on home networks, and port 80 goes last. An entry that fails gets marked and the
// next one comes up; when every one has failed, the list is asked for again if the last answer is
// older than kRefetchMs, and otherwise starts over from the top. The asking is done by the next
// current(), not by markFailed, so an attempt on the sign-in thread is the one that waits for it.

#pragma once

#include "Clock.h"
#include "HttpClient.h"

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace App {

struct ApAddress {
    std::string host;
    uint16_t port { 0 };
    bool operator==(const ApAddress& other) const { return host == other.host && port == other.port; }
};

inline constexpr const char* kApResolveUrl = "https://apresolve.spotify.com/?type=accesspoint";
// What's used when apresolve can't be reached or gives nothing usable.
inline const ApAddress kFallbackAccessPoints[] = { { "ap.spotify.com", 443 }, { "ap.spotify.com", 80 } };
constexpr uint32_t kApResolveTimeoutMs = 5000;
constexpr uint64_t kRefetchMs = 10 * 60 * 1000;
// More than any real answer has, so a hostile one can't make the list huge.
constexpr size_t kMaxAccessPoints = 32;
constexpr size_t kMaxApResolveBody = 64 * 1024;

// The "accesspoint" strings from an apresolve answer. False when the text isn't one JSON object,
// nests deeper than 16, holds a string with a control character or a broken escape, or has no
// "accesspoint" array of strings. Other keys are skipped whatever they hold.
bool parseApResolve(const std::string& json, std::vector<std::string>& accessPoints);

// "host:port" split at the last colon. False when the host is empty, longer than 253 or has
// anything but letters, digits, dots and dashes, or the port isn't 1 to 65535 in digits.
bool parseApAddress(const std::string& text, ApAddress& out);

// The parsed entries in the order to try, duplicates and bad entries left out.
std::vector<ApAddress> orderAccessPoints(const std::vector<std::string>& entries);

class ApResolver {
public:
    ApResolver(HttpClient&, Clock&);

    // The access point to try now. Asks apresolve the first time.
    ApAddress current();
    // The current one failed: the next one comes up, or the list is marked stale for current().
    void markFailed();
    // Whether the list came from apresolve rather than the fallback.
    bool fromService() const { return m_fromService; }
    size_t size() const { return m_list.size(); }
    void setLog(std::function<void(const std::string&)> log) { m_log = std::move(log); }

private:
    void fetch();

    HttpClient& m_http;
    Clock& m_clock;
    std::vector<ApAddress> m_list;
    size_t m_index { 0 };
    bool m_fetched { false };
    bool m_fromService { false };
    uint64_t m_fetchedAt { 0 };
    std::function<void(const std::string&)> m_log;
};

} // namespace App
