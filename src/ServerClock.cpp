#include "ServerClock.h"

#include <algorithm>
#include <cstring>
#include <strings.h>

namespace App {

namespace {

bool number(const std::string& text, size_t at, size_t count, int& out)
{
    if (at + count > text.size())
        return false;
    out = 0;
    for (size_t i = at; i < at + count; ++i) {
        if (text[i] < '0' || text[i] > '9')
            return false;
        out = out * 10 + (text[i] - '0');
    }
    return true;
}

// Days from 1970-01-01 to a civil date, proleptic Gregorian.
int64_t daysFromCivil(int64_t year, int month, int day)
{
    year -= month <= 2;
    int64_t era = (year >= 0 ? year : year - 399) / 400;
    int64_t yearOfEra = year - era * 400;
    int64_t dayOfYear = (153 * (month + (month > 2 ? -3 : 9)) + 2) / 5 + day - 1;
    int64_t dayOfEra = yearOfEra * 365 + yearOfEra / 4 - yearOfEra / 100 + dayOfYear;
    return era * 146097 + dayOfEra - 719468;
}

bool hostEndsWith(const std::string& url, const std::string& suffix)
{
    size_t start = url.find("://");
    if (start == std::string::npos)
        return false;
    start += 3;
    size_t end = url.find_first_of(":/?#", start);
    std::string host = url.substr(start, end == std::string::npos ? std::string::npos : end - start);
    size_t length = suffix.size();
    if (host.size() < length || host.compare(host.size() - length, length, suffix) != 0)
        return false;
    return host.size() == length || host[host.size() - length - 1] == '.';
}

} // namespace

bool parseHttpDate(const std::string& text, int64_t& seconds)
{
    // "Tue, 08 Oct 2026 12:34:56 GMT"
    if (text.size() != 29 || text[3] != ',' || text[4] != ' ' || text[7] != ' ' || text[11] != ' ' || text[16] != ' ' || text[19] != ':'
        || text[22] != ':' || text.compare(25, 4, " GMT") != 0)
        return false;
    static const char* kMonths[] = { "Jan", "Feb", "Mar", "Apr", "May", "Jun", "Jul", "Aug", "Sep", "Oct", "Nov", "Dec" };
    int month = 0;
    for (int i = 0; i < 12; ++i) {
        if (text.compare(8, 3, kMonths[i]) == 0)
            month = i + 1;
    }
    int day, year, hour, minute, second;
    if (!month || !number(text, 5, 2, day) || !number(text, 12, 4, year) || !number(text, 17, 2, hour) || !number(text, 20, 2, minute)
        || !number(text, 23, 2, second))
        return false;
    if (day < 1 || day > 31 || hour > 23 || minute > 59 || second > 60 || year < 1970)
        return false;
    seconds = daysFromCivil(year, month, day) * 86400 + hour * 3600 + minute * 60 + std::min(second, 59);
    return true;
}

void ServerClock::setLog(std::function<void(const std::string&)> log)
{
    std::lock_guard<std::mutex> lock(m_mutex);
    m_log = std::move(log);
}

bool ServerClock::observe(const std::string& dateHeader, uint64_t sentMs, uint64_t receivedMs, uint64_t monotonicMs)
{
    int64_t date = 0;
    if (!parseHttpDate(dateHeader, date) || date < kTrustedClockFloor || receivedMs < sentMs || receivedMs - sentMs > kServerTimeMaxRttMs)
        return false;
    // The server stamped the answer somewhere between the request going and the answer coming, and
    // the stamp cut off its fraction of a second.
    int64_t low = date * 1000 - static_cast<int64_t>(receivedMs);
    int64_t high = date * 1000 + 999 - static_cast<int64_t>(sentMs);
    std::string line;
    std::function<void(const std::string&)> log;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        bool restart = !m_known;
        if (m_known) {
            int64_t drift = static_cast<int64_t>((monotonicMs - std::min(m_at, monotonicMs)) * kServerTimeDriftPpm / 1000000) + 1;
            int64_t newLow = std::max(m_low - drift, low);
            int64_t newHigh = std::min(m_high + drift, high);
            if (newLow <= newHigh) {
                m_low = newLow;
                m_high = newHigh;
                m_disjoint = 0;
            } else if (++m_disjoint >= kServerTimeDisjointLimit)
                restart = true;
            else
                return false;
        }
        if (restart) {
            m_known = true;
            m_low = low;
            m_high = high;
            m_disjoint = 0;
            m_settledLogged = false;
            line = "clock: console unix " + std::to_string(receivedMs / 1000) + " s vs server " + std::to_string(date) + " s, offset "
                + std::to_string((m_low + m_high) / 2) + " ms";
        } else if (!m_settledLogged && m_high - m_low <= kServerTimeSettledMs) {
            m_settledLogged = true;
            line = "clock: server time settled, offset " + std::to_string((m_low + m_high) / 2) + " ms within " + std::to_string(m_high - m_low) + " ms";
        }
        m_at = monotonicMs;
        log = m_log;
    }
    if (!line.empty() && log)
        log(line);
    return true;
}

bool ServerClock::known() const
{
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_known;
}

int64_t ServerClock::offsetMs() const
{
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_known ? (m_low + m_high) / 2 : 0;
}

int64_t ServerClock::widthMs() const
{
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_known ? m_high - m_low : 0;
}

bool TimedHttpClient::perform(const HttpClientRequest& request, HttpClientResponse& response)
{
    uint64_t sent = m_console.unixMs();
    bool answered = m_inner.perform(request, response);
    uint64_t received = m_console.unixMs();
    if (!answered || !hostEndsWith(request.url, m_hostSuffix))
        return answered;
    std::string date;
    for (auto& header : response.headers) {
        if (strcasecmp(header.first.c_str(), "Age") == 0 && header.second != "0")
            return answered;
        if (strcasecmp(header.first.c_str(), "Date") == 0)
            date = header.second;
    }
    if (!date.empty())
        m_server.observe(date, sent, received, m_console.monotonicMs());
    return answered;
}

uint64_t CorrectedClock::unixMs() const
{
    int64_t now = static_cast<int64_t>(m_console.unixMs()) + unixOffsetMs();
    return now < 0 ? 0 : static_cast<uint64_t>(now);
}

} // namespace App
