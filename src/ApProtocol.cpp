#include "ApProtocol.h"

#include "ClientId.h"
#include "Protobuf.h"
#include "Sha1.h"

namespace App {

namespace {

void appendBe32(std::vector<uint8_t>& out, uint32_t value)
{
    out.push_back(static_cast<uint8_t>(value >> 24));
    out.push_back(static_cast<uint8_t>(value >> 16));
    out.push_back(static_cast<uint8_t>(value >> 8));
    out.push_back(static_cast<uint8_t>(value));
}

void wipeBytes(std::vector<uint8_t>& bytes)
{
    volatile uint8_t* p = bytes.data();
    for (size_t i = 0; i < bytes.size(); ++i)
        p[i] = 0;
    bytes.clear();
}

} // namespace

std::vector<uint8_t> buildClientHello(const std::vector<uint8_t>& publicKey, const uint8_t nonce[16], uint32_t platform)
{
    ProtoWriter buildInfo;
    buildInfo.varint(10, kProductClient);
    buildInfo.varint(20, kProductFlagNone);
    buildInfo.varint(30, platform);
    buildInfo.varint(40, kClientVersion);

    ProtoWriter dhHello;
    dhHello.bytes(10, publicKey);
    dhHello.varint(20, 1);
    ProtoWriter cryptoHello;
    cryptoHello.message(10, dhHello);

    ProtoWriter hello;
    hello.message(10, buildInfo);
    // CRYPTO_SUITE_SHANNON.
    hello.varint(30, 0);
    hello.message(50, cryptoHello);
    hello.bytes(60, nonce, 16);
    const uint8_t padding = 0x1e;
    hello.bytes(70, &padding, 1);

    std::vector<uint8_t> out { 0x00, 0x04 };
    appendBe32(out, static_cast<uint32_t>(2 + 4 + hello.data().size()));
    out.insert(out.end(), hello.data().begin(), hello.data().end());
    return out;
}

ApResponseKind parseApResponse(const uint8_t* data, size_t size, ApChallenge& challenge, uint32_t& loginFailed)
{
    challenge = ApChallenge();
    loginFailed = 0;
    ProtoField field;
    if (protoFindBytes(data, size, 30, field)) {
        uint64_t code = 0;
        protoFindVarint(field.data, field.size, 10, code);
        loginFailed = static_cast<uint32_t>(code);
        return ApResponseKind::LoginFailed;
    }
    if (protoFindBytes(data, size, 20, field))
        return ApResponseKind::Upgrade;
    ProtoField apChallenge, union_, dh, value;
    if (!protoFindBytes(data, size, 10, apChallenge) || !protoFindBytes(apChallenge.data, apChallenge.size, 10, union_)
        || !protoFindBytes(union_.data, union_.size, 10, dh) || !protoFindBytes(dh.data, dh.size, 10, value) || !value.size)
        return ApResponseKind::Malformed;
    challenge.gs.assign(value.data, value.data + value.size);
    if (protoFindBytes(dh.data, dh.size, 30, value))
        challenge.signature.assign(value.data, value.data + value.size);
    return ApResponseKind::Challenge;
}

void SessionKeys::wipe()
{
    volatile uint8_t* parts[] = { challenge.data(), send.data(), receive.data() };
    size_t sizes[] = { challenge.size(), send.size(), receive.size() };
    for (int p = 0; p < 3; ++p) {
        for (size_t i = 0; i < sizes[p]; ++i)
            parts[p][i] = 0;
    }
}

void deriveSessionKeys(const std::vector<uint8_t>& secret, const std::vector<uint8_t>& acc, SessionKeys& out)
{
    uint8_t data[100];
    for (uint8_t i = 1; i <= 5; ++i) {
        HmacSha1 mac(secret.data(), secret.size());
        mac.update(acc.data(), acc.size());
        mac.update(&i, 1);
        Sha1Digest part = mac.finish();
        for (size_t j = 0; j < part.size(); ++j)
            data[(i - 1) * 20 + j] = part[j];
    }
    Sha1Digest challenge = HmacSha1::mac(data, 20, acc.data(), acc.size());
    for (size_t i = 0; i < 20; ++i)
        out.challenge[i] = challenge[i];
    for (size_t i = 0; i < 32; ++i) {
        out.send[i] = data[20 + i];
        out.receive[i] = data[52 + i];
    }
    volatile uint8_t* wipe = data;
    for (size_t i = 0; i < sizeof(data); ++i)
        wipe[i] = 0;
}

std::vector<uint8_t> buildClientResponse(const std::array<uint8_t, 20>& challenge)
{
    ProtoWriter dh;
    dh.bytes(10, challenge.data(), challenge.size());
    ProtoWriter cryptoResponse;
    cryptoResponse.message(10, dh);
    ProtoWriter response;
    response.message(10, cryptoResponse);
    response.message(20, ProtoWriter());
    response.message(30, ProtoWriter());

    std::vector<uint8_t> out;
    appendBe32(out, static_cast<uint32_t>(4 + response.data().size()));
    out.insert(out.end(), response.data().begin(), response.data().end());
    wipeBytes(dh.data());
    wipeBytes(cryptoResponse.data());
    wipeBytes(response.data());
    return out;
}

std::vector<uint8_t> buildLogin(const LoginMaterial& login, const std::string& deviceId)
{
    ProtoWriter credentials;
    if (!login.userName.empty())
        credentials.string(10, login.userName);
    credentials.varint(20, login.authType);
    credentials.bytes(30, login.authData);

    ProtoWriter system;
    system.varint(10, kCpuUnknown);
    system.varint(60, kOsUnknown);
    system.string(90, systemInformationString());
    system.string(100, deviceId);

    ProtoWriter message;
    message.message(10, credentials);
    message.message(50, system);
    message.string(70, clientVersionString());
    std::vector<uint8_t> out = message.data();
    wipeBytes(credentials.data());
    wipeBytes(message.data());
    return out;
}

void ApWelcome::wipe()
{
    wipeBytes(reusable);
    userName.clear();
    reusableType = 0;
}

bool parseApWelcome(const uint8_t* data, size_t size, ApWelcome& out)
{
    out.wipe();
    ProtoReader reader(data, size);
    ProtoField field;
    bool haveName = false, haveCredential = false, haveType = false;
    while (reader.next(field)) {
        if (field.number == 10 && field.wireType == 2 && !haveName) {
            out.userName.assign(reinterpret_cast<const char*>(field.data), field.size);
            haveName = true;
        } else if (field.number == 30 && field.wireType == 0) {
            out.reusableType = static_cast<uint32_t>(field.value);
            haveType = true;
        } else if (field.number == 40 && field.wireType == 2 && !haveCredential) {
            out.reusable.assign(field.data, field.data + field.size);
            haveCredential = true;
        }
    }
    if (reader.failed() || !haveName || out.userName.empty() || !haveCredential || out.reusable.empty() || !haveType) {
        out.wipe();
        return false;
    }
    return true;
}

bool parseApLoginFailed(const uint8_t* data, size_t size, ApLoginFailure& out)
{
    out = ApLoginFailure();
    ProtoReader reader(data, size);
    ProtoField field;
    bool haveCode = false;
    while (reader.next(field)) {
        if (field.number == 10 && field.wireType == 0) {
            out.code = static_cast<uint32_t>(field.value);
            haveCode = true;
        } else if (field.number == 20 && field.wireType == 0)
            out.retryDelay = static_cast<int32_t>(field.value);
    }
    return haveCode && !reader.failed();
}

bool parsePlaintextLoginFailure(const std::vector<uint8_t>& bytes, uint32_t& code)
{
    if (bytes.size() < 5)
        return false;
    uint32_t length = uint32_t(bytes[0]) << 24 | uint32_t(bytes[1]) << 16 | uint32_t(bytes[2]) << 8 | bytes[3];
    if (length != bytes.size())
        return false;
    ApChallenge ignored;
    return parseApResponse(bytes.data() + 4, bytes.size() - 4, ignored, code) == ApResponseKind::LoginFailed;
}

const char* apErrorName(uint32_t code)
{
    switch (code) {
    case ApError::ProtocolError: return "ProtocolError";
    case ApError::TryAnotherAp: return "TryAnotherAP";
    case ApError::BadConnectionId: return "BadConnectionId";
    case ApError::TravelRestriction: return "TravelRestriction";
    case ApError::PremiumAccountRequired: return "PremiumAccountRequired";
    case ApError::BadCredentials: return "BadCredentials";
    case ApError::CouldNotValidateCredentials: return "CouldNotValidateCredentials";
    case ApError::AccountExists: return "AccountExists";
    case ApError::ExtraVerificationRequired: return "ExtraVerificationRequired";
    case ApError::InvalidAppKey: return "InvalidAppKey";
    case ApError::ApplicationBanned: return "ApplicationBanned";
    }
    return "Unknown";
}

const char* apErrorText(uint32_t code)
{
    switch (code) {
    case ApError::ProtocolError: return "The service didn't understand this console's sign-in.";
    case ApError::TryAnotherAp: return "No server would take the sign-in.";
    case ApError::BadConnectionId: return "The service dropped the sign-in partway.";
    case ApError::TravelRestriction: return "This account can't be used from the country the console is in.";
    case ApError::PremiumAccountRequired: return "This account needs Premium to play on other devices.";
    case ApError::BadCredentials: return "The sign-in didn't work. Pair from your phone again.";
    case ApError::CouldNotValidateCredentials: return "The service couldn't check the sign-in. Pair from your phone again.";
    case ApError::AccountExists: return "The service refused the sign-in for this account.";
    case ApError::ExtraVerificationRequired: return "The account needs another check. Sign in on your phone, then pair again.";
    case ApError::InvalidAppKey: return "The service turned this app down.";
    case ApError::ApplicationBanned: return "The service has blocked this app.";
    }
    return "The service refused the sign-in.";
}

LoginFailureAction apErrorAction(uint32_t code)
{
    switch (code) {
    case ApError::TryAnotherAp:
        return LoginFailureAction::NextAccessPoint;
    case ApError::BadCredentials:
    case ApError::CouldNotValidateCredentials:
    case ApError::PremiumAccountRequired:
    case ApError::ExtraVerificationRequired:
        return LoginFailureAction::Repair;
    default:
        return LoginFailureAction::Stop;
    }
}

} // namespace App
