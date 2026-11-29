#include "Log.h"

#include "AppName.h"

#include <atomic>
#include <cstdarg>
#include <string>
#include <wiiucompat.h>

namespace App {

// No fs: in front: wut makes fs: the default device, and WebKit's path handling only takes a path
// as absolute when it starts with a slash.
const std::string& dataDir()
{
    static const std::string dir = std::string("/vol/external01/wiiu/") + kAppFolder;
    return dir;
}

namespace {

std::atomic<int> logLevel { static_cast<int>(LogLevel::Info) };

int letterFor(LogLevel level)
{
    switch (level) {
    case LogLevel::Error:
        return WIIU_LOG_ERROR;
    case LogLevel::Debug:
        return WIIU_LOG_DEBUG;
    default:
        return WIIU_LOG_INFO;
    }
}

} // namespace

void openLog()
{
    wiiu_diag_start(kAppFolder, dataDir().c_str());
}

void closeLog()
{
    wiiu_diag_stop();
}

void setLogLevel(LogLevel level)
{
    logLevel = static_cast<int>(level);
}

void logLine(LogLevel level, const char* fmt, ...)
{
    if (static_cast<int>(level) > logLevel.load())
        return;
    va_list args;
    va_start(args, fmt);
    wiiu_diag_vline(letterFor(level), fmt, args);
    va_end(args);
}

void logLine(const char* fmt, ...)
{
    if (static_cast<int>(LogLevel::Info) > logLevel.load())
        return;
    va_list args;
    va_start(args, fmt);
    wiiu_diag_vline(WIIU_LOG_INFO, fmt, args);
    va_end(args);
}

} // namespace App
