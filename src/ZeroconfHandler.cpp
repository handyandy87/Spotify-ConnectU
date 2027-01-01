#include "ZeroconfHandler.h"

#include "Base64.h"

namespace App {

namespace {

constexpr size_t kTakenBlobs = 16;
constexpr size_t kMaxUserName = 255;

std::string jsonString(const std::string& text)
{
    static const char digits[] = "0123456789abcdef";
    std::string out = "\"";
    for (unsigned char c : text) {
        if (c == '"' || c == '\\') {
            out += '\\';
            out += static_cast<char>(c);
        } else if (c < 0x20) {
            out += "\\u00";
            out += digits[c >> 4];
            out += digits[c & 15];
        } else {
            out += static_cast<char>(c);
        }
    }
    return out + "\"";
}

HttpResponse plain(int status)
{
    HttpResponse response;
    response.status = status;
    response.contentType = "text/plain";
    response.body = std::string(httpReason(status)) + "\n";
    return response;
}

HttpResponse status(int code, int spotifyError, const char* text)
{
    HttpResponse response;
    response.body = "{\"status\":" + std::to_string(code) + ",\"spotifyError\":" + std::to_string(spotifyError)
        + ",\"statusString\":\"" + text + "\"}";
    return response;
}

bool isHex40(const std::string& text)
{
    return text.size() == 40 && text.find_first_not_of("0123456789abcdef") == std::string::npos;
}

// A form decoder turns a + it wasn't sent escaped into a space; base64 has no spaces, so they go back.
std::string base64Field(std::string text)
{
    for (auto& c : text) {
        if (c == ' ')
            c = '+';
    }
    return text;
}

} // namespace

std::string loadDeviceId(Storage& storage, Random& random, bool* unsaved)
{
    std::string stored;
    if (storage.read(kDeviceIdFile, stored)) {
        while (!stored.empty() && (stored.back() == '\n' || stored.back() == '\r'))
            stored.pop_back();
        if (isHex40(stored))
            return stored;
    }
    uint8_t bytes[20];
    if (!random.fill(bytes, sizeof(bytes)))
        return { };
    static const char digits[] = "0123456789abcdef";
    std::string id;
    for (uint8_t b : bytes) {
        id += digits[b >> 4];
        id += digits[b & 15];
    }
    if (!storage.write(kDeviceIdFile, id + "\n") && unsaved)
        *unsaved = true;
    return id;
}

ZeroconfHandler::ZeroconfHandler(const DiffieHellman& dh, ZeroconfInfo info)
    : m_dh(dh)
    , m_info(std::move(info))
{
}

void ZeroconfHandler::log(const std::string& line)
{
    if (m_log)
        m_log(line);
}

std::string ZeroconfHandler::getInfoJson() const
{
    const auto& key = m_dh.publicKey();
    std::string json = "{\"status\":101,\"statusString\":\"OK\",\"spotifyError\":0,\"version\":\"2.9.0\"";
    json += ",\"deviceID\":" + jsonString(m_info.deviceId);
    json += ",\"deviceType\":" + jsonString(m_info.deviceType);
    json += ",\"remoteName\":" + jsonString(m_info.remoteName);
    json += ",\"publicKey\":" + jsonString(base64Encode(key.data(), key.size()));
    json += ",\"brandDisplayName\":" + jsonString(m_info.brandDisplayName);
    json += ",\"modelDisplayName\":" + jsonString(m_info.modelDisplayName);
    json += ",\"libraryVersion\":" + jsonString(m_info.libraryVersion);
    json += ",\"resolverVersion\":\"1\",\"groupStatus\":\"NONE\",\"tokenType\":\"default\"";
    if (!m_info.clientId.empty())
        json += ",\"clientID\":" + jsonString(m_info.clientId);
    json += ",\"productID\":0,\"scope\":\"streaming\",\"availability\":\"\",\"supported_drm_media_formats\":[]";
    json += ",\"supported_capabilities\":1,\"accountReq\":\"PREMIUM\"";
    json += ",\"activeUser\":" + jsonString(m_activeUser);
    json += ",\"aliases\":[]}";
    return json;
}

HttpResponse ZeroconfHandler::handle(const HttpRequest& request)
{
    std::string from = request.peer.address;
    if (request.path != m_info.path && request.path != m_info.path + "/") {
        log("zeroconf: " + from + " " + request.method + " to another path, " + std::to_string(request.path.size()) + " bytes: 404");
        return plain(404);
    }
    auto action = request.params.find("action");
    if (action == request.params.end()) {
        log("zeroconf: " + from + " " + request.method + " with no action: 400");
        return plain(400);
    }
    if (request.method == "GET" && action->second == "getInfo") {
        HttpResponse response;
        response.body = getInfoJson();
        log("zeroconf: " + from + " getInfo: answered, " + std::to_string(response.body.size()) + " bytes");
        return response;
    }
    if (request.method == "POST" && action->second == "addUser")
        return addUser(request);
    log("zeroconf: " + from + " " + request.method + " with an action of " + std::to_string(action->second.size()) + " bytes: 404");
    return plain(404);
}

HttpResponse ZeroconfHandler::addUser(const HttpRequest& request)
{
    auto field = [&](const char* name) -> const std::string* {
        auto found = request.params.find(name);
        return found == request.params.end() ? nullptr : &found->second;
    };
    const std::string* user = field("userName");
    const std::string* blob = field("blob");
    const std::string* clientKey = field("clientKey");
    const std::string* deviceName = field("deviceName");
    std::string sizes = "userName " + (user ? std::to_string(user->size()) : std::string("missing")) + ", blob "
        + (blob ? std::to_string(blob->size()) : std::string("missing")) + ", clientKey "
        + (clientKey ? std::to_string(clientKey->size()) : std::string("missing")) + ", deviceName "
        + (deviceName ? std::to_string(deviceName->size()) : std::string("missing"));
    std::string prefix = "zeroconf: " + request.peer.address + " addUser (" + sizes + "): ";
    if (!user || !blob || !clientKey || user->empty() || user->size() > kMaxUserName) {
        log(prefix + "400, fields missing");
        return plain(400);
    }

    std::string blobText = base64Field(*blob);
    auto digest = Sha1::digest(reinterpret_cast<const uint8_t*>(blobText.data()), blobText.size());
    for (const auto& taken : m_taken) {
        if (taken == digest) {
            log(prefix + "400, a blob already taken");
            return plain(400);
        }
    }

    LoginMaterial login;
    BlobError error = openAddUserBlob(m_dh, m_info.deviceId, *user, blobText, base64Field(*clientKey), login);
    if (error != BlobError::None) {
        log(prefix + "refused: " + blobErrorName(error));
        if (m_onFailure)
            m_onFailure(error);
        if (error == BlobError::Mac)
            return status(102, 1, "ERROR-MAC");
        if (error == BlobError::Login)
            return status(102, 1, "ERROR-LOGIN-BLOB");
        return plain(400);
    }
    m_taken.push_back(digest);
    if (m_taken.size() > kTakenBlobs)
        m_taken.pop_front();
    log(prefix + "ok, auth type " + std::to_string(login.authType) + ", " + std::to_string(login.authData.size()) + " bytes of auth data");
    m_activeUser = login.userName;
    if (m_onLogin)
        m_onLogin(login);
    return status(101, 0, "OK");
}

} // namespace App
