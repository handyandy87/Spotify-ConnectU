// The pairing's crypto against vectors worked out offline (test/zeroconf-vectors.py) and the
// published ones: SHA-1, HMAC, PBKDF2, AES, base64, the modular exponentiation, the DH exchange and
// both blob layers, with the ways a blob can be wrong. Prints how long the DH steps take here.

#include "Aes.h"
#include "Base64.h"
#include "DiffieHellman.h"
#include "PairingBlob.h"
#include "Sha1.h"
#include "Wipe.h"
#include "check.h"
#include "fake/FakeRandom.h"
#include "vectors.h"

#include <chrono>
#include <cstring>

using namespace App;

namespace {

std::vector<uint8_t> bytesOf(const std::string& text)
{
    return { text.begin(), text.end() };
}

void testSha1(VectorSection& v)
{
    auto empty = Sha1::digest(nullptr, 0);
    check(toHex(empty.data(), 20) == "da39a3ee5e6b4b0d3255bfef95601890afd80709", "sha1 of nothing");
    auto abc = bytesOf("abc");
    check(toHex(Sha1::digest(abc.data(), abc.size()).data(), 20) == "a9993e364706816aba3e25717850c26c9cd0d89d", "sha1 of abc");
    auto input = fromHex(v["sha1_input"]);
    check(toHex(Sha1::digest(input.data(), input.size()).data(), 20) == v["sha1"], "sha1 of 1000 bytes");
    Sha1 pieces;
    for (size_t at = 0; at < input.size(); at += 7)
        pieces.update(input.data() + at, input.size() - at < 7 ? input.size() - at : 7);
    check(toHex(pieces.finish().data(), 20) == v["sha1"], "sha1 fed in pieces");
    auto key = fromHex(v["hmac_key"]);
    check(toHex(HmacSha1::mac(key.data(), key.size(), input.data(), input.size()).data(), 20) == v["hmac"], "hmac with a long key");
    auto jefe = bytesOf("Jefe");
    auto what = bytesOf("what do ya want for nothing?");
    check(toHex(HmacSha1::mac(jefe.data(), jefe.size(), what.data(), what.size()).data(), 20)
            == "effcdf6ae5eb2fa2d27416d5f184df9c259a7c79",
        "hmac, RFC 2202 case 2");
    uint8_t derived[25];
    auto password = bytesOf("password");
    auto salt = bytesOf("salt");
    pbkdf2Sha1(password.data(), password.size(), salt.data(), salt.size(), 4096, derived, sizeof(derived));
    check(toHex(derived, sizeof(derived)) == v["pbkdf2"], "pbkdf2, two blocks");
}

void testAes(VectorSection& v)
{
    // FIPS-197 appendix C.1.
    auto key = fromHex("000102030405060708090a0b0c0d0e0f");
    auto plain = fromHex("00112233445566778899aabbccddeeff");
    uint8_t out[16];
    Aes aes128(key.data(), key.size());
    aes128.encryptBlock(plain.data(), out);
    check(toHex(out, 16) == "69c4e0d86a7b0430d8cdb78070b4c55a", "aes-128, FIPS-197");
    aes128.decryptBlock(out, out);
    check(toHex(out, 16) == toHex(plain), "aes-128 decrypt");
    auto key192 = fromHex("000102030405060708090a0b0c0d0e0f1011121314151617");
    Aes aes192(key192.data(), key192.size());
    aes192.encryptBlock(plain.data(), out);
    check(toHex(out, 16) == "dda97ca4864cdfe06eaf70a0ec0d7191", "aes-192, FIPS-197");
    check(!Aes(key.data(), 32).valid() && !Aes(key.data(), 15).valid(), "aes refuses other key sizes");

    auto k = fromHex(v["aes192_key"]);
    auto data = fromHex(v["aes_plain"]);
    Aes ecb(k.data(), k.size());
    std::vector<uint8_t> enc(data.size());
    for (size_t at = 0; at < data.size(); at += 16)
        ecb.encryptBlock(data.data() + at, enc.data() + at);
    check(toHex(enc) == v["aes192_ecb"], "aes-192 ecb");
    for (size_t at = 0; at < enc.size(); at += 16)
        ecb.decryptBlock(enc.data() + at, enc.data() + at);
    check(enc == data, "aes-192 ecb decrypt");

    auto k128 = fromHex(v["aes128_key"]);
    auto iv = fromHex(v["ctr_iv"]);
    std::vector<uint8_t> stream(data.begin(), data.begin() + 50);
    aesCtr(Aes(k128.data(), 16), iv.data(), stream.data(), stream.size());
    check(toHex(stream) == v["aes128_ctr"], "aes-128 ctr, counter carrying across 64 bits");
}

void testBase64()
{
    std::vector<uint8_t> out;
    check(base64Encode(reinterpret_cast<const uint8_t*>("foobar"), 6) == "Zm9vYmFy", "base64 encode");
    check(base64Encode(reinterpret_cast<const uint8_t*>("fooba"), 5) == "Zm9vYmE=", "base64 encode, one pad");
    check(base64Decode("Zm9vYg==", out) && std::string(out.begin(), out.end()) == "foob", "base64 decode, two pads");
    check(base64Decode("", out) && out.empty(), "base64 decode, empty");
    check(!base64Decode("Zm9vY", out), "base64 refuses a bad length");
    check(!base64Decode("Zm=vYmFy", out), "base64 refuses padding in the middle");
    check(!base64Decode("Zm9v\nYmFy", out), "base64 refuses a line break");
    check(!base64Decode("Zm9vYmF-", out), "base64 refuses the URL alphabet");
}

void testModExp(VectorSection& v)
{
    for (const char* bits : { "768", "1024" }) {
        auto m = fromHex(v[std::string("mod") + bits]);
        auto b = fromHex(v[std::string("base") + bits]);
        auto e = fromHex(v[std::string("exp") + bits]);
        std::vector<uint8_t> out;
        bool ok = modExp(b.data(), b.size(), e.data(), e.size(), m.data(), m.size(), out);
        check(ok && toHex(out) == v[std::string("pow") + bits], (std::string("modexp ") + bits + " bits").c_str());
    }
    std::vector<uint8_t> out;
    const uint8_t seven = 7, three = 3, even = 10, big[2] = { 1, 0 };
    check(modExp(&seven, 1, &three, 1, &seven + 0, 0, out) == false, "modexp refuses no modulus");
    check(!modExp(&seven, 1, &three, 1, &even, 1, out), "modexp refuses an even modulus");
    check(!modExp(big, 2, &three, 1, &seven, 1, out), "modexp refuses a base longer than the modulus");
    const uint8_t thirteen = 13, four = 4;
    check(modExp(&four, 1, &thirteen, 1, &seven, 1, out) && out.size() == 1 && out[0] == 4, "modexp 4^13 mod 7");
    check(modExp(&four, 1, nullptr, 0, &seven, 1, out) && out.size() == 1 && out[0] == 1, "modexp to the power 0");
}

void testDh(std::map<std::string, VectorSection>& all)
{
    for (const char* name : { "pair", "zero" }) {
        auto& v = all[name];
        DiffieHellman dh;
        auto priv = fromHex(v["device_private"]);
        check(dh.setPrivateKey(priv.data(), priv.size()), (std::string(name) + ": private key taken").c_str());
        check(toHex(dh.publicKey()) == v["device_public"], (std::string(name) + ": public key").c_str());
        std::vector<uint8_t> client;
        base64Decode(v["client_key_b64"], client);
        std::vector<uint8_t> secret;
        check(dh.sharedSecret(client.data(), client.size(), secret) && toHex(secret) == v["shared"],
            (std::string(name) + ": shared secret, " + std::to_string(secret.size()) + " bytes").c_str());
    }

    DiffieHellman dh;
    auto priv = fromHex(all["pair"]["device_private"]);
    dh.setPrivateKey(priv.data(), priv.size());
    std::vector<uint8_t> secret;
    std::vector<uint8_t> tooLong(kDhPrimeBytes + 1, 0x11);
    check(!dh.sharedSecret(tooLong.data(), tooLong.size(), secret), "a 97-byte client key is refused");
    const uint8_t one = 1;
    check(!dh.sharedSecret(&one, 1, secret), "the client key 1 is refused");
    std::vector<uint8_t> pMinusOne(dhPrime(), dhPrime() + kDhPrimeBytes);
    pMinusOne.back() -= 1;
    check(!dh.sharedSecret(pMinusOne.data(), pMinusOne.size(), secret), "the client key p - 1 is refused");
    std::vector<uint8_t> p(dhPrime(), dhPrime() + kDhPrimeBytes);
    check(!dh.sharedSecret(p.data(), p.size(), secret), "the client key p is refused");
    std::vector<uint8_t> tooLongPriv(kDhPrivateBytes + 1, 1);
    check(!DiffieHellman().setPrivateKey(tooLongPriv.data(), tooLongPriv.size()), "a 96-byte private key is refused");

    FakeRandom random;
    DiffieHellman fresh;
    check(fresh.generate(random) && fresh.publicKey().size() >= 90, "a key from random");

    // How long the device's two exponentiations take here.
    std::vector<uint8_t> client;
    base64Decode(all["pair"]["client_key_b64"], client);
    const int rounds = 50;
    auto start = std::chrono::steady_clock::now();
    for (int i = 0; i < rounds; ++i) {
        DiffieHellman timed;
        timed.setPrivateKey(priv.data(), priv.size());
        timed.sharedSecret(client.data(), client.size(), secret);
    }
    double us = std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now() - start).count() / rounds;
    printf("TIME dh public key and shared secret: %.0f us here for both\n", us);
}

