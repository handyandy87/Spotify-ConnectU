// test/vectors/zeroconf.txt, read into sections of name and value. A [name] line starts a section,
// a # line is a comment and every other line is a name, a space and the value.

#pragma once

#include <cstdint>
#include <cstdio>
#include <map>
#include <string>
#include <vector>

using VectorSection = std::map<std::string, std::string>;

inline std::map<std::string, VectorSection> loadVectors(const char* path = "test/vectors/zeroconf.txt")
{
    std::map<std::string, VectorSection> sections;
    FILE* file = fopen(path, "r");
    if (!file)
        return sections;
    std::string current;
    std::string line;
    int c;
    while ((c = fgetc(file)) != EOF || !line.empty()) {
        if (c != '\n' && c != EOF) {
            line += static_cast<char>(c);
            continue;
        }
        if (line.size() > 2 && line[0] == '[')
            current = line.substr(1, line.size() - 2);
        else if (!line.empty() && line[0] != '#') {
            auto space = line.find(' ');
            if (space != std::string::npos)
                sections[current][line.substr(0, space)] = line.substr(space + 1);
        }
        line.clear();
        if (c == EOF)
            break;
    }
    fclose(file);
    return sections;
}

inline std::vector<uint8_t> fromHex(const std::string& hex)
{
    std::vector<uint8_t> out;
    for (size_t i = 0; i + 1 < hex.size(); i += 2)
        out.push_back(static_cast<uint8_t>(std::stoul(hex.substr(i, 2), nullptr, 16)));
    return out;
}

inline std::string toHex(const uint8_t* data, size_t size)
{
    static const char digits[] = "0123456789abcdef";
    std::string out;
    for (size_t i = 0; i < size; ++i) {
        out += digits[data[i] >> 4];
        out += digits[data[i] & 15];
    }
    return out;
}

inline std::string toHex(const std::vector<uint8_t>& bytes)
{
    return toHex(bytes.data(), bytes.size());
}
