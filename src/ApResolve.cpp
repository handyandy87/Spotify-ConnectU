#include "ApResolve.h"

namespace App {

namespace {

constexpr int kMaxDepth = 16;

// A JSON reader over the text that never reads past its end. Every function leaves the position
// after what it read and returns false at the first thing that isn't JSON.
class Json {
public:
    explicit Json(const std::string& text)
        : m_text(text)
    {
    }

    void space()
    {
        while (m_at < m_text.size() && (m_text[m_at] == ' ' || m_text[m_at] == '\t' || m_text[m_at] == '\n' || m_text[m_at] == '\r'))
            ++m_at;
    }
    bool at(char c)
    {
        space();
        return m_at < m_text.size() && m_text[m_at] == c;
    }
    bool take(char c)
    {
        if (!at(c))
            return false;
        ++m_at;
        return true;
    }
    bool end()
    {
        space();
        return m_at == m_text.size();
    }

    // A string into out, with \uXXXX kept as UTF-8. Surrogates are taken as they come, since nothing
    // here reads text outside ASCII.
    bool string(std::string& out)
    {
        out.clear();
        if (!take('"'))
            return false;
        while (m_at < m_text.size()) {
            unsigned char c = static_cast<unsigned char>(m_text[m_at++]);
            if (c == '"')
                return true;
            if (c < 0x20)
                return false;
            if (c != '\\') {
                out += static_cast<char>(c);
                continue;
            }
            if (m_at >= m_text.size())
                return false;
            char e = m_text[m_at++];
            switch (e) {
            case '"': case '\\': case '/': out += e; break;
            case 'b': out += '\b'; break;
            case 'f': out += '\f'; break;
            case 'n': out += '\n'; break;
            case 'r': out += '\r'; break;
            case 't': out += '\t'; break;
            case 'u': {
                if (m_text.size() - m_at < 4)
                    return false;
                uint32_t code = 0;
                for (int i = 0; i < 4; ++i) {
                    char h = m_text[m_at++];
                    code <<= 4;
                    if (h >= '0' && h <= '9')
                        code |= uint32_t(h - '0');
                    else if (h >= 'a' && h <= 'f')
                        code |= uint32_t(h - 'a' + 10);
                    else if (h >= 'A' && h <= 'F')
                        code |= uint32_t(h - 'A' + 10);
                    else
                        return false;
                }
                if (code < 0x80)
                    out += static_cast<char>(code);
                else if (code < 0x800) {
                    out += static_cast<char>(0xc0 | code >> 6);
                    out += static_cast<char>(0x80 | (code & 0x3f));
                } else {
                    out += static_cast<char>(0xe0 | code >> 12);
                    out += static_cast<char>(0x80 | ((code >> 6) & 0x3f));
                    out += static_cast<char>(0x80 | (code & 0x3f));
                }
                break;
            }
            default:
                return false;
            }
        }
        return false;
    }

    // Any value, thrown away.
    bool skip(int depth)
    {
        if (depth > kMaxDepth)
            return false;
        space();
        if (m_at >= m_text.size())
            return false;
        char c = m_text[m_at];
        if (c == '"') {
            std::string ignored;
            return string(ignored);
        }
        if (c == '{') {
            ++m_at;
            if (take('}'))
                return true;
            do {
                std::string key;
                if (!string(key) || !take(':') || !skip(depth + 1))
                    return false;
            } while (take(','));
            return take('}');
        }
        if (c == '[') {
            ++m_at;
            if (take(']'))
                return true;
            do {
                if (!skip(depth + 1))
                    return false;
            } while (take(','));
            return take(']');
        }
        for (const char* word : { "true", "false", "null" }) {
            std::string w(word);
            if (m_text.compare(m_at, w.size(), w) == 0) {
                m_at += w.size();
                return true;
            }
        }
        return number();
    }

