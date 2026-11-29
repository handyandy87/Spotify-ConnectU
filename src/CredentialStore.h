// The reusable credential on the SD card, sd:/wiiu/<app>/credentials.bin, so the next start signs
// in without a phone. Written only when persistent login is on, through Storage's write, which
// puts it beside the old one and renames it over, so a power loss leaves one or the other.
//
// The file holds the account's user name and the credential the welcome gave, and nothing else:
// "CNC" and a version byte of 1, the name's length (16 bits, big-endian) and the name, the
// credential's type (32 bits, big-endian), its length (16 bits, big-endian) and its bytes. It isn't
// encrypted: the card is FAT, which has no owners or permissions, and anyone holding the card can
// copy the file. Forgetting the account overwrites it with zeros and removes it.

#pragma once

#include "PairingBlob.h"
#include "Storage.h"

#include <cstddef>
#include <string>

namespace App {

constexpr size_t kMaxStoredUserName = 255;
constexpr size_t kMaxStoredCredential = 4096;

// False when the name is empty or over kMaxStoredUserName, or the credential is empty or over
// kMaxStoredCredential.
bool encodeCredential(const LoginMaterial&, std::string& out);
// False, with out empty, unless the text is exactly one credential in the format above.
bool decodeCredential(const std::string& text, LoginMaterial& out);

class CredentialStore {
public:
    CredentialStore(Storage& storage, bool persist)
        : m_storage(storage)
        , m_persist(persist)
    {
    }

    bool persist() const { return m_persist; }
    // The stored credential. False when persistent login is off, there is none, or the file isn't
    // one; a file that isn't one gets wiped.
    bool load(LoginMaterial& out);
    // Keeps the credential when persistent login is on. False when it's off or the write failed.
    bool save(const LoginMaterial&);
    // Overwrites and removes the file. True when nothing is left.
    bool forget();

private:
    Storage& m_storage;
    bool m_persist;
};

} // namespace App
