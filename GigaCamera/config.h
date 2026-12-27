#pragma once

// Set to 1 for HM0360. Both modules can be marked UC-A67.
#ifndef USE_HM0360
#define USE_HM0360 0
#endif

#if __has_include("arduino_secrets.h")
#include "arduino_secrets.h"
#else
#define SECRET_SSID ""
#define SECRET_PASS ""
#endif