    bool number()
    {
        size_t start = m_at;
        if (m_at < m_text.size() && m_text[m_at] == '-')
            ++m_at;
        size_t digits = m_at;
        while (m_at < m_text.size() && m_text[m_at] >= '0' && m_text[m_at] <= '9')
            ++m_at;
        if (m_at == digits)
            return false;
        if (m_at < m_text.size() && m_text[m_at] == '.') {
            ++m_at;
            size_t fraction = m_at;
            while (m_at < m_text.size() && m_text[m_at] >= '0' && m_text[m_at] <= '9')
                ++m_at;
            if (m_at == fraction)
                return false;
        }
        if (m_at < m_text.size() && (m_text[m_at] == 'e' || m_text[m_at] == 'E')) {
            ++m_at;
            if (m_at < m_text.size() && (m_text[m_at] == '+' || m_text[m_at] == '-'))
                ++m_at;
            size_t exponent = m_at;
            while (m_at < m_text.size() && m_text[m_at] >= '0' && m_text[m_at] <= '9')
                ++m_at;
            if (m_at == exponent)
                return false;
        }
        return m_at > start;
    }

private:
    const std::string& m_text;
    size_t m_at { 0 };
};

} // namespace

bool parseApResolve(const std::string& json, std::vector<std::string>& accessPoints)
{
    accessPoints.clear();
    if (json.size() > kMaxApResolveBody)
        return false;
    Json reader(json);
    if (!reader.take('{'))
        return false;
    bool found = false;
    if (!reader.take('}')) {
        do {
            std::string key;
            if (!reader.string(key) || !reader.take(':'))
                return false;
            if (key != "accesspoint" || found) {
                if (!reader.skip(1))
                    return false;
                continue;
            }
            if (!reader.take('['))
                return false;
            found = true;
            if (!reader.take(']')) {
                do {
                    std::string entry;
                    if (!reader.string(entry))
                        return false;
                    if (accessPoints.size() < kMaxAccessPoints)
                        accessPoints.push_back(entry);
                } while (reader.take(','));
                if (!reader.take(']'))
                    return false;
            }
        } while (reader.take(','));
        if (!reader.take('}'))
            return false;
    }
    if (!reader.end() || !found) {
        accessPoints.clear();
        return false;
    }
    return true;
}

bool parseApAddress(const std::string& text, ApAddress& out)
{
    auto colon = text.rfind(':');
    if (colon == std::string::npos || colon == 0 || colon > 253)
        return false;
    std::string host = text.substr(0, colon);
    for (char c : host) {
        bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '.' || c == '-';
        if (!ok)
            return false;
    }
    std::string port = text.substr(colon + 1);
    if (port.empty() || port.size() > 5)
        return false;
    uint32_t number = 0;
    for (char c : port) {
        if (c < '0' || c > '9')
            return false;
        number = number * 10 + uint32_t(c - '0');
    }
    if (number == 0 || number > 65535)
        return false;
    out.host = host;
    out.port = static_cast<uint16_t>(number);
    return true;
}

std::vector<ApAddress> orderAccessPoints(const std::vector<std::string>& entries)
{
    std::vector<ApAddress> parsed;
    for (auto& entry : entries) {
        ApAddress address;
        if (!parseApAddress(entry, address))
            continue;
        bool seen = false;
        for (auto& existing : parsed)
            seen |= existing == address;
        if (!seen)
            parsed.push_back(address);
    }
    std::vector<ApAddress> ordered;
    for (auto& a : parsed) {
        if (a.port == 443)
            ordered.push_back(a);
    }
    for (auto& a : parsed) {
        if (a.port != 443 && a.port != 80)
            ordered.push_back(a);
    }
    for (auto& a : parsed) {
        if (a.port == 80)
            ordered.push_back(a);
    }
    return ordered;
}

ApResolver::ApResolver(HttpClient& http, Clock& clock)
    : m_http(http)
    , m_clock(clock)
{
}

void ApResolver::fetch()
{
    m_fetched = true;
    m_fetchedAt = m_clock.monotonicMs();
    m_index = 0;
    HttpClientRequest request;
    request.url = kApResolveUrl;
    request.timeoutMs = kApResolveTimeoutMs;
    HttpClientResponse response;
    std::vector<std::string> entries;
    std::vector<ApAddress> list;
    if (!m_http.perform(request, response)) {
        if (m_log)
            m_log("apresolve: no answer (" + response.error + "), using the fallback");
    } else if (response.status != 200) {
        if (m_log)
            m_log("apresolve: status " + std::to_string(response.status) + ", using the fallback");
    } else if (!parseApResolve(response.body, entries)) {
        if (m_log)
            m_log("apresolve: " + std::to_string(response.body.size()) + " bytes that don't parse, using the fallback");
    } else {
        list = orderAccessPoints(entries);
        if (m_log)
            m_log("apresolve: " + std::to_string(entries.size()) + " entries, " + std::to_string(list.size()) + " usable");
    }
    m_fromService = !list.empty();
    if (list.empty())
        list.assign(std::begin(kFallbackAccessPoints), std::end(kFallbackAccessPoints));
    m_list = std::move(list);
}

ApAddress ApResolver::current()
{
    if (!m_fetched)
        fetch();
    return m_list[m_index];
}

void ApResolver::markFailed()
{
    if (!m_fetched)
        return;
    if (++m_index < m_list.size())
        return;
    // The refetch waits for current(), which the next attempt calls on the sign-in thread.
    m_index = 0;
    if (m_clock.monotonicMs() - m_fetchedAt >= kRefetchMs)
        m_fetched = false;
}

} // namespace App