void testBlob(std::map<std::string, VectorSection>& all)
{
    for (const char* name : { "pair", "zero" }) {
        auto& v = all[name];
        DiffieHellman dh;
        auto priv = fromHex(v["device_private"]);
        dh.setPrivateKey(priv.data(), priv.size());
        LoginMaterial login;
        auto error = openAddUserBlob(dh, v["device_id"], v["user"], v["blob_b64"], v["client_key_b64"], login);
        check(error == BlobError::None, (std::string(name) + ": blob opens").c_str(), blobErrorName(error));
        check(login.userName == v["user"] && login.authType == std::stoul(v["auth_type"]) && toHex(login.authData) == v["auth_data"],
            (std::string(name) + ": login, " + std::to_string(login.authData.size()) + " bytes of auth data").c_str());
    }

    auto& v = all["pair"];
    DiffieHellman dh;
    auto priv = fromHex(v["device_private"]);
    dh.setPrivateKey(priv.data(), priv.size());
    LoginMaterial login;
    std::vector<uint8_t> blob;
    base64Decode(v["blob_b64"], blob);

    auto flipped = blob;
    flipped[20] ^= 1;
    check(openAddUserBlob(dh, v["device_id"], v["user"], base64Encode(flipped.data(), flipped.size()), v["client_key_b64"], login)
            == BlobError::Mac,
        "a changed ciphertext fails the HMAC");
    flipped = blob;
    flipped.back() ^= 0x80;
    check(openAddUserBlob(dh, v["device_id"], v["user"], base64Encode(flipped.data(), flipped.size()), v["client_key_b64"], login)
            == BlobError::Mac,
        "a changed HMAC fails");
    check(openAddUserBlob(dh, v["device_id"], v["user"], v["blob_b64"], all["zero"]["client_key_b64"], login) == BlobError::Mac,
        "another phone's key fails the HMAC");
    std::vector<uint8_t> shortBlob(blob.begin(), blob.begin() + 35);
    check(openAddUserBlob(dh, v["device_id"], v["user"], base64Encode(shortBlob.data(), shortBlob.size()), v["client_key_b64"], login)
            == BlobError::Short,
        "a 35-byte blob is too short");
    check(openAddUserBlob(dh, v["device_id"], v["user"], "", v["client_key_b64"], login) == BlobError::Short, "an empty blob is too short");
    check(openAddUserBlob(dh, v["device_id"], v["user"], v["blob_b64"] + "!", v["client_key_b64"], login) == BlobError::Encoding,
        "a blob that isn't base64");
    std::vector<uint8_t> bigKey(kDhPrimeBytes + 4, 0x42);
    check(openAddUserBlob(dh, v["device_id"], v["user"], v["blob_b64"], base64Encode(bigKey.data(), bigKey.size()), login)
            == BlobError::Key,
        "a 100-byte client key");
    // The login blob has no checksum of its own, so the wrong key gives either a refusal or bytes
    // that aren't the login.
    auto wrongKey = [&](const std::string& deviceId, const std::string& user) {
        auto error = openAddUserBlob(dh, deviceId, user, v["blob_b64"], v["client_key_b64"], login);
        return error == BlobError::Login || (error == BlobError::None && toHex(login.authData) != v["auth_data"]);
    };
    check(wrongKey(v["device_id"], "someone.else"), "the wrong user name doesn't give the login");
    check(wrongKey("0000000000000000000000000000000000000000", v["user"]), "the wrong device id doesn't give the login");
    openAddUserBlob(dh, v["device_id"], v["user"], v["blob_b64"], v["client_key_b64"], login);
    check(openAddUserBlob(dh, v["device_id"], v["user"], "", v["client_key_b64"], login) == BlobError::Short
            && login.authData.empty() && login.userName.empty(),
        "a failed open leaves no login behind");

    // The inner layer with a length that runs past the end: every truncation of a good one.
    auto text = bytesOf(v["inner_b64"]);
    std::vector<uint8_t> inner;
    base64Decode(v["inner_b64"], inner);
    int refused = 0;
    for (size_t size = 0; size < inner.size(); size += 16) {
        std::vector<uint8_t> cut(inner.begin(), inner.begin() + size);
        auto encoded = base64Encode(cut.data(), cut.size());
        if (openLoginBlob(v["device_id"], v["user"], bytesOf(encoded), login) != BlobError::None)
            ++refused;
    }
    check(refused == static_cast<int>((inner.size() + 15) / 16), "every truncated login blob is refused",
        std::to_string(refused) + " of " + std::to_string((inner.size() + 15) / 16));
    std::vector<uint8_t> odd(inner.begin(), inner.end() - 1);
    auto oddText = base64Encode(odd.data(), odd.size());
    check(openLoginBlob(v["device_id"], v["user"], bytesOf(oddText), login) == BlobError::Login, "a login blob that isn't whole blocks");
    check(openLoginBlob(v["device_id"], v["user"], text, login) == BlobError::None, "the login blob alone opens");
}

