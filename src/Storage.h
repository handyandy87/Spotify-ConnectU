// The app's own folder on the SD card, sd:/wiiu/<app>/, and nothing outside it. A path is relative
// to the folder, with no leading slash, no "..", no empty part, no backslash and no colon.

#pragma once

#include <string>

namespace App {

class Storage {
public:
    virtual ~Storage() = default;
    // Whether the path is one this folder may take.
    static bool validPath(const std::string& path);

    virtual bool read(const std::string& path, std::string& out) = 0;
    // The whole file or none of it: written beside it, flushed and renamed over it, so a power loss
    // leaves the old file or the new one. Made with the least access the file system allows, which
    // on FAT is nothing: the card has no owners.
    virtual bool write(const std::string& path, const std::string& data) = 0;
    virtual bool remove(const std::string& path) = 0;
    virtual bool exists(const std::string& path) = 0;
    // Overwrites with zeros and removes every file this folder holds under the credential's name
    // and the half-written files beside them. env.txt and the log stay.
    virtual bool wipe() = 0;
};

// The name the account's reusable credential is stored under.
inline constexpr const char* kCredentialFile = "credentials.bin";

} // namespace App
