#!/bin/sh
# Builds moonzero into build/: the app, in Rust on SDK v1, and
# moonzero-gs, its streaming helper in C++. For the device, run it on arm64
# Linux with Debian trixie's packages (scripts/build-in-docker.sh does it
# all in a container):
#
#   ./build.sh
#
# The helper needs a C and C++ compiler, pkg-config, git, and the -dev
# packages of OpenSSL, FFmpeg (libavcodec, libavutil, libswscale), Opus,
# PulseAudio, Expat and libdrm (for HDMI):
#
#   apt install g++ pkg-config git libssl-dev libavcodec-dev \
#     libavutil-dev libswscale-dev libopus-dev libpulse-dev libexpat1-dev \
#     libdrm-dev
#
# The app needs Rust 1.98 or newer and the device's target:
#
#   rustup target add aarch64-unknown-linux-musl
#
# ONLY=gs builds the helper alone. TARGET=host builds the app for this PC,
# to run with --sim.
set -eu
cd "$(dirname "$0")"

CC=${CC:-cc}
CXX=${CXX:-c++}
PKG_CONFIG=${PKG_CONFIG:-pkg-config}
OPT=${OPT:--O2}
JOBS=${JOBS:-$(nproc 2>/dev/null || echo 2)}
ONLY=${ONLY:-all}

out=build
obj=$out/obj
# Objects from another compiler or machine (an x86 test build, then the
# arm64 one) must not be reused.
target=$($CXX -dumpmachine 2>/dev/null || echo unknown)
if [ -f "$out/target" ] && [ "$(cat "$out/target")" != "$target" ]; then
    rm -rf "$out"
fi
mkdir -p "$obj/ml" "$obj/gs"
echo "$target" > "$out/target"

# Moonlight's streaming core, pinned to a known commit.
ML=third_party/moonlight-common-c
ML_URL=https://github.com/moonlight-stream/moonlight-common-c.git
ML_COMMIT=bf0fe07b3df9b1250c9627bbebe18c30c7b5118b
if [ ! -f "$ML/src/Limelight.h" ] || [ ! -f "$ML/enet/include/enet/enet.h" ] || [ ! -f "$ML/nanors/rs.c" ]; then
    echo "fetching moonlight-common-c $ML_COMMIT"
    rm -rf "$ML"
    mkdir -p "$ML"
    git -C "$ML" init -q
    git -C "$ML" remote add origin "$ML_URL"
    git -C "$ML" fetch -q --depth 1 origin "$ML_COMMIT"
    git -C "$ML" checkout -q FETCH_HEAD
    git -C "$ML" submodule -q update --init --depth 1
fi

deps="openssl libavcodec libavutil libswscale opus libpulse-simple libpulse expat libdrm"
dep_cflags=$($PKG_CONFIG --cflags $deps)
dep_libs=$($PKG_CONFIG --libs $deps)

# Compiles $2 to $1 with the rest as flags, unless the object is newer
# than it and than $newer_than (the helper's newest header, so a changed
# header rebuilds every file that may use it). Up to $JOBS at once; flush
# waits for them and stops the build if one failed.
pids=""
newer_than=""
flush() {
    failed=0
    for p in $pids; do
        wait "$p" || failed=1
    done
    pids=""
    if [ "$failed" != 0 ]; then
        echo "build failed" >&2
        exit 1
    fi
}
compile() {
    o=$1
    src=$2
    shift 2
    if [ "$o" -nt "$src" ] && { [ -z "$newer_than" ] || [ "$o" -nt "$newer_than" ]; }; then return 0; fi
    echo "  CC $src"
    "$@" -c "$src" -o "$o" &
    pids="$pids $!"
    set -- $pids
    if [ "$#" -ge "$JOBS" ]; then flush; fi
}