void testWipe()
{
    std::string text = "secret";
    wipeMemory(&text[0], 3);
    check(text == std::string("\0\0\0ret", 6), "wipeMemory zeroes the bytes it's given and no more");
    // The buffers stay where they are after the clear, so what they held can still be looked at.
    std::vector<uint8_t> bytes { 1, 2, 3 };
    const volatile char* textAt = text.data();
    const volatile uint8_t* bytesAt = bytes.data();
    wipeString(text);
    wipeBytes(bytes);
    check(text.empty() && bytes.empty(), "a wiped secret is empty");
    check(!textAt[3] && !textAt[4] && !textAt[5] && !bytesAt[0] && !bytesAt[1] && !bytesAt[2], "and its bytes are zeros");
    wipeString(text);
    wipeBytes(bytes);
    check(text.empty() && bytes.empty(), "wiping an empty one does nothing");
}

} // namespace

int main()
{
    auto vectors = loadVectors();
    check(vectors.count("pair") && vectors.count("zero") && vectors.count("primitives"), "vectors read");
    if (failures)
        return 1;
    testSha1(vectors["primitives"]);
    testAes(vectors["primitives"]);
    testBase64();
    testModExp(vectors["primitives"]);
    testDh(vectors);
    testBlob(vectors);
    testWipe();
    printf("%d failed\n", failures);
    return failures ? 1 : 0;
}
