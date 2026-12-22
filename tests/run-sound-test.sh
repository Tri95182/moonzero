#!/bin/sh
# Builds and runs tests/sound_test.cpp: which output the stream's sound
# plays on. With PulseAudio installed (pulseaudio, pactl) it also starts a
# private sound server, with outputs named as on a CardputerZero, and
# plays through it; without, it checks the choices by hand only. Needs
# ./build.sh run first (ONLY=gs is enough), for Moonlight's library.
set -eu
cd "$(dirname "$0")/.."
out=${OUT:-${TMPDIR:-/tmp}/moonzero-test}
mkdir -p "$out"
PKG_CONFIG=${PKG_CONFIG:-pkg-config}
deps="libpulse libpulse-simple opus"
${CXX:-c++} -std=c++17 -Wall -Wextra -Wno-missing-field-initializers -O1 -fsanitize=address,undefined \
    -Ithird_party/moonlight-common-c/src $($PKG_CONFIG --cflags $deps) tests/sound_test.cpp \
    src/gs/audio.cpp src/gs/sinks.cpp src/gs/util.cpp build/libmoonlight.a \
    $($PKG_CONFIG --libs $deps openssl) -lpthread -o "$out/sound_test"

if ! command -v pulseaudio >/dev/null 2>&1 || ! command -v pactl >/dev/null 2>&1; then
    echo "no PulseAudio here: the choices only"
    exec "$out/sound_test"
fi

run=$(mktemp -d "${TMPDIR:-/tmp}/moonzero-pulse.XXXXXX")
chmod 700 "$run"
export XDG_RUNTIME_DIR="$run" PULSE_RUNTIME_PATH="$run/pulse" HOME="$run"
trap 'pulseaudio --kill >/dev/null 2>&1 || true; rm -rf "$run"' EXIT
# Null sinks stand in for the real outputs, named and described as
# PipeWire names them on a CardputerZero.
pulseaudio -n --daemonize=yes --exit-idle-time=-1 --log-target=file:"$run/log" \
    -L module-native-protocol-unix \
    -L "module-null-sink sink_name=alsa_output.platform-sound.stereo-fallback sink_properties='device.description=Built-in device.api=alsa'"
for i in 1 2 3 4 5 6 7 8 9 10; do pactl info >/dev/null 2>&1 && break; sleep 0.3; done
pactl load-module module-null-sink sink_name=alsa_output.platform-3f902000.hdmi.hdmi-stereo \
    "sink_properties='device.description=HDMI alsa.card_name=vc4-hdmi device.api=alsa'" >/dev/null
pactl load-module module-null-sink sink_name=bluez_output.D8_37_3B_35_E0_81.1 \
    "sink_properties='device.description=JBL device.api=bluez5 device.bus=bluetooth'" >/dev/null
pactl set-default-sink alsa_output.platform-sound.stereo-fallback
"$out/sound_test" --live
