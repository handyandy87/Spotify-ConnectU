// Storage over a folder with POSIX calls: the SD card's sd:/wiiu/<app>/ on the console, a temp
// folder on the Mac.

#pragma once

#include "Storage.h"

#include <string>

namespace App {

class FileStorage : public Storage {
public:
    // root is the folder, made on the first write when it isn't there. Its parent has to exist.
    explicit FileStorage(std::string root);

    bool read(const std::string& path, std::string& out) override;
    bool write(const std::string& path, const std::string& data) override;
    bool remove(const std::string& path) override;
    bool exists(const std::string& path) override;
    bool wipe() override;

    // Before any reads or writes: recover the app's replacements, then remove superseded copies.
    unsigned recoverAndPurgeReplacements();

    const std::string& root() const { return m_root; }

private:
    std::string full(const std::string& path) const { return m_root + "/" + path; }
    unsigned recover(const std::string& path);
    bool makeParents(const std::string& path);
    bool overwriteWithZeros(const std::string& fullPath);

    std::string m_root;
};

} // namespace App
