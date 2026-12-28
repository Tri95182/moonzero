#!/bin/sh
# Builds moonzero's .deb inside a Debian trixie arm64 container, as the
# device runs. scripts/build-in-docker.sh starts it; on Windows, run in
# PowerShell, in this folder:
#
#   docker run --rm --platform linux/arm64 -v "${PWD}:/app" -w /app debian:trixie sh scripts/build-in-container.sh
#
# It installs the build tools and Rust, builds the C++ helper against
# trixie's libraries and the Rust app as a static binary, packs the .deb
# and checks it. What it downloads stays in .build-cache/, which never
# ships.
#
# GitHub sets RUN_TESTS=1 (run the tests too, and fail on any checker
# error) and DEB_VERSION_SUFFIX (a newer version for every build).
set -eu
cd "$(dirname "$0")/.."
app=$PWD
cache=$app/.build-cache
mkdir -p "$cache"

echo "== build tools"
export DEBIAN_FRONTEND=noninteractive
apt-get update -qq
apt-get install -y -qq --no-install-recommends gcc g++ pkg-config git curl ca-certificates \
    dpkg-dev python3 binutils libssl-dev libavcodec-dev libavutil-dev libswscale-dev \
    libopus-dev libpulse-dev libexpat1-dev libdrm-dev >/dev/null
if [ "${RUN_TESTS:-0}" = 1 ]; then
    apt-get install -y -qq --no-install-recommends python3-cryptography >/dev/null
fi

echo "== Rust"
export CARGO_HOME=$cache/cargo RUSTUP_HOME=$cache/rustup
if [ ! -x "$CARGO_HOME/bin/cargo" ]; then
    curl -sSf https://sh.rustup.rs | sh -s -- -y -q --profile minimal --no-modify-path --default-toolchain stable
fi
export PATH=$CARGO_HOME/bin:$PATH
rustup -q update stable
rustup -q target add aarch64-unknown-linux-musl
export CARGO_TARGET_DIR=$cache/target

echo "== moonzero"
./build.sh
./build-deb.sh
deb=$(ls -t moonzero_*_arm64.deb | head -1)

if [ "${RUN_TESTS:-0}" = 1 ]; then
    echo "== tests"
    cargo test --locked --quiet
    tests/run-input-test.sh
    tests/run-zoom-test.sh
    tests/run-gyro-test.sh
    tests/run-devices-test.sh
    tests/run-sound-test.sh
    tests/run-find-test.sh
    tests/run-mock-test.sh
fi

echo "== check"
checker=skills/gh0st-app/tools/gh0st-app-check
[ -f "$checker" ] || checker=.claude/skills/gh0st-app/tools/gh0st-app-check
if [ ! -f "$checker" ] && [ "${RUN_TESTS:-0}" = 1 ]; then
    # The skills aren't in git (they're the Gh0st OS project's): GitHub
    # fetches the checker from their release.
    rm -rf "$cache/gh0st-app-skills"
    curl -fsSL --retry 3 -o "$cache/gh0st-app-skills.zip" \
        https://github.com/therezor/CardPuterZeroOS/releases/latest/download/gh0st-app-skills.zip
    python3 -c 'import sys, zipfile; zipfile.ZipFile(sys.argv[1]).extractall(sys.argv[2])' \
        "$cache/gh0st-app-skills.zip" "$cache/gh0st-app-skills"
    checker=$(find "$cache/gh0st-app-skills" -path '*/gh0st-app/tools/gh0st-app-check' | head -1)
fi
if [ -f "$checker" ]; then
    if ! python3 "$checker" . "$deb"; then
        echo "The checker found problems: read them above." >&2
        [ "${RUN_TESTS:-0}" = 1 ] && exit 1
    fi
elif [ "${RUN_TESTS:-0}" = 1 ]; then
    echo "The gh0st-app checker is missing (skills/gh0st-app/tools)." >&2
    exit 1
fi
if [ -n "${HOST_UID:-}" ]; then
    chown -R "$HOST_UID:${HOST_GID:-$HOST_UID}" build "$deb" third_party .build-cache 2>/dev/null || true
fi
echo "built $deb"
