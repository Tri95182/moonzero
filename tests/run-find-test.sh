#!/bin/sh
# Builds and runs tests/find_test.cpp: multicast DNS packets and the
# network sweep's addresses, by hand. Then, with ./build.sh's helper and
# python3-cryptography, finds tests/mock_host.py by a knock on its port,
# and by multicast DNS through tests/fake_mdns.py where this machine's
# network takes multicast.
set -eu
cd "$(dirname "$0")/.."
out=${OUT:-${TMPDIR:-/tmp}/moonzero-test}
mkdir -p "$out"
${CXX:-c++} -std=c++17 -Wall -Wextra -O1 -fsanitize=address,undefined tests/find_test.cpp \
    src/gs/mdns.cpp src/gs/finder.cpp src/gs/util.cpp -lcrypto -lpthread -o "$out/find_test"
"$out/find_test"

gs=build/moonzero-gs
if [ ! -x "$gs" ] || ! python3 -c 'import cryptography' 2>/dev/null; then
    echo "no helper or python3-cryptography: by hand only"
    exit 0
fi
port=$((20000 + $$ % 20000))
home=$(mktemp -d "${TMPDIR:-/tmp}/moonzero-find.XXXXXX")
pids=""
trap 'kill $pids 2>/dev/null || true; rm -rf "$home"' EXIT
python3 tests/mock_host.py --pin 1234 --port "$port" >"$home/mock.log" 2>&1 &
pids="$!"
for i in 1 2 3 4 5 6 7 8 9 10; do
    HOME="$home" "$gs" info --host "127.0.0.1:$port" 2>/dev/null | grep -q "mz online 1" && break
    sleep 0.3
done

fail=0
got=$(HOME="$home" "$gs" find --ms 800 --knock 127.0.0.2,127.0.0.1 --port "$port" 2>/dev/null)
if echo "$got" | grep -q "^mz found 127.0.0.1:$port " && echo "$got" | grep -q "^mz done 1$"; then
    echo "ok   a knock on its port finds the mock PC"
else
    echo "FAIL a knock on its port finds the mock PC: $got"
    fail=1
fi

python3 tests/fake_mdns.py --port "$port" >"$home/mdns.log" 2>&1 &
pids="$pids $!"
sleep 0.5
if grep -q "listening" "$home/mdns.log" 2>/dev/null; then
    got=$(HOME="$home" "$gs" find --ms 1200 --knock 127.0.0.2 --port "$port" 2>/dev/null)
    if echo "$got" | grep -q "^mz found 127.0.0.1:$port " && echo "$got" | grep -q "^mz done 1$"; then
        echo "ok   multicast DNS finds the mock PC"
    elif grep -q "asked" "$home/mdns.log"; then
        echo "FAIL multicast DNS finds the mock PC: $got"
        fail=1
    else
        echo "skip multicast DNS: this network doesn't carry multicast here"
    fi
    got=$(HOME="$home" "$gs" info --host "mockpc.local:$port" 2>/dev/null)
    if echo "$got" | grep -q "mz online 1"; then
        echo "ok   a .local name is found by multicast DNS"
    elif grep -q "asked" "$home/mdns.log"; then
        echo "FAIL a .local name is found by multicast DNS: $got"
        fail=1
    fi
else
    echo "skip multicast DNS: no fake responder ($(head -1 "$home/mdns.log" 2>/dev/null))"
fi
[ "$fail" = 0 ] && echo "all passed"
exit "$fail"
