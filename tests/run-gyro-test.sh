#!/bin/sh
# Builds and runs tests/gyro_test.cpp: the air mouse, against a pretend
# BMI270 in a temporary folder.
set -eu
cd "$(dirname "$0")/.."
out=${OUT:-${TMPDIR:-/tmp}/moonzero-test}
mkdir -p "$out"
${CXX:-c++} -std=c++17 -Wall -Wextra -O1 -fsanitize=address,undefined tests/gyro_test.cpp \
    src/gs/gyro.cpp src/gs/util.cpp -lcrypto -lpthread -o "$out/gyro_test"
"$out/gyro_test"
