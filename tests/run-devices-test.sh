#!/bin/sh
# Builds and runs tests/devices_test.cpp: USB keyboards, mice and gamepads
# described by hand and fed Linux input events, and where the picture goes
# on a TV. No devices or TV needed.
set -eu
cd "$(dirname "$0")/.."
out=${OUT:-${TMPDIR:-/tmp}/moonzero-test}
mkdir -p "$out"
PKG_CONFIG=${PKG_CONFIG:-pkg-config}
${CXX:-c++} -std=c++17 -Wall -Wextra -Wno-missing-field-initializers -O1 -fsanitize=address,undefined \
    -Ithird_party/moonlight-common-c/src $($PKG_CONFIG --cflags libdrm) tests/devices_test.cpp \
    src/gs/devices.cpp src/gs/input.cpp src/gs/zoom.cpp src/gs/hdmi.cpp src/gs/hdminote.cpp src/gs/util.cpp \
    $($PKG_CONFIG --libs libdrm) -lcrypto -lpthread -o "$out/devices_test"
"$out/devices_test"
