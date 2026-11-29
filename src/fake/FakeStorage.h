// Storage in memory, with the same path rule as the real one.

#pragma once

#include "Storage.h"

#include <map>
#include <string>

namespace App {

class FakeStorage : public Storage {
public:
    bool read(const std::string& path, std::string& out) override
    {
        auto found = validPath(path) ? m_files.find(path) : m_files.end();
        if (found == m_files.end())
            return false;
        out = found->second;
        return true;
    }
    bool write(const std::string& path, const std::string& data) override
    {
        if (!validPath(path) || m_failWrites)
            return false;
        m_files[path] = data;
        return true;
    }
    bool remove(const std::string& path) override { return validPath(path) && m_files.erase(path); }
    bool exists(const std::string& path) override { return validPath(path) && m_files.count(path); }
    bool wipe() override
    {
        if (m_failWipe)
            return false;
        m_files.erase(kCredentialFile);
        m_wiped = true;
        return true;
    }

    // For the test.
    void setFailWrites(bool fail) { m_failWrites = fail; }
    void setFailWipe(bool fail) { m_failWipe = fail; }
    bool wiped() const { return m_wiped; }
    size_t fileCount() const { return m_files.size(); }

private:
    std::map<std::string, std::string> m_files;
    bool m_failWrites { false };
    bool m_failWipe { false };
    bool m_wiped { false };
};

} // namespace App
