// The two zeroconf calls a phone makes, as an HttpServer handler:
//   GET  <path>?action=getInfo   the device's name, id and DH public key as JSON
//   POST <path> action=addUser   userName, blob, clientKey and deviceName as a form; the login
//                                inside the blob goes to the login callback
// A wrong HMAC gets the JSON status 102 ERROR-MAC, a login blob that doesn't parse 102
// ERROR-LOGIN-BLOB, and a request with missing or broken fields, a blob already taken or any other
// path or action a plain 400 or 404. The log gets lengths, never a field's value.

#pragma once

#include "DiffieHellman.h"
#include "HttpServer.h"
#include "PairingBlob.h"
#include "Random.h"
#include "Sha1.h"
#include "Storage.h"

#include <deque>
#include <functional>
#include <string>

namespace App {

struct ZeroconfInfo {
    std::string deviceId;
    std::string remoteName;
    std::string deviceType { "GameConsole" };
    std::string brandDisplayName { "Nintendo" };
    std::string modelDisplayName { "Wii U" };
    std::string libraryVersion { "0.1.0" };
    // Sent only when it isn't empty.
    std::string clientId;
    // CPath in the TXT record.
    std::string path { "/zc" };
};

// The 40 hex characters of the device id, made from random once and kept in the folder, or empty
// when there's neither a good stored one nor random to make one. unsaved is set when a new one
// didn't get written, so the next start makes another.
std::string loadDeviceId(Storage&, Random&, bool* unsaved = nullptr);
inline constexpr const char* kDeviceIdFile = "device-id.txt";

class ZeroconfHandler {
public:
    // The login, which the callback may move out; whatever it leaves gets wiped.
    using LoginCallback = std::function<void(LoginMaterial&)>;
    using FailureCallback = std::function<void(BlobError)>;
    using Log = std::function<void(const std::string&)>;

    ZeroconfHandler(const DiffieHellman&, ZeroconfInfo);

    HttpResponse handle(const HttpRequest&);
    std::string getInfoJson() const;

    void onLogin(LoginCallback callback) { m_onLogin = std::move(callback); }
    void onFailure(FailureCallback callback) { m_onFailure = std::move(callback); }
    void setLog(Log log) { m_log = std::move(log); }

private:
    HttpResponse addUser(const HttpRequest&);
    void log(const std::string& line);

    const DiffieHellman& m_dh;
    ZeroconfInfo m_info;
    std::string m_activeUser;
    // Digests of the blobs already taken, newest last.
    std::deque<Sha1Digest> m_taken;
    LoginCallback m_onLogin;
    FailureCallback m_onFailure;
    Log m_log;
};

} // namespace App
