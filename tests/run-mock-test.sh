#!/bin/sh
# Runs moonzero-gs against tests/mock_host.py, a pretend Sunshine: a wrong
# PIN, pairing, the app list, a stream that starts (and stops at the RTSP
# step, where the pretend host ends), quitting the app, and a PC whose
# certificate changed. Needs ONLY=gs ./build.sh first, and Python's
# cryptography package.
set -eu
cd "$(dirname "$0")/.."
tmp=$(mktemp -d)
port=${MOCK_PORT:-47989}
python3 tests/mock_host.py --pin 4321 --port "$port" --state "$tmp/host" >"$tmp/host.log" 2>&1 &
host=$!
trap 'kill $host 2>/dev/null; rm -rf "$tmp"' EXIT
sleep 1.5
export HOME="$tmp/home"
mkdir -p "$HOME"
gs=build/moonzero-gs
fails=0
want() { # want NAME PATTERN OUTPUT
    if printf '%s\n' "$3" | grep -q -- "$2"; then
        echo "ok   $1"
    else
        echo "FAIL $1: wanted '$2' in:"
        printf '%s\n' "$3" | sed 's/^/     /'
        fails=$((fails + 1))
    fi
}
addr=127.0.0.1:$port
want "info, before pairing" "mz paired 0" "$($gs info --host "$addr" 2>&1)"
want "apps, before pairing" "mz unpaired" "$($gs apps --host "$addr" 2>&1 || true)"
want "a wrong PIN" "mz error Wrong PIN" "$($gs pair --host "$addr" --pin 1111 2>&1 || true)"
want "the right PIN" "mz paired 1" "$($gs pair --host "$addr" --pin 4321 2>&1)"
want "info, paired" "mz paired 1" "$($gs info --host "$addr" 2>&1)"
apps=$($gs apps --host "$addr" 2>&1)
want "the app list" "mz app 42	Hollow Knight & Co" "$apps"
want "the app list ends" "mz done" "$apps"
out=$($gs stream --host "$addr" --app 881448767 --fb-file "$tmp/fb.raw" 2>&1 || true)
want "a stream reaches RTSP" "mz stage RTSP handshake" "$out"
want "and says why it stopped" "mz error The PC didn't start the stream" "$out"
# The same PC by more addresses: 127.0.0.9 is no one, and the pairing is the
# first address's.
out=$($gs info --host "$addr" --also "127.0.0.9:1" --id MOCK 2>&1)
want "its id" "^mz id MOCK$" "$out"
mkdir -p "$tmp/two/.config"
cp -r "$HOME/.config/moonzero" "$tmp/two/.config/"
for f in "$tmp"/two/.config/moonzero/pins/*; do mv "$f" "$(echo "$f" | sed "s/127[._]0[._]0[._]1\([._:-]\)$port/127.0.0.9\1$port/")"; done
out=$(HOME="$tmp/two" $gs apps --host "127.0.0.9:$port" --also "$addr" --id MOCK 2>&1 || true)
want "by its other address, with the first one's pairing" "mz done" "$out"
out=$($gs info --host "127.0.0.9:$port" --also "$addr" --id OTHER 2>&1 || true)
want "another PC at that address isn't it" "mz online 0" "$out"
want "quit the app" "mz quit" "$($gs quit --host "$addr" 2>&1)"
want "keys and pin are private" "600" "$(stat -c %a "$HOME/.config/moonzero/client/key.pem")"
# The PC reinstalled: a new certificate. HTTPS must refuse it.
kill $host
wait $host 2>/dev/null || true
python3 tests/mock_host.py --pin 4321 --port "$port" --state "$tmp/host" --new-cert >>"$tmp/host.log" 2>&1 &
host=$!
sleep 1.5
want "a changed certificate is refused" "certificate changed" "$($gs apps --host "$addr" 2>&1 || true)"
if [ "$fails" -ne 0 ]; then
    echo "$fails failed"
    exit 1
fi
echo "all passed"
