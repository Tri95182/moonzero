#!/bin/sh
# Builds tests/decode_test against the helper's picture code and runs it
# on a test clip made with ffmpeg: 640x360 H.264, as the stream sends.
# Writes fill.png, whole.png, zoom.png, big.png and bigzoom.png to look at, in a folder outside the app
# (everything in the app folder is checked as part of the app).
#
# Needs ./build.sh run first (ONLY=gs is enough), ffmpeg, and Python with
# Pillow for the PNGs.
set -eu
cd "$(dirname "$0")/.."
out=${OUT:-${TMPDIR:-/tmp}/moonzero-test}
mkdir -p "$out"
PKG_CONFIG=${PKG_CONFIG:-pkg-config}
deps="libavcodec libavutil libswscale libdrm"
${CXX:-c++} -O2 -std=c++17 -Wall -Ithird_party/moonlight-common-c/src $($PKG_CONFIG --cflags $deps) \
    tests/decode_test.cpp src/gs/video.cpp src/gs/hdminote.cpp src/gs/hdmi.cpp src/gs/v4l2dec.cpp src/gs/screen.cpp src/gs/zoom.cpp src/gs/util.cpp \
    build/libmoonlight.a $($PKG_CONFIG --libs $deps openssl) -lpthread -o "$out/decode_test"
ffmpeg -loglevel error -y -f lavfi -i testsrc2=size=640x360:rate=30 -t 3 \
    -c:v libx264 -profile:v high -tune zerolatency -x264-params slices=4 -pix_fmt yuv420p \
    -f h264 "$out/clip.h264"
"$out/decode_test" "$out/clip.h264" "$out/fill.raw" fill MOUSE
"$out/decode_test" "$out/clip.h264" "$out/whole.raw" whole
"$out/decode_test" "$out/clip.h264" "$out/zoom.raw" fill "ZOOM 1:1" 1
# 1080p, whose rows are scaled every other one; and a part of it.
ffmpeg -loglevel error -y -f lavfi -i testsrc2=size=1920x1080:rate=30 -t 1 \
    -c:v libx264 -profile:v high -tune zerolatency -x264-params slices=4 -pix_fmt yuv420p \
    -f h264 "$out/big.h264"
"$out/decode_test" "$out/big.h264" "$out/big.raw" whole "" 0 1920x1080
"$out/decode_test" "$out/big.h264" "$out/bigzoom.raw" whole "" 2 1920x1080
python3 - "$out" <<'PY'
import sys
from PIL import Image
d = sys.argv[1]
for name in ("fill", "whole", "zoom", "big", "bigzoom"):
    raw = open(f"{d}/{name}.raw", "rb").read()
    im = Image.frombuffer("RGB", (320, 170), raw, "raw", "BGR;16", 0, 1)
    im.save(f"{d}/{name}.png")
    print(f"wrote {d}/{name}.png")
PY
