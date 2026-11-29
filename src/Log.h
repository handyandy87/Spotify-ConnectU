// The app's log, in the data folder and the system log, at the level CONNECT_LOG says.

#pragma once

#include "Config.h"

#include <string>

namespace App {

// The folder on the SD card with the log, env.txt, the credential and what the engine keeps between
// runs: /vol/external01/wiiu/ and kAppFolder.
const std::string& dataDir();

void openLog();
void closeLog();
void setLogLevel(LogLevel);
// A line to log.txt and the system log when level is at or under the one set. Callable from any
// thread.
void logLine(LogLevel level, const char* fmt, ...) __attribute__((format(printf, 2, 3)));
// An Info line.
void logLine(const char* fmt, ...) __attribute__((format(printf, 1, 2)));

} // namespace App
