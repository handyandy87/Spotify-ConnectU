// The app's version and its one-line description. The version is what a release is tagged with, and
// the release workflow stops when the two differ. Each macro appears once in src.

#pragma once

#define WEBAPP_VERSION(text) inline constexpr const char* kAppVersion = text
#define WEBAPP_DESCRIPTION(text) inline constexpr const char* kAppDescription = text

namespace App {

WEBAPP_VERSION("v0.1.0");
WEBAPP_DESCRIPTION("Spotify Connect for the Wii U");

} // namespace App
