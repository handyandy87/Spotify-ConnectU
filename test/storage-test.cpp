// FileStorage in a temp folder, and FakeStorage against the same rules: the path check, an atomic
// write, the access bits, and wipe().

#include "CredentialStore.h"
#include "Config.h"
#include "FileStorage.h"
#include "ZeroconfHandler.h"
#include "check.h"
#include "fake/FakeStorage.h"
#include "fake/FakeRandom.h"

#include <cstdio>
#include <cstdlib>
#include <dirent.h>
#include <dlfcn.h>
#include <fstream>
#include <string>
#include <sys/stat.h>
#include <unistd.h>
#include <vector>

// FILE* calls this program makes while a check watches. These stand in front of the Mac's own, so
// FileStorage's calls land here too.
static bool watching = false;
static int stdioCalls = 0;

template<typename Function>
static Function real(const char* name)
{
    return reinterpret_cast<Function>(dlsym(RTLD_NEXT, name));
}

extern "C" FILE* fopen(const char* path, const char* mode)
{
    stdioCalls += watching;
    static auto next = real<FILE* (*)(const char*, const char*)>("fopen");
    return next(path, mode);
}

extern "C" int fclose(FILE* file)
{
    stdioCalls += watching;
    static auto next = real<int (*)(FILE*)>("fclose");
    return next(file);
}

extern "C" size_t fread(void* buffer, size_t size, size_t count, FILE* file)
{
    stdioCalls += watching;
    static auto next = real<size_t (*)(void*, size_t, size_t, FILE*)>("fread");
    return next(buffer, size, count, file);
}

extern "C" size_t fwrite(const void* buffer, size_t size, size_t count, FILE* file)
{
    stdioCalls += watching;
    static auto next = real<size_t (*)(const void*, size_t, size_t, FILE*)>("fwrite");
    return next(buffer, size, count, file);
}

using namespace App;

namespace {

std::vector<std::string> listing(const std::string& dir)
{
    std::vector<std::string> names;
    if (DIR* d = opendir(dir.c_str())) {
        while (auto* entry = readdir(d)) {
            std::string name = entry->d_name;
            if (name != "." && name != "..")
                names.push_back(name);
        }
        closedir(d);
    }
    return names;
}

bool has(const std::vector<std::string>& names, const std::string& name)
{
    for (auto& n : names) {
        if (n == name)
            return true;
    }
    return false;
}

void rules(Storage& storage, const char* kind)
{
    std::string label = kind;
    std::string out;
    check(!storage.read("missing.bin", out) && !storage.exists("missing.bin"), "a missing file isn't there", label);
    check(storage.write("a.txt", "one") && storage.read("a.txt", out) && out == "one", "write then read", label);
    check(storage.write("a.txt", "two") && storage.read("a.txt", out) && out == "two", "a write replaces", label);
    check(storage.write("empty.bin", "") && storage.read("empty.bin", out) && out.empty() && storage.exists("empty.bin"), "an empty file", label);
    std::string binary("\0\1\2\xff\0", 5);
    check(storage.write("bin", binary) && storage.read("bin", out) && out == binary, "bytes that aren't text", label);
    check(storage.remove("a.txt") && !storage.exists("a.txt") && !storage.remove("a.txt"), "remove", label);
    for (auto bad : { "", "/etc/passwd", "../x", "a/../b", "a//b", "./a", "a/", "a\\b", "c:x", "sd:/x", "..", "a/.." }) {
        check(!Storage::validPath(bad) && !storage.write(bad, "x") && !storage.read(bad, out) && !storage.exists(bad) && !storage.remove(bad),
            "a path outside the folder is refused", std::string(label) + " \"" + bad + "\"");
    }
    check(Storage::validPath("a") && Storage::validPath("sub/a.txt") && Storage::validPath("a.b-c_d"), "ordinary paths are fine", label);
    check(!Storage::validPath(std::string(201, 'a')), "a very long path is refused", label);
}

} // namespace

