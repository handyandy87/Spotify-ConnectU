#include "FileStorage.h"
#include "CardFile.h"
#include "ReplacementFiles.h"

#include <cerrno>
#include <cstdio>
#include <fcntl.h>
#include <string>
#include <sys/stat.h>
#include <unistd.h>
#include <utility>

namespace App {

bool Storage::validPath(const std::string& path)
{
    if (path.empty() || path.size() > 200 || path[0] == '/' || path.back() == '/')
        return false;
    size_t start = 0;
    while (start <= path.size()) {
        size_t end = path.find('/', start);
        if (end == std::string::npos)
            end = path.size();
        auto part = path.substr(start, end - start);
        if (part.empty() || part == "." || part == "..")
            return false;
        start = end + 1;
    }
    for (unsigned char c : path) {
        if (c < 0x20 || c == '\\' || c == ':')
            return false;
    }
    return true;
}

FileStorage::FileStorage(std::string root)
    : m_root(std::move(root))
{
    while (m_root.size() > 1 && m_root.back() == '/')
        m_root.pop_back();
}

unsigned FileStorage::recoverAndPurgeReplacements()
{
    unsigned removed = 0;
    for (auto* name : { "credentials.bin", "settings.txt", "device-id.txt", "devices.txt" })
        removed += recover(name);
    return removed + Biscotti::recoverAndPurgeReplacementFiles(m_root, { "wiimote-calibration.txt.new", "compat.log.new" });
}

bool FileStorage::makeParents(const std::string& path)
{
    if (mkdir(m_root.c_str(), 0700) && errno != EEXIST)
        return false;
    for (size_t slash = path.find('/'); slash != std::string::npos; slash = path.find('/', slash + 1)) {
        if (mkdir(full(path.substr(0, slash)).c_str(), 0700) && errno != EEXIST)
            return false;
    }
    return true;
}

// A save that stopped between removing the old file and renaming the new one leaves only <name>.new,
// and it was synced whole before the old one went. With both there the save stopped before the old
// file went, so the old one is whole and the new one may not be.
unsigned FileStorage::recover(const std::string& path)
{
    auto target = full(path);
    auto written = target + ".new";
    struct stat info;
    if (stat(written.c_str(), &info) != 0 || !S_ISREG(info.st_mode))
        return 0;
    if (stat(target.c_str(), &info) == 0)
        return S_ISREG(info.st_mode) && unlink(written.c_str()) == 0;
    rename(written.c_str(), target.c_str());
    return 0;
}

bool FileStorage::read(const std::string& path, std::string& out)
{
    if (!validPath(path))
        return false;
    recover(path);
    // A failed read leaves out as it was.
    std::string data;
    if (!Present::readFile(full(path), data, data.max_size()))
        return false;
    out = std::move(data);
    return true;
}

bool FileStorage::write(const std::string& path, const std::string& data)
{
    if (!validPath(path) || !makeParents(path))
        return false;
    // The same bytes are already there, so nothing is written and nothing can be lost to a cut.
    std::string current;
    if (read(path, current) && current == data)
        return true;
    auto target = full(path);
    auto temporary = target + ".new";
    // 0600: the least access the file system allows. FAT has no owners, so there it changes nothing.
    int fd = open(temporary.c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0600);
    if (fd < 0)
        return false;
    size_t done = 0;
    bool ok = true;
    while (done < data.size()) {
        ssize_t wrote = ::write(fd, data.data() + done, data.size() - done);
        if (wrote <= 0) {
            ok = false;
            break;
        }
        done += static_cast<size_t>(wrote);
    }
    // syncNow, which syncs on any thread: on the engine thread a plain fsync returns before the sync.
    ok = ok && Present::syncNow(fd) == 0;
    ok = close(fd) == 0 && ok;
    bool oldGone = false;
    if (ok) {
        // FAT's rename doesn't replace a file that's there, so the old one goes first. The new bytes
        // are on the card by now, and read() finishes the rename if a cut lands in between.
        struct stat info;
        if (stat(target.c_str(), &info) == 0) {
            ok = unlink(target.c_str()) == 0;
            oldGone = ok;
        }
        ok = ok && rename(temporary.c_str(), target.c_str()) == 0;
    }
    // With the old file gone, the new one is the only copy and stays for read() to find.
    if (!ok && !oldGone)
        unlink(temporary.c_str());
    return ok;
}

bool FileStorage::remove(const std::string& path)
{
    return validPath(path) && unlink(full(path).c_str()) == 0;
}

bool FileStorage::exists(const std::string& path)
{
    struct stat info;
    if (validPath(path))
        recover(path);
    return validPath(path) && stat(full(path).c_str(), &info) == 0;
}

bool FileStorage::overwriteWithZeros(const std::string& fullPath)
{
    struct stat info;
    if (stat(fullPath.c_str(), &info) != 0)
        return true;
    int fd = open(fullPath.c_str(), O_WRONLY);
    if (fd < 0)
        return false;
    char zeros[512] = { };
    off_t left = info.st_size;
    bool ok = true;
    while (left > 0 && ok) {
        size_t chunk = left < static_cast<off_t>(sizeof(zeros)) ? static_cast<size_t>(left) : sizeof(zeros);
        ssize_t wrote = ::write(fd, zeros, chunk);
        ok = wrote > 0;
        left -= wrote > 0 ? wrote : 0;
    }
    ok = Present::syncNow(fd) == 0 && ok;
    close(fd);
    return ok;
}

bool FileStorage::wipe()
{
    bool ok = true;
    for (auto name : { std::string(kCredentialFile), std::string(kCredentialFile) + ".new", std::string(kCredentialFile) + ".tmp" }) {
        auto path = full(name);
        struct stat info;
        if (stat(path.c_str(), &info) != 0)
            continue;
        // The zeros go first, in case removing only drops the file's name.
        overwriteWithZeros(path);
        ok = unlink(path.c_str()) == 0 && ok;
    }
    return ok;
}

} // namespace App
