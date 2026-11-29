// env.txt parsing: defaults, each switch, the values that are refused, and the comment rules.

#include "AppName.h"
#include "ClientId.h"
#include "Config.h"
#include "check.h"
#include "fake/FakeStorage.h"

#include <cctype>
#include <string>
#include <vector>

using namespace App;

int main()
{
    std::string folder = kAppName;
    for (auto& c : folder)
        c = static_cast<char>(tolower(static_cast<unsigned char>(c)));
    check(folder == kAppFolder, "the folder is the app's name in lowercase", folder);
    check(clientVersionString().rfind("ConnectU ", 0) == 0, "Spotify sees the client as ConnectU, whatever the app's name", clientVersionString());

    Config defaults;
    check(defaults.persist, "persistent login is on by default");
    check(defaults.bitrate == 160, "the bitrate defaults to 160");
    check(defaults.locked.empty(), "nothing is locked by default");
    {
        std::vector<std::string> unlocked;
        auto locked = parseConfig("CONNECT_BITRATE=96\nCONNECT_LYRICS=0\nCONNECT_NORMALIZE=maybe\n", &unlocked);
        check(locked.locked.size() == 2 && locked.locked[0] == "quality" && locked.locked[1] == "lyrics",
            "env.txt locks the settings it sets with a good value, and not one it refuses");
    }
    {
        auto config = parseConfig("CONNECT_LYRICS=0\n");
        applySavedSettings(config, "quality=320\nnormalize=0\nlyrics=1\n");
        check(config.bitrate == 320 && !config.normalize && !config.lyrics && config.settingsKept,
            "settings.txt sets what env.txt doesn't and leaves what it sets");
        Config bad;
        applySavedSettings(bad, "quality=100\nnormalize=maybe\n");
        check(bad.bitrate == 160 && bad.normalize && !bad.settingsKept, "a value settings.txt shouldn't hold is skipped");
        check(savedSettingsText(96, false, true, true) == "quality=96\nnormalize=0\nlyrics=1\ngamepad=1\n", "settings.txt's text");
        check(defaults.keepSettings && !parseConfig("CONNECT_KEEP_SETTINGS=0\n").keepSettings, "CONNECT_KEEP_SETTINGS is on unless set to 0");
    }
    {
        check(!defaults.gamePadPage, "Display Mode defaults to Mirrored");
        Config saved;
        applySavedSettings(saved, savedSettingsText(160, true, true, true));
        check(saved.gamePadPage && saved.settingsKept, "settings.txt's gamepad=1 is GamePad Optimized");
        applySavedSettings(saved, savedSettingsText(160, true, true, false));
        check(!saved.gamePadPage, "gamepad=0 is Mirrored again");
        auto locked = parseConfig("CONNECT_GAMEPAD_PAGE=0\n");
        applySavedSettings(locked, "gamepad=1\n");
        check(!locked.gamePadPage && locked.locked.size() == 1 && locked.locked[0] == "gamepad", "CONNECT_GAMEPAD_PAGE locks the display mode over settings.txt");
        auto on = parseConfig("CONNECT_GAMEPAD_PAGE=1\n");
        check(on.gamePadPage && on.locked.size() == 1, "CONNECT_GAMEPAD_PAGE=1 is GamePad Optimized and locked");
        std::vector<std::string> bad;
        auto refused = parseConfig("CONNECT_GAMEPAD_PAGE=yes\n", &bad);
        check(!refused.gamePadPage && refused.locked.empty() && bad.size() == 1, "a bad CONNECT_GAMEPAD_PAGE stays Mirrored and unlocked");
    }
    check(defaults.memoryBufferSeconds == 30, "the buffer defaults to 30 s");
    check(defaults.logLevel == LogLevel::Info, "the log defaults to info");

    std::vector<std::string> problems;
    auto config = parseConfig("", &problems);
    check(problems.empty() && config.bitrate == 160, "an empty file is the defaults");

    config = parseConfig("LOG_LEVEL=debug\nLOG_MAX_KB=0\n", &problems);
    check(problems.empty() && config.logLevel == LogLevel::Info,
        "shared log switches pass through without changing CONNECT_LOG");

    config = parseConfig("CONNECT_PERSISTENT_LOGIN=0\nCONNECT_BITRATE=320\nCONNECT_MEMORY_BUFFER_SECONDS=45\nCONNECT_LOG=debug\n", &problems);
    check(problems.empty(), "good values give no problems");
    check(!config.persist && config.bitrate == 320 && config.memoryBufferSeconds == 45 && config.logLevel == LogLevel::Debug,
        "every switch is read");

    for (auto bitrate : { "96", "160", "320" }) {
        problems.clear();
        config = parseConfig(std::string("CONNECT_BITRATE=") + bitrate + "\n", &problems);
        check(problems.empty() && std::to_string(config.bitrate) == bitrate, "an allowed bitrate", bitrate);
    }
    for (auto bad : { "128", "0", "abc", "", "-160", "160x" }) {
        problems.clear();
        config = parseConfig(std::string("CONNECT_BITRATE=") + bad + "\n", &problems);
        check(problems.size() == 1 && config.bitrate == 160, "a bitrate that isn't allowed stays 160", bad);
    }
    for (auto bad : { "4", "61", "0", "x", "999999999" }) {
        problems.clear();
        config = parseConfig(std::string("CONNECT_MEMORY_BUFFER_SECONDS=") + bad + "\n", &problems);
        check(problems.size() == 1 && config.memoryBufferSeconds == 30, "a buffer length out of range stays 30", bad);
    }
    for (auto good : { "5", "60" }) {
        problems.clear();
        config = parseConfig(std::string("CONNECT_MEMORY_BUFFER_SECONDS=") + good + "\n", &problems);
        check(problems.empty() && std::to_string(config.memoryBufferSeconds) == good, "the ends of the buffer range", good);
    }
    problems.clear();
    config = parseConfig("CONNECT_DEALER=0\nCONNECT_GZIP_PUSHES=0\n", &problems);
    check(problems.empty() && !config.dealer && !config.gzipPushes, "CONNECT_DEALER and CONNECT_GZIP_PUSHES turn off");
    check(!parseConfig("").webApi && parseConfig("CONNECT_WEBAPI=1\n").webApi, "CONNECT_WEBAPI is off unless it is 1");
    check(parseConfig("").lyrics && !parseConfig("CONNECT_LYRICS=0\n").lyrics, "CONNECT_LYRICS is on unless it is 0");
    problems.clear();
    check(parseConfig("CONNECT_LYRICS=maybe\n", &problems).lyrics && problems.size() == 1, "CONNECT_LYRICS takes 0 or 1");
    problems.clear();
    check(parseConfig("").pairCode && !parseConfig("CONNECT_PAIR_CODE=0\n").pairCode, "CONNECT_PAIR_CODE is on unless it is 0");
    check(parseConfig("CONNECT_PAIR_CODE=2\n", &problems).pairCode && problems.size() == 1, "CONNECT_PAIR_CODE takes 0 or 1");
    check(parseConfig("").serverTime && !parseConfig("CONNECT_SERVER_TIME=0\n").serverTime, "CONNECT_SERVER_TIME is on unless it is 0");
    check(parseConfig("").catalogThread && !parseConfig("CONNECT_CATALOG_THREAD=0\n").catalogThread, "CONNECT_CATALOG_THREAD is on unless it is 0");
    check(parseConfig("").lyricLeadMs == 500 && parseConfig("LYRIC_LEAD_MS=600\n").lyricLeadMs == 600, "LYRIC_LEAD_MS is 500 unless set");
    problems.clear();
    check(parseConfig("LYRIC_LEAD_MS=0\n").lyricLeadMs == 0 && parseConfig("LYRIC_LEAD_MS=5000\n", &problems).lyricLeadMs == 5000 && problems.empty(), "LYRIC_LEAD_MS takes 0 and 5000");
    for (const char* bad : { "5001", "-1", "abc", "" }) {
        problems.clear();
        auto lead = parseConfig(std::string("LYRIC_LEAD_MS=") + bad + "\nLYRIC_LEAD_MS=300\nLYRIC_LEAD_MS=" + bad + "\n", &problems).lyricLeadMs;
        check(lead == 300 && problems.size() == 2 && problems[0].find(std::string("\"") + bad + "\"") != std::string::npos, "a bad LYRIC_LEAD_MS is ignored with a line naming it", bad);
    }
    problems.clear();
    check(!parseConfig("").video && parseConfig("CONNECT_VIDEO=1\n").video, "CONNECT_VIDEO is off unless it is 1");
    problems.clear();
    check(!parseConfig("CONNECT_VIDEO=yes\n", &problems).video && problems.size() == 1, "CONNECT_VIDEO takes 0 or 1");
    problems.clear();
    check(parseConfig("").videoFullscreen && !parseConfig("CONNECT_VIDEO_FULLSCREEN=0\n").videoFullscreen, "CONNECT_VIDEO_FULLSCREEN is on unless it is 0");
    check(parseConfig("CONNECT_VIDEO_FULLSCREEN=no\n", &problems).videoFullscreen && problems.size() == 1, "CONNECT_VIDEO_FULLSCREEN takes 0 or 1");
    problems.clear();
    check(!parseConfig("").audioTrace && parseConfig("CONNECT_AUDIO_TRACE=1\n").audioTrace, "CONNECT_AUDIO_TRACE is off unless it is 1");
    check(!parseConfig("").videoShape && parseConfig("CONNECT_VIDEO_SHAPE=1\n").videoShape, "CONNECT_VIDEO_SHAPE is off unless it is 1");
    check(!parseConfig("").videoTypes && parseConfig("CONNECT_VIDEO_TYPES=1\n").videoTypes, "CONNECT_VIDEO_TYPES is off unless it is 1");
    check(!parseConfig("CONNECT_VIDEO_SHAPE=on\n", &problems).videoShape && !parseConfig("CONNECT_VIDEO_TYPES=yes\n", &problems).videoTypes && problems.size() == 2,
        "both take 0 or 1");
    problems.clear();
    check(parseConfig("").mdnsJoinOwn && !parseConfig("CONNECT_MDNS_JOIN_OWN=0\n").mdnsJoinOwn, "CONNECT_MDNS_JOIN_OWN is on unless it is 0");
    problems.clear();
    config = parseConfig("CONNECT_DEALER=on\n", &problems);
    check(problems.size() == 1 && config.dealer, "CONNECT_DEALER takes 0 or 1 only");
    problems.clear();
    config = parseConfig("CONNECT_PERSISTENT_LOGIN=yes\n", &problems);
    check(problems.size() == 1 && config.persist, "CONNECT_PERSISTENT_LOGIN takes 0 or 1 only");

    check(defaults.apPlatform == 8, "the access point is told Linux x86-64 by default");
    problems.clear();
    config = parseConfig("CONNECT_AP_PLATFORM=17\n", &problems);
    check(problems.empty() && config.apPlatform == 17, "CONNECT_AP_PLATFORM takes a platform number");
    problems.clear();
    config = parseConfig("CONNECT_AP_PLATFORM=41\nCONNECT_AP_PLATFORM=linux\n", &problems);
    check(problems.size() == 2 && config.apPlatform == 8, "CONNECT_AP_PLATFORM refuses a number past the enum and a word");
    problems.clear();
    config = parseConfig("CONNECT_LOG=loud\n", &problems);
    check(problems.size() == 1 && config.logLevel == LogLevel::Info, "an unknown log level stays info");
    for (auto name : { "off", "error", "info", "debug" }) {
        config = parseConfig(std::string("CONNECT_LOG=") + name + "\n");
        check(std::string(logLevelName(config.logLevel)) == name, "a log level by name", name);
    }
    config = parseConfig("CONNECT_LOG=0\n");
    check(config.logLevel == LogLevel::Off, "a log level by number");

    // Comments, blanks, CRLF, spaces and names that aren't ours.
    problems.clear();
    config = parseConfig("# CONNECT_BITRATE=96\r\n\r\n  CONNECT_BITRATE = 320 # loud\r\nWEBKIT_HTTP2=0\nnot a setting\nCONNECT_PERSISTENT_LOGIN=0", &problems);
    check(problems.empty() && config.bitrate == 320 && !config.persist, "comments, CRLF, spaces and a last line with no newline");
    config = parseConfig("CONNECT_BITRATE=96\nCONNECT_BITRATE=320\n");
    check(config.bitrate == 320, "the last line for a name wins");

    auto lines = envLines("# c\nA=1\r\nB = two words # note\nWEBKIT_HTTP2=0\nbad\n");
    check(lines.size() == 3 && lines[0] == std::make_pair(std::string("A"), std::string("1")) && lines[1].second == "two words" && lines[2].first == "WEBKIT_HTTP2",
        "envLines gives every name and value, ours or not");

    problems.clear();
    config = parseConfig("CONNECT_BITRAT=96\nCONNECT_ONLY=1\nOTHER_THING=1\n", &problems);
    check(problems.size() == 1 && problems[0].find("CONNECT_BITRAT") == 0, "a CONNECT_ name that isn't a setting is reported, one read elsewhere and a foreign name aren't");
    problems.clear();
    config = parseConfig("\xEF\xBB\xBF" "CONNECT_BITRATE=320\n", &problems);
    check(problems.empty() && config.bitrate == 320, "a byte order mark doesn't hide the first key");

    // From the folder.
    FakeStorage storage;
    config = loadConfig(storage);
    check(config.bitrate == 160, "no env.txt is the defaults");
    storage.write("env.txt", "CONNECT_BITRATE=96\n");
    config = loadConfig(storage);
    check(config.bitrate == 96, "env.txt is read from the folder");

    printf(failures ? "%d failed\n" : "all passed\n", failures);
    return failures ? 1 : 0;
}