# --- moonlight-common-c, with enet and nanors ---------------------------
enet_defs="-DHAS_FCNTL=1 -DHAS_IOCTL=1 -DHAS_POLL=1 -DHAS_GETNAMEINFO=1 -DHAS_GETADDRINFO=1 \
-DHAS_GETHOSTBYNAME_R=1 -DHAS_GETHOSTBYADDR_R=1 -DHAS_INET_PTON=1 -DHAS_INET_NTOP=1 \
-DHAS_MSGHDR_FLAGS=1 -DHAS_SOCKLEN_T=1"
ml_inc="-I$ML/src -I$ML/enet/include -I$ML/nanors -I$ML/nanors/deps -I$ML/nanors/deps/obl"
ml_objs=""
for f in callbacks compress host list packet peer protocol unix; do
    compile "$obj/ml/enet_$f.o" "$ML/enet/$f.c" $CC $OPT -fPIC $enet_defs -I"$ML/enet/include" -w
    ml_objs="$ml_objs $obj/ml/enet_$f.o"
done
for src in "$ML"/src/*.c "$ML/nanors/rs.c" "$ML/nanors/deps/obl/oblas_common.c" "$ML/nanors/deps/obl/oblas_lite.c"; do
    name=$(basename "$src" .c)
    compile "$obj/ml/$name.o" "$src" $CC $OPT -std=gnu11 -fPIC -DNDEBUG -DHAS_SOCKLEN_T $enet_defs $ml_inc $dep_cflags -w
    ml_objs="$ml_objs $obj/ml/$name.o"
done
flush
rm -f "$out/libmoonlight.a"
ar rcs "$out/libmoonlight.a" $ml_objs

# --- moonzero-gs, the helper ---------------------------------------------
cxxflags="$OPT -std=c++17 -Wall -Wextra -Wno-missing-field-initializers"
gs_objs=""
newer_than=$(ls -t src/gs/*.hpp | head -1)
for src in src/gs/*.cpp; do
    name=$(basename "$src" .cpp)
    compile "$obj/gs/$name.o" "$src" $CXX $cxxflags -I"$ML/src" $dep_cflags
    gs_objs="$gs_objs $obj/gs/$name.o"
done
flush
echo "  LD $out/moonzero-gs"
$CXX $OPT -o "$out/moonzero-gs" $gs_objs "$out/libmoonlight.a" $dep_libs -lpthread

[ "$ONLY" = gs ] && exit 0

# --- moonzero, the app ---------------------------------------------------
# For the device: a static musl binary, linked by the rust-lld that ships
# with rustup, tuned for the Cortex-A53 without the crypto extension it
# lacks (code using it dies with SIGILL). The Rust starter keeps these in
# .cargo/config.toml; here they are environment, the same settings.
TARGET=${TARGET:-aarch64-unknown-linux-musl}
if [ "$TARGET" = host ]; then
    echo "  CARGO moonzero (this PC)"
    cargo build --release --locked
    cp "${CARGO_TARGET_DIR:-target}/release/moonzero" "$out/moonzero"
else
    if [ "$TARGET" = aarch64-unknown-linux-musl ]; then
        : "${CARGO_TARGET_AARCH64_UNKNOWN_LINUX_MUSL_LINKER:=rust-lld}"
        : "${CARGO_TARGET_AARCH64_UNKNOWN_LINUX_MUSL_RUSTFLAGS:=-C target-cpu=cortex-a53 -C target-feature=-aes,-sha2}"
        export CARGO_TARGET_AARCH64_UNKNOWN_LINUX_MUSL_LINKER CARGO_TARGET_AARCH64_UNKNOWN_LINUX_MUSL_RUSTFLAGS
    fi
    echo "  CARGO moonzero ($TARGET)"
    cargo build --release --locked --target "$TARGET"
    cp "${CARGO_TARGET_DIR:-target}/$TARGET/release/moonzero" "$out/moonzero"
fi
echo "built $out/moonzero and $out/moonzero-gs"
