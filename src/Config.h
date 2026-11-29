// The app's switches, from sd:/wiiu/<app>/env.txt. The same file feeds the engine's own switches,
// which main.cpp puts in the environment, so a line here that this doesn't know is left alone.

#pragma once

#include "Storage.h"

#include <cstdint>
#include <string>
#include <utility>
#include <vector>

namespace App {

enum class LogLevel { Off = 0, Error = 1, Info = 2, Debug = 3 };

struct Config {
    // Whether the reusable credential is kept on the SD card, so the next start signs in without a
    // phone. CONNECT_PERSISTENT_LOGIN=0 turns it off.
    bool persist { true };
    // The platform the access point is told, from the enum ClientId.h has.
    uint32_t apPlatform { 8 };
    // The Ogg Vorbis stream asked for, in kbit/s: 96, 160 or 320.
    int bitrate { 160 };
    // How much audio is held in memory ahead of the speakers, in seconds. Never goes to storage.
    int memoryBufferSeconds { 30 };
    // Whether tracks play through the real player. CONNECT_PLAYER=0 counts the clock instead, with no
    // audio.
    bool realPlayer { true };
    // Whether each track plays at the gain its file asks for. CONNECT_NORMALIZE=0 plays it as is.
    bool normalize { true };
    // Compressed audio fetched ahead of the decoder before a track starts, in ms.
    int startLeadMs { 1000 };
    // Milliseconds the page runs its lyric clock ahead of the track position. LYRIC_LEAD_MS sets it.
    int lyricLeadMs { 500 };
    LogLevel logLevel { LogLevel::Info };
    // Whether a signed-in session goes on to the dealer and the device list. CONNECT_DEALER=0 stops
    // at the access point.
    bool dealer { true };
    // Whether the dealer is told it may gzip what it pushes. CONNECT_GZIP_PUSHES=0 asks for plain.
    bool gzipPushes { true };
    // Whether the phone's update_context is merged into the running context. CONNECT_UPDATE_CONTEXT=0 answers it and changes nothing.
    bool updateContext { true };
    // Whether the playing track's lyrics are asked for. CONNECT_LYRICS=0 asks for none, and the page
    // says there are none.
    bool lyrics { true };
    // Whether the app looks for a music video on the playing track and lets the page offer it.
    // CONNECT_VIDEO=1 turns it on; it is off until a console run shows which videos play.
    bool video { false };
    // Whether the video view opens full screen. CONNECT_VIDEO_FULLSCREEN=0 opens it windowed.
    bool videoFullscreen { true };
    // Whether the app logs the structure of a track's video marker and the key names of the string
    // maps on the tracks it receives, never a value. CONNECT_VIDEO_SHAPE=1 turns it on; the marker
    // half also needs CONNECT_VIDEO=1.
    bool videoShape { false };
    // CONNECT_AUDIO_TRACE=1 logs the levels going to the sink once a second.
    bool audioTrace { false };
    // Whether the app announces video/episode and video/track as playable types, which it can't
    // play, to see what the phone then sends. CONNECT_VIDEO_TYPES=1 turns it on.
    bool videoTypes { false };
    // Whether the parts of the library that need Spotify's public Web API are on. CONNECT_WEBAPI=1
    // turns them on for development; the app has no registration for it, so they stay off.
    bool webApi { false };
    // Whether the page can offer a code to type at spotify.com/pair. CONNECT_PAIR_CODE=0 turns it
    // off, and the phone's Connect list is the only way in.
    bool pairCode { true };
    // Whether the time the app reports to Spotify follows the Date of its answers instead of the
    // console's clock. CONNECT_SERVER_TIME=0 reports the console's clock as it is.
    bool serverTime { true };
    // Whether the page's catalog calls run on a thread of their own, with their own HTTP client.
    // CONNECT_CATALOG_THREAD=0 runs them on the network thread, so a slow search holds up pause and next.
    bool catalogThread { true };
    // Whether mDNS joins its multicast group on the console's own address. CONNECT_MDNS_JOIN_OWN=0
    // joins on INADDR_ANY and leaves the interface to the system.
    bool mdnsJoinOwn { true };
    // Whether the app keeps the settings view's choices in settings.txt. CONNECT_KEEP_SETTINGS=0
    // leaves the file alone and the page's own saved values apply as before.
    bool keepSettings { true };
    // Whether the GamePad runs its own page at its own size (Display Mode "GamePad Optimized")
    // instead of showing the TV page fitted. CONNECT_GAMEPAD_PAGE=1 sets it from env.txt, which
    // the settings view then leaves alone. The page is made at start, so a change is the next start's.
    bool gamePadPage { false };

    // Which of quality, normalize, lyrics and gamepad env.txt set, which the settings view then leaves alone.
    std::vector<std::string> locked;
    // Whether settings.txt held the values above, which the page's own saved ones then don't replace.
    bool settingsKept { false };

    // Takes one env.txt line's name and value, which is left alone when the name isn't one of
    // ours. A value that isn't allowed leaves the setting as it was and says why in problems.
    void set(const std::string& key, const std::string& value, std::vector<std::string>* problems);
};

constexpr int kMinBufferSeconds = 5;
// 60 s of 320 kbit/s is 2.4 MB of the app's heap, which has about 4 MiB to give.
constexpr int kMaxBufferSeconds = 60;
constexpr int kMinStartLeadMs = 200;
constexpr int kMaxStartLeadMs = 10000;
constexpr int kMaxLyricLeadMs = 5000;

// The name and value of each line of an env.txt's text: name=value, a # starts a comment line, and a
// " #" after a value starts one that ends the line. The line ends are \n or \r\n. main.cpp puts
// all of them in the environment, for the engine's switches.
std::vector<std::pair<std::string, std::string>> envLines(const std::string& text);

// The app's own switches from those lines.
Config parseConfig(const std::string& text, std::vector<std::string>* problems = nullptr);

// The unlocked quality, loudness, lyrics and display mode from settings.txt's text (name=value lines), over the
// config's. A value that isn't allowed is skipped. Sets settingsKept when the text had a good line.
void applySavedSettings(Config&, const std::string& text);

// The text settings.txt holds for these values.
std::string savedSettingsText(int quality, bool normalize, bool lyrics, bool gamePad);

// env.txt from the folder, or the defaults when it isn't there.
Config loadConfig(Storage&, std::vector<std::string>* problems = nullptr);

const char* logLevelName(LogLevel);

} // namespace App
