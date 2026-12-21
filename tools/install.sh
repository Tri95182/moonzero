#!/usr/bin/env bash
# Installs the latest moonzero build on a CardputerZero. Run it on the
# device, in a terminal or over SSH:
#
#   curl -fsSL https://raw.githubusercontent.com/Tri95182/moonzero/main/tools/install.sh | bash
#
# It downloads moonzero_arm64.deb from the "latest" release that GitHub
# builds from main, checks it against the release's SHA-256, and installs
# it with apt, which asks for your password and brings the libraries it
# needs. Run it again to update.
#
# Copyright (C) 2026 Tri Nguyen
# SPDX-License-Identifier: GPL-3.0-or-later
set -euo pipefail

REPO="${MOONZERO_REPO:-Tri95182/moonzero}"
URL="https://github.com/${REPO}/releases/download/latest/moonzero_arm64.deb"

if [[ "$(dpkg --print-architecture 2>/dev/null)" != "arm64" ]]; then
    echo "This isn't an arm64 system: run it on the CardputerZero." >&2
    exit 1
fi

tmp="$(mktemp -d)"
trap 'rm -rf "$tmp"' EXIT
# apt reads the file as its own user: let it.
chmod 0755 "$tmp"

fetch() { curl -fL --proto '=https' --tlsv1.2 --retry 5 --retry-delay 5 --retry-all-errors -o "$2" "$1"; }

echo "Downloading ${URL}"
if ! fetch "$URL" "$tmp/moonzero_arm64.deb" || ! fetch "$URL.sha256" "$tmp/moonzero_arm64.deb.sha256"; then
    echo "The download failed. Is the CardputerZero online, and has a GitHub build finished?" >&2
    exit 1
fi
# A build being published at this moment can leave the two out of step:
# better to stop than install half a file.
if ! (cd "$tmp" && sha256sum --quiet -c moonzero_arm64.deb.sha256); then
    echo "The download doesn't match its checksum. Nothing was installed; try again in a minute." >&2
    exit 1
fi
chmod 0644 "$tmp/moonzero_arm64.deb"

echo "Installing (apt asks for your password)"
sudo apt-get install -y "$tmp/moonzero_arm64.deb"

echo
dpkg-query -W -f='Installed ${Package} ${Version}\n' moonzero
echo "Open moonzero from the home screen."
