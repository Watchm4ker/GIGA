#pragma once

// Set true if the alternate byte order (Serial b) gives correct colours.
constexpr bool reverseCameraBytes = false;

#if __has_include("arduino_secrets.h")
#include "arduino_secrets.h"
constexpr bool secretsPresent = true;
#else
constexpr bool secretsPresent = false;
#define SECRET_SSID ""
#define SECRET_PASS ""
#endif

// Direct WPA2 join bypasses the core's preliminary scan. Set false for
// automatic security detection. An empty password always uses detection.
constexpr bool directWpa2 = true;
