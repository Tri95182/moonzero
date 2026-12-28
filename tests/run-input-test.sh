#!/bin/sh
# Builds and runs tests/input_test.cpp: the helper's key handling, with
# Moonlight's send calls replaced by a recorder. Needs ./build.sh run first
# (for third_party/), a C++ compiler and OpenSSL's headers.
set -eu
cd "$(dirname "$0")/.."
out=${OUT:-${TMPDIR:-/tmp}/moonzero-test}
mkdir -p "$out"
${CXX:-c++} -std=c++17 -Wall -Ithird_party/moonlight-common-c/src tests/input_test.cpp \
    src/gs/input.cpp src/gs/zoom.cpp src/gs/util.cpp -lcrypto -o "$out/input_test"
"$out/input_test"
