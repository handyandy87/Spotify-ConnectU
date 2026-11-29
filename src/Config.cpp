#include "Config.h"

#include "AppName.h"
#include "ClientId.h"

#include <algorithm>
#include <cstdlib>
#include <iterator>
#include <string>
#include <vector>

namespace App {

namespace {

std::string trimmed(const std::string& text)
{
    size_t start = text.find_first_not_of(" \t");
    if (start == std::string::npos)
        return { };
    size_t end = text.find_last_not_of(" \t\r");
    return text.substr(start, end - start + 1);
}

// The whole of a decimal number, or false.
bool wholeNumber(const std::string& text, int& out)
{
    if (text.empty() || text.size() > 6)
        return false;
    for (char c : text) {
        if (c < '0' || c > '9')
            return false;
    }
    out = atoi(text.c_str());
    return true;
}

// Names other code reads straight from the environment, so they aren't unknown here.
bool readElsewhere(const std::string& key)
{
    static const char* const names[] = { "CONNECT_AP", "CONNECT_FAKE_PHONE", "CONNECT_LAYOUT", "CONNECT_ONLY", "CONNECT_UI_SCALE" };
    return std::any_of(std::begin(names), std::end(names), [&](const char* name) { return key == name; });
}

void problem(std::vector<std::string>* problems, const std::string& text)
{
    if (problems)
        problems->push_back(text);
}

} // namespace

const char* logLevelName(LogLevel level)
{
    switch (level) {
    case LogLevel::Off: return "off";
    case LogLevel::Error: return "error";
    case LogLevel::Info: return "info";
    case LogLevel::Debug: return "debug";
    }
    return "info";
}

void Config::set(const std::string& key, const std::string& value, std::vector<std::string>* problems)
{
    int number = 0;
    const char* setting = key == "CONNECT_BITRATE" ? "quality" : key == "CONNECT_NORMALIZE" ? "normalize" : key == "CONNECT_LYRICS" ? "lyrics" : key == "CONNECT_GAMEPAD_PAGE" ? "gamepad" : nullptr;
    if (setting && std::find(locked.begin(), locked.end(), setting) == locked.end()) {
        bool good = setting[0] == 'q' ? (wholeNumber(value, number) && (number == 96 || number == 160 || number == 320)) : (value == "0" || value == "1");
        if (good)
            locked.push_back(setting);
    }
    if (key == "CONNECT_PERSISTENT_LOGIN") {
        if (value == "0" || value == "1")
            persist = value == "1";
        else
            problem(problems, key + " takes 0 or 1, so it stays " + (persist ? "1" : "0"));
    } else if (key == "CONNECT_DEALER" || key == "CONNECT_GZIP_PUSHES" || key == "CONNECT_UPDATE_CONTEXT" || key == "CONNECT_PLAYER" || key == "CONNECT_NORMALIZE"
        || key == "CONNECT_LYRICS" || key == "CONNECT_PAIR_CODE" || key == "CONNECT_MDNS_JOIN_OWN" || key == "CONNECT_WEBAPI" || key == "CONNECT_KEEP_SETTINGS"
        || key == "CONNECT_CATALOG_THREAD" || key == "CONNECT_VIDEO" || key == "CONNECT_VIDEO_FULLSCREEN" || key == "CONNECT_VIDEO_SHAPE" || key == "CONNECT_VIDEO_TYPES"
        || key == "CONNECT_SERVER_TIME" || key == "CONNECT_AUDIO_TRACE" || key == "CONNECT_GAMEPAD_PAGE") {
        bool& flag = key == "CONNECT_DEALER" ? dealer : key == "CONNECT_GZIP_PUSHES" ? gzipPushes : key == "CONNECT_UPDATE_CONTEXT" ? updateContext : key == "CONNECT_PLAYER" ? realPlayer
            : key == "CONNECT_LYRICS" ? lyrics : key == "CONNECT_PAIR_CODE" ? pairCode : key == "CONNECT_MDNS_JOIN_OWN" ? mdnsJoinOwn : key == "CONNECT_WEBAPI" ? webApi
            : key == "CONNECT_KEEP_SETTINGS" ? keepSettings : key == "CONNECT_CATALOG_THREAD" ? catalogThread : key == "CONNECT_VIDEO" ? video : key == "CONNECT_VIDEO_FULLSCREEN" ? videoFullscreen
            : key == "CONNECT_VIDEO_SHAPE" ? videoShape : key == "CONNECT_VIDEO_TYPES" ? videoTypes : key == "CONNECT_SERVER_TIME" ? serverTime : key == "CONNECT_AUDIO_TRACE" ? audioTrace
            : key == "CONNECT_GAMEPAD_PAGE" ? gamePadPage : normalize;
        if (value == "0" || value == "1")
            flag = value == "1";
        else
            problem(problems, key + " takes 0 or 1, so it stays " + (flag ? "1" : "0"));
    } else if (key == "CONNECT_AP_PLATFORM") {
        if (wholeNumber(value, number) && number >= 0 && number <= static_cast<int>(kPlatformMax))
            apPlatform = static_cast<uint32_t>(number);
        else
            problem(problems, key + " takes 0 to " + std::to_string(kPlatformMax) + ", so it stays " + std::to_string(apPlatform));
    } else if (key == "CONNECT_BITRATE") {
        if (wholeNumber(value, number) && (number == 96 || number == 160 || number == 320))
            bitrate = number;
        else
            problem(problems, key + " takes 96, 160 or 320, so it stays " + std::to_string(bitrate));
    } else if (key == "CONNECT_MEMORY_BUFFER_SECONDS") {
        if (wholeNumber(value, number) && number >= kMinBufferSeconds && number <= kMaxBufferSeconds)
            memoryBufferSeconds = number;
        else
            problem(problems, key + " takes " + std::to_string(kMinBufferSeconds) + " to " + std::to_string(kMaxBufferSeconds) + ", so it stays " + std::to_string(memoryBufferSeconds));
    } else if (key == "CONNECT_START_LEAD_MS") {
        if (wholeNumber(value, number) && number >= kMinStartLeadMs && number <= kMaxStartLeadMs)
            startLeadMs = number;
        else
            problem(problems, key + " takes " + std::to_string(kMinStartLeadMs) + " to " + std::to_string(kMaxStartLeadMs) + ", so it stays " + std::to_string(startLeadMs));
    } else if (key == "LYRIC_LEAD_MS") {
        if (wholeNumber(value, number) && number >= 0 && number <= kMaxLyricLeadMs)
            lyricLeadMs = number;
        else
            problem(problems, key + " takes 0 to " + std::to_string(kMaxLyricLeadMs) + ", not \"" + value + "\", so it stays " + std::to_string(lyricLeadMs));
    } else if (key == "CONNECT_LOG") {
        if (value == "off" || value == "0")
            logLevel = LogLevel::Off;
        else if (value == "error" || value == "1")
            logLevel = LogLevel::Error;
        else if (value == "info" || value == "2")
            logLevel = LogLevel::Info;
        else if (value == "debug" || value == "3")
            logLevel = LogLevel::Debug;
        else
            problem(problems, key + " takes off, error, info or debug, so it stays " + logLevelName(logLevel));
    } else if (key.compare(0, 8, "CONNECT_") == 0 && !readElsewhere(key))
        problem(problems, key + " isn't a setting, so it does nothing");
}

std::vector<std::pair<std::string, std::string>> envLines(const std::string& text)
{
    std::vector<std::pair<std::string, std::string>> lines;
    size_t start = text.compare(0, 3, "\xEF\xBB\xBF") == 0 ? 3 : 0;
    while (start < text.size()) {
        size_t end = text.find('\n', start);
        if (end == std::string::npos)
            end = text.size();
        auto line = trimmed(text.substr(start, end - start));
        start = end + 1;
        auto equals = line.find('=');
        if (line.empty() || line[0] == '#' || equals == std::string::npos)
            continue;
        auto value = line.substr(equals + 1);
        // A comment after the value, as the engine's reader takes it.
        auto comment = value.find(" #");
        if (comment != std::string::npos)
            value.resize(comment);
        lines.emplace_back(trimmed(line.substr(0, equals)), trimmed(value));
    }
    return lines;
}

void applySavedSettings(Config& config, const std::string& text)
{
    auto isLocked = [&](const char* name) { return std::find(config.locked.begin(), config.locked.end(), name) != config.locked.end(); };
    for (auto& line : envLines(text)) {
        int number = 0;
        if (!wholeNumber(line.second, number))
            continue;
        if (line.first == "quality" && (number == 96 || number == 160 || number == 320)) {
            if (!isLocked("quality"))
                config.bitrate = number;
            config.settingsKept = true;
        } else if ((line.first == "normalize" || line.first == "lyrics" || line.first == "gamepad") && (number == 0 || number == 1)) {
            if (!isLocked(line.first.c_str()))
                (line.first == "normalize" ? config.normalize : line.first == "lyrics" ? config.lyrics : config.gamePadPage) = number == 1;
            config.settingsKept = true;
        }
    }
}

std::string savedSettingsText(int quality, bool normalize, bool lyrics, bool gamePad)
{
    return "quality=" + std::to_string(quality) + "\nnormalize=" + (normalize ? "1" : "0") + "\nlyrics=" + (lyrics ? "1" : "0") + "\ngamepad=" + (gamePad ? "1" : "0") + "\n";
}

Config parseConfig(const std::string& text, std::vector<std::string>* problems)
{
    Config config;
    for (auto& line : envLines(text))
        config.set(line.first, line.second, problems);
    return config;
}

Config loadConfig(Storage& storage, std::vector<std::string>* problems)
{
    std::string text;
    if (!storage.read("env.txt", text))
        return Config();
    return parseConfig(text, problems);
}

} // namespace App
