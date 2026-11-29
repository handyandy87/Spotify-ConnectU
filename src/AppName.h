// The app's names and the name other devices list it under, in one place. kAppName is the build's
// identifier, the Makefile's TARGET, so it stays letters and digits. kAppTitle is what the page and
// the menu show.

#pragma once

namespace App {

inline constexpr const char* kAppName = "SpotifyConnectU";
// The app's title, the Makefile's TITLE. page.js carries the same string, as the logo's alt text,
// and the page test compares them.
inline constexpr const char* kAppTitle = "Spotify ConnectU";
// Lowercase kAppName: the folder on the SD card, sd:/wiiu/<this>, and the log's prefix.
inline constexpr const char* kAppFolder = "spotifyconnectu";
// What Spotify's services see the client called, in its version string and user agents. It
// doesn't follow kAppName.
inline constexpr const char* kServiceName = "ConnectU";
// What a phone's device list shows. Nominative use of the console's name only.
inline constexpr const char* kDeviceName = "Nintendo Wii U";

} // namespace App
