#!/usr/bin/env bash
# Run on Linux with g++, Python 3, dosfstools and exfatprogs.
set -euo pipefail
cd "$(dirname "$0")/.."
src=${1:-"$HOME/Arduino/libraries/SdFat___Adafruit_Fork-2.3.103/src"}
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
# The host filesystem build does not use Arduino serial, time or SPI.
echo 'class __FlashStringHelper; inline unsigned long millis(){return 0;}' >"$work/shim.h"
g++ -include "$work/shim.h" -std=c++17 -O1 -DENABLE_ARDUINO_FEATURES=0 \
    -DENABLE_ARDUINO_SERIAL=0 -DENABLE_ARDUINO_STRING=0 -DUSE_FCNTL_H=1 \
    -DSPI_DRIVER_SELECT=3 -I"$src" -ffunction-sections -fdata-sections \
    -Wl,--gc-sections "$src"/{FatLib,ExFatLib,FsLib,common}/*.cpp \
    tests/usb_image.cpp -o "$work/check"
python3 tests/usb_gpt.py "$work/check"
