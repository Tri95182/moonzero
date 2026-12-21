#!/bin/sh
# Builds moonzero's arm64 .deb in a Debian trixie container, from a Mac or
# Linux PC with Docker. On Windows, see the PowerShell line at the top of
# build-in-container.sh. The first run installs Rust and builds the SDK
# under arm64 emulation, which takes a while; later runs are quicker.
set -eu
cd "$(dirname "$0")/.."
docker run --rm --platform linux/arm64 -e HOST_UID="$(id -u)" -e HOST_GID="$(id -g)" \
    -e RUN_TESTS -e DEB_VERSION_SUFFIX \
    -v "$PWD:/app" -w /app debian:trixie sh scripts/build-in-container.sh
