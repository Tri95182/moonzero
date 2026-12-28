#!/bin/sh
# Builds and runs tests/zoom_test.cpp: the zoom's steps and the part in
# view, with Moonlight's send calls replaced by a recorder. Needs
# ./build.sh run first (for third_party/), a C++ compiler and OpenSSL's
# headers.
set -eu
cd "$(dirname "$0")/.."
out=${OUT:-${TMPDIR:-/tmp}/moonzero-test}
mkdir -p "$out"
${CXX:-c++} -std=c++17 -Wall -Wextra -O1 -fsanitize=address,undefined -Ithird_party/moonlight-common-c/src \
    tests/zoom_test.cpp src/gs/zoom.cpp src/gs/screens.cpp src/gs/util.cpp -lcrypto -lpthread -o "$out/zoom_test"
"$out/zoom_test"