int main()
{
    std::string base = getenv("TMPDIR") && *getenv("TMPDIR") ? getenv("TMPDIR") : "/tmp";
    while (base.size() > 1 && base.back() == '/')
        base.pop_back();
    std::string patternText = base + "/connect-storage-XXXXXX";
    char* pattern = patternText.data();
    if (!mkdtemp(pattern)) {
        printf("FAIL no temp folder\n");
        return 1;
    }
    std::string root = std::string(pattern) + "/data";

    FileStorage storage(root);
    // The folder doesn't exist until the first write, and only its parent has to.
    check(!storage.exists("x"), "no folder yet");
    check(storage.recoverAndPurgeReplacements() == 0 && access(root.c_str(), F_OK) != 0, "startup recovery leaves a missing folder alone");
    rules(storage, "file");
    FakeStorage fake;
    rules(fake, "fake");

    LoginMaterial login;
    login.userName = "saved-user";
    login.authType = 1;
    login.authData = { 1, 2, 3, 4 };
    std::string credential;
    check(encodeCredential(login, credential), "a valid credential for startup recovery");
    std::vector<std::pair<std::string, std::string>> saved {
        { "credentials.bin", credential },
        { "settings.txt", savedSettingsText(320, false, true, false) },
        { "device-id.txt", "0123456789abcdef0123456789abcdef01234567\n" },
        { "devices.txt", "account=6f13124fba4ab3e8\n0123456789abcdef0123456789abcdef01234567=1,Phone\n" },
        { "wiimote-calibration.txt", "0.1,0.9,0.1,0.9\n" },
        { "compat.log", "# compat log v1, 0 entries, 0 ignored\n" },
    };
    auto put = [&](const std::string& name, const std::string& bytes) {
        std::ofstream file(root + "/" + name, std::ios::binary);
        file << bytes;
        check(file.good(), "a replacement is written", name);
    };
    for (auto& file : saved)
        put(file.first + ".new", file.second);
    put("user.new", "user bytes");
    put("user.part", "user bytes");
    check(storage.recoverAndPurgeReplacements() == 0, "replacement-only startup recovers without purging state");
    for (auto& file : saved) {
        std::string bytes;
        check(!has(listing(root), file.first + ".new") && storage.read(file.first, bytes) && bytes == file.second,
            "the only copy survives startup and is promoted", file.first);
    }
    CredentialStore recovered(storage, true);
    LoginMaterial loaded;
    check(recovered.load(loaded) && loaded.userName == login.userName && loaded.authType == login.authType && loaded.authData == login.authData,
        "the recovered credential still signs in the same user");
    Config settings;
    std::string settingsText;
    check(storage.read("settings.txt", settingsText), "recovered settings are readable");
    applySavedSettings(settings, settingsText);
    check(settings.bitrate == 320 && !settings.normalize && settings.lyrics && !settings.gamePadPage, "recovered settings keep their saved values");
    FakeRandom random;
    check(loadDeviceId(storage, random) == "0123456789abcdef0123456789abcdef01234567", "startup keeps the recovered device identity");

    for (auto& file : saved)
        put(file.first + ".new", "stale replacement");
    check(storage.recoverAndPurgeReplacements() == saved.size(), "only superseded replacements are purged");
    for (auto& file : saved) {
        std::string bytes;
        check(!has(listing(root), file.first + ".new") && storage.read(file.first, bytes) && bytes == file.second,
            "the canonical state wins over a stale replacement", file.first);
    }
    for (auto& file : saved) {
        unlink((root + "/" + file.first).c_str());
        put(file.first + ".new", "garbage");
    }
    check(storage.recoverAndPurgeReplacements() == 0, "unvalidated replacement-only bytes are not purged");
    for (auto& file : saved) {
        std::string bytes;
        check(storage.read(file.first, bytes) && bytes == "garbage", "content validation stays with the file's owner", file.first);
    }
    auto names = listing(root);
    check(has(names, "user.new") && has(names, "user.part") && has(names, "empty.bin"), "other files survive startup cleanup");
    check(storage.recoverAndPurgeReplacements() == 0, "cleanup with no replacements");

    // Atomic write: nothing is left beside the file, and a nested path makes its folders.
    check(storage.write("sub/deep.txt", "d"), "a path with a folder in it");
    check(!has(listing(root), "a.txt.new") && !has(listing(root + "/sub"), "deep.txt.new"), "no half-written file is left");

    // A write that can't finish keeps the old file: the new name is a folder, so the open fails.
    check(storage.write("keep.bin", "old"), "a file to keep");
    mkdir((root + "/keep.bin.new").c_str(), 0700);
    std::string out;
    check(!storage.write("keep.bin", "new") && storage.read("keep.bin", out) && out == "old", "a failed write leaves the old file");
    rmdir((root + "/keep.bin.new").c_str());
    check(storage.write("keep.bin", "new") && storage.read("keep.bin", out) && out == "new", "and the next write goes through");

    // A cut after the old file went: only the synced .new is left, and the next read finishes it.
    check(storage.write("cut.bin", "old"), "a file to cut");
    unlink((root + "/cut.bin").c_str());
    {
        std::ofstream whole(root + "/cut.bin.new");
        whole << "newer";
    }
    check(storage.exists("cut.bin") && storage.read("cut.bin", out) && out == "newer", "a cut save is finished on read");
    check(!has(listing(root), "cut.bin.new"), "and the .new name is gone");
    // A cut before the old file went: both are there, the old one is whole, the new one may not be.
    {
        std::ofstream partial(root + "/cut.bin.new");
        partial << "ne";
    }
    check(storage.read("cut.bin", out) && out == "newer" && !has(listing(root), "cut.bin.new"), "a half-written .new is dropped");

    // The same bytes again write nothing: the file's time and a stale .new both stay as they were.
    check(storage.write("same.bin", "bytes"), "a file to repeat");
    struct stat before;
    stat((root + "/same.bin").c_str(), &before);
    {
        std::ofstream marker(root + "/same.bin.new");
        marker << "marker";
    }
    check(storage.write("same.bin", "bytes"), "the same bytes");
    struct stat after;
    stat((root + "/same.bin").c_str(), &after);
    check(before.st_ino == after.st_ino && before.st_mtime == after.st_mtime, "an unchanged write leaves the file alone");
    check(storage.write("same.bin", "other") && storage.read("same.bin", out) && out == "other", "changed bytes go through");

    // Reads, writes and the same-bytes check go through descriptors, never FILE*.
    stdioCalls = 0;
    watching = true;
    bool through = storage.write("plain.txt", "one") && storage.read("plain.txt", out) && out == "one"
        && storage.write("plain.txt", "one") && storage.write("plain.txt", "two") && storage.exists("plain.txt");
    watching = false;
    check(through && stdioCalls == 0, "no FILE* call in a read or a write");

    // A read that fails, here of a folder, leaves out as it was.
    out = "kept";
    check(!storage.read("sub", out) && out == "kept", "a failed read leaves out alone");

    // 0600, which is as little as the file system allows.
    check(storage.write(kCredentialFile, "secret-credential"), "the credential is written");
    struct stat info;
    check(stat((root + "/" + kCredentialFile).c_str(), &info) == 0 && (info.st_mode & 0777) == 0600, "the credential has no access for others");

    // wipe(): the credential and its temp file go, env.txt and the rest stay.
    storage.write("env.txt", "CONNECT_LOG=debug\n");
    storage.write("log.txt", "a line\n");
    std::string credentialPath = root + "/" + kCredentialFile;
    {
        std::ofstream tmp(credentialPath + ".tmp");
        tmp << "half-written";
    }
    {
        std::ofstream pending(credentialPath + ".new");
        pending << "pending";
    }
    // Keep a second name for the file to see its bytes were zeroed: hard link, so the zeros show
    // after the first name goes.
    std::string link = std::string(pattern) + "/credential-link";
    check(::link(credentialPath.c_str(), link.c_str()) == 0, "a second name for the credential");
    check(storage.wipe(), "wipe says it worked");
    check(!storage.exists(kCredentialFile) && !has(listing(root), std::string(kCredentialFile) + ".tmp") && !has(listing(root), std::string(kCredentialFile) + ".new"), "the credential and its temp files are gone");
    check(storage.exists("env.txt") && storage.exists("log.txt") && storage.exists("keep.bin"), "env.txt, the log and the rest stay");
    {
        std::ifstream in(link, std::ios::binary);
        std::string bytes((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        bool zeros = bytes.size() == std::string("secret-credential").size();
        for (char c : bytes)
            zeros = zeros && c == 0;
        check(zeros, "the bytes were zeroed before the name went");
    }
    check(storage.wipe(), "wipe with nothing to wipe is fine");

    // A temp file wipe can't remove, a folder here, makes forget() say the login wasn't removed.
    check(storage.write(kCredentialFile, "secret-credential") && mkdir((credentialPath + ".tmp").c_str(), 0700) == 0, "a credential and a temp name that won't go");
    CredentialStore store(storage, true);
    check(!store.forget() && !storage.exists(kCredentialFile), "forget says so when a temp file stays");
    rmdir((credentialPath + ".tmp").c_str());
    check(store.forget(), "and forget works once it can");

    // FakeStorage's wipe is the same promise.
    fake.write(kCredentialFile, "x");
    fake.write("env.txt", "y");
    fake.wipe();
    check(!fake.exists(kCredentialFile) && fake.exists("env.txt") && fake.wiped(), "the fake wipes the credential only");

    // The temp folder goes.
    std::string command = std::string("rm -rf ") + pattern;
    if (system(command.c_str()))
        printf("note: couldn't remove %s\n", pattern);

    printf(failures ? "%d failed\n" : "all passed\n", failures);
    return failures ? 1 : 0;
}
