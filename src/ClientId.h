// What the app tells the access point it is, in one table. The service's enums have no Wii U and no
// PowerPC Linux, and the access point turns some platforms away with TryAnotherAP (Android on ARM
// and Windows CE on ARM are two it refuses), so each value is one a working client sends.
//
// | Field | Value | Why |
// |---|---|---|
// | BuildInfo.product | 0, PRODUCT_CLIENT | anything else and ProductInfo leaves out the account's settings |
// | BuildInfo.product_flags | 0, PRODUCT_FLAG_NONE | a release build; 1 marks a developer build |
// | BuildInfo.platform | 8, PLATFORM_LINUX_X86_64 | the value desktop Linux clients send and the access point takes; CONNECT_AP_PLATFORM=<number> changes it |
// | BuildInfo.version | 127700358 | the newest desktop build number a working client sends |
// | SystemInfo.cpu_family | 0, CPU_UNKNOWN | a client that sends unknown here signs in; PowerPC next to a Linux x86-64 platform would contradict it |
// | SystemInfo.os | 0, OS_UNKNOWN | the same |
// | SystemInfo.system_information_string | "Nintendo Wii U; <app> <version>" | free text |
// | SystemInfo.device_id | the pairing's device id | the login blob's key comes from it, so it has to match |
// | version_string | "<app> <version>" | free text |
// | login5 ClientInfo.client_id | 65b708073fc0480ea92a077233ca87bd | the desktop client's id; the stored credential from a desktop-style login only works with it |
// | DeviceInfo.client_id | the same | what every working Connect device sends |
// | DeviceInfo.device_type | 9, GAME_CONSOLE | the phone draws a console next to the name |
// | DeviceInfo.spirc_version | 3.2.6 | the value a working Connect device sends |
//
// No application key goes with the login, and none is needed.

#pragma once

#include "AppInfo.h"
#include "AppName.h"

#include <cstdint>
#include <string>

namespace App {

inline constexpr uint32_t kProductClient = 0;
inline constexpr uint32_t kProductFlagNone = 0;
inline constexpr uint32_t kPlatformLinuxX8664 = 8;
inline constexpr uint64_t kClientVersion = 127700358;
inline constexpr uint32_t kCpuUnknown = 0;
inline constexpr uint32_t kOsUnknown = 0;
// The version without its leading v, as Spotify's services and phones get it.
inline constexpr const char* kServiceVersion = kAppVersion + 1;
inline constexpr const char* kKeymasterClientId = "65b708073fc0480ea92a077233ca87bd";
inline constexpr uint32_t kDeviceTypeGameConsole = 9;
inline constexpr const char* kSpircVersion = "3.2.6";
// The platform enum's last value.
inline constexpr uint32_t kPlatformMax = 0x28;

inline std::string clientVersionString()
{
    return std::string(kServiceName) + " " + kServiceVersion;
}

inline std::string systemInformationString()
{
    return std::string(kDeviceName) + "; " + clientVersionString();
}

} // namespace App
