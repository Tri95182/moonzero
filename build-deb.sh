#!/bin/sh
# Packs moonzero_<version>_<arch>.deb in this folder from what ./build.sh
# built for the device. Needs dpkg-deb (Debian, Ubuntu, WSL, or
# `brew install dpkg` on a Mac).
#
#   ./build-deb.sh
set -eu
cd "$(dirname "$0")"
pkg=$(sed -n 's/^Package: //p' DEBIAN/control)
# DEB_VERSION_SUFFIX (CI sets "+ci<run>") makes every build a newer
# version, so apt always upgrades to it.
ver=$(sed -n 's/^Version: //p' DEBIAN/control)${DEB_VERSION_SUFFIX:-}
arch=$(sed -n 's/^Architecture: //p' DEBIAN/control)
for b in build/moonzero build/moonzero-gs; do
    [ -x "$b" ] || { echo "build first: ./build.sh" >&2; exit 1; }
done
root=$(mktemp -d)
trap 'rm -rf "$root"' EXIT
chmod 0755 "$root"  # mktemp makes it 0700, and the deb's ./ would carry that

install -d "$root/DEBIAN" \
  "$root/usr/share/APPLaunch/applications" \
  "$root/usr/share/APPLaunch/bin" \
  "$root/usr/share/APPLaunch/share/images" \
  "$root/usr/share/doc/$pkg"
sed "s/^Version: .*/Version: $ver/" DEBIAN/control > "$root/DEBIAN/control"
chmod 0644 "$root/DEBIAN/control"
install -m 0644 "$pkg.desktop" "$root/usr/share/APPLaunch/applications/$pkg.desktop"
install -m 0755 build/moonzero "$root/usr/share/APPLaunch/bin/moonzero"
install -m 0755 build/moonzero-gs "$root/usr/share/APPLaunch/bin/moonzero-gs"
# Smaller binaries: the symbols stay in build/ for debugging.
${STRIP:-strip} "$root/usr/share/APPLaunch/bin/moonzero" "$root/usr/share/APPLaunch/bin/moonzero-gs" 2>/dev/null ||
    echo "note: not stripped (set STRIP to your cross strip)" >&2
install -m 0644 icon.png "$root/usr/share/APPLaunch/share/images/$pkg.png"
install -m 0644 doc/copyright "$root/usr/share/doc/$pkg/copyright"
install -m 0644 doc/THIRD-PARTY.txt "$root/usr/share/doc/$pkg/THIRD-PARTY.txt"
# The SDK's fonts, icons and code come with their licences. Take a new
# copy from the SDK's crates/gh0st-app/NOTICES.txt when you update it.
install -m 0644 gh0st-app-NOTICES.txt "$root/usr/share/doc/$pkg/gh0st-app-NOTICES.txt"

# xz: every dpkg and checker reads it (Ubuntu would pick zstd).
dpkg-deb -Zxz --root-owner-group --build "$root" "${pkg}_${ver}_${arch}.deb"
