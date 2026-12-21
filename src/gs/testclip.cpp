// moonzero-gs: a second of 1920x1080 H.264, for `moonzero-gs decode-test`
// (main.cpp): colour bars and a moving pattern, made with
//
//   ffmpeg -f lavfi -i testsrc2=size=1920x1080:rate=30 -t 1 -c:v libx264
//     -profile:v high -preset veryfast -tune zerolatency -crf 34
//     -x264-params slices=4:aud=1:keyint=30:bframes=0 -pix_fmt yuv420p clip.h264
//
// and split at its access unit delimiters into testclip.bin: each frame's
// length (4 bytes, little-endian), then the frame, as Moonlight hands them
// over. 4 slices and no B-frames, as Sunshine sends.
//
// Copyright (C) 2026 Tri Nguyen
// SPDX-License-Identifier: GPL-3.0-or-later
#include "testclip.hpp"

#include <cstring>

__asm__(".section .rodata\n"
        ".balign 16\n"
        ".global mz_testclip_begin\n"
        "mz_testclip_begin:\n"
        ".incbin \"src/gs/testclip.bin\"\n"
        ".global mz_testclip_end\n"
        "mz_testclip_end:\n"
        ".previous\n");

extern "C" const unsigned char mz_testclip_begin[];
extern "C" const unsigned char mz_testclip_end[];

namespace mz {

std::vector<std::pair<const uint8_t *, size_t>> test_clip() {
    std::vector<std::pair<const uint8_t *, size_t>> frames;
    const uint8_t *p = mz_testclip_begin, *end = mz_testclip_end;
    while (end - p >= 4) {
        uint32_t n;
        memcpy(&n, p, 4);
        p += 4;
        if (static_cast<size_t>(end - p) < n) break;
        frames.emplace_back(p, n);
        p += n;
    }
    return frames;
}

} // namespace mz
