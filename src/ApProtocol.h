// The access point's messages, built and parsed with no socket in sight, so the Mac tests each one.
//
// The handshake is three plaintext messages. ClientHello goes out as 00 04, a 32-bit big-endian
// length that counts those 2 bytes and itself, and the protobuf. APResponseMessage comes back as a
// 32-bit length that counts itself and the protobuf. ClientResponsePlaintext goes out the same way,
// with no 00 04. The keys come from the DH secret and acc, the exact bytes of the first two
// messages: data = HMAC-SHA1(secret, acc || i) for i = 1 to 5, the challenge answer is
// HMAC-SHA1(data[0:20], acc), the send key data[20:52] and the receive key data[52:84]. The secret
// is the minimal big-endian number with no leading zero bytes, so about 1 in 256 is 95 bytes.
//
// After that every message is a Shannon packet: Login (0xab) out, APWelcome (0xac) or AuthFailure
// (0xad) back, then pings and whatever the service sends.
//
// The framing, the field numbers and the key derivation follow librespot's handshake and its copy
// of the protobuf definitions.

#pragma once

#include "PairingBlob.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace App {

namespace PacketType {
inline constexpr uint8_t SecretBlock = 0x02;
inline constexpr uint8_t Ping = 0x04;
inline constexpr uint8_t CountryCode = 0x1b;
inline constexpr uint8_t Pong = 0x49;
inline constexpr uint8_t PongAck = 0x4a;
inline constexpr uint8_t ProductInfo = 0x50;
inline constexpr uint8_t LegacyWelcome = 0x69;
inline constexpr uint8_t LicenseVersion = 0x76;
inline constexpr uint8_t Login = 0xab;
inline constexpr uint8_t ApWelcome = 0xac;
inline constexpr uint8_t AuthFailure = 0xad;
} // namespace PacketType

// The cap on a plaintext handshake message from the server. A real APResponseMessage is a few
// hundred bytes.
constexpr size_t kMaxPlaintextMessage = 16 * 1024;

// The framed ClientHello: the DH public value, 16 random bytes of nonce and the platform from
// ClientId.h (or the override).
std::vector<uint8_t> buildClientHello(const std::vector<uint8_t>& publicKey, const uint8_t nonce[16], uint32_t platform);

struct ApChallenge {
    std::vector<uint8_t> gs;
    std::vector<uint8_t> signature;
};

enum class ApResponseKind {
    Challenge,
    // The server refused at this step, with the code in loginFailed.
    LoginFailed,
    // The client is too old for the service.
    Upgrade,
    // Not a protobuf, or a challenge with no DH value in it.
    Malformed,
};

// The APResponseMessage's protobuf, without its length.
ApResponseKind parseApResponse(const uint8_t* data, size_t size, ApChallenge& challenge, uint32_t& loginFailed);

struct SessionKeys {
    std::array<uint8_t, 20> challenge;
    std::array<uint8_t, 32> send;
    std::array<uint8_t, 32> receive;
    void wipe();
    ~SessionKeys() { wipe(); }
};

void deriveSessionKeys(const std::vector<uint8_t>& secret, const std::vector<uint8_t>& acc, SessionKeys& out);

// The framed ClientResponsePlaintext with the challenge answer and the two empty messages the
// server wants there.
std::vector<uint8_t> buildClientResponse(const std::array<uint8_t, 20>& challenge);

// The Login packet's payload, ClientResponseEncrypted: the credential and the system info from
// ClientId.h with the device id.
std::vector<uint8_t> buildLogin(const LoginMaterial&, const std::string& deviceId);

struct ApWelcome {
    std::string userName;
    uint32_t reusableType { 0 };
    std::vector<uint8_t> reusable;
    void wipe();
    ~ApWelcome() { wipe(); }
};

// False when it isn't a protobuf, or has no user name or no reusable credential.
bool parseApWelcome(const uint8_t* data, size_t size, ApWelcome& out);

struct ApLoginFailure {
    uint32_t code { 0 };
    int32_t retryDelay { 0 };
};

bool parseApLoginFailed(const uint8_t* data, size_t size, ApLoginFailure& out);

// The plaintext APResponseMessage carrying a login failure that a server sends in place of the
// first Shannon packet when the challenge answer was wrong: its 32-bit length and its protobuf.
// False unless bytes is exactly that.
bool parsePlaintextLoginFailure(const std::vector<uint8_t>& bytes, uint32_t& code);

namespace ApError {
inline constexpr uint32_t ProtocolError = 0;
inline constexpr uint32_t TryAnotherAp = 2;
inline constexpr uint32_t BadConnectionId = 5;
inline constexpr uint32_t TravelRestriction = 9;
inline constexpr uint32_t PremiumAccountRequired = 11;
inline constexpr uint32_t BadCredentials = 12;
inline constexpr uint32_t CouldNotValidateCredentials = 13;
inline constexpr uint32_t AccountExists = 14;
inline constexpr uint32_t ExtraVerificationRequired = 15;
inline constexpr uint32_t InvalidAppKey = 16;
inline constexpr uint32_t ApplicationBanned = 17;
} // namespace ApError

enum class LoginFailureAction {
    // Move on to the next access point.
    NextAccessPoint,
    // The credential is no good: drop the stored one and pair again.
    Repair,
    // Say so and stop.
    Stop,
};

const char* apErrorName(uint32_t code);
// The sentence the page shows for the code.
const char* apErrorText(uint32_t code);
LoginFailureAction apErrorAction(uint32_t code);

} // namespace App
