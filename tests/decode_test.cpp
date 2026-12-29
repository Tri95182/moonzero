// A test of moonzero-gs's picture path, on a PC: decodes a raw H.264 file
// as the stream would, scales it to the panel's size and writes the last
// frame to a plain RGB565 file.
//
//   tests/run-decode-test.sh          builds it and runs it on a test clip
//
// Copyright (C) 2026 Tri Nguyen
// SPDX-License-Identifier: GPL-3.0-or-later
#include "../src/gs/screen.hpp"
#include "../src/gs/video.hpp"

extern "C" {
#include <libavcodec/avcodec.h>
}

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

int main(int argc, char **argv) {
    if (argc < 4) {
        fprintf(stderr, "usage: decode_test IN.h264 OUT.raw fill|whole [LABEL] [ZOOM STEPS] [WxH]\n");
        return 2;
    }
    FILE *f = fopen(argv[1], "rb");
    if (!f) return 1;
    std::vector<uint8_t> data;
    uint8_t buf[65536];
    size_t n;
    while ((n = fread(buf, 1, sizeof buf, f)) > 0) data.insert(data.end(), buf, buf + n);
    fclose(f);

    std::string err;
    mz::Screen screen;
    if (!screen.open_file(argv[2], 320, 170, err)) {
        fprintf(stderr, "%s\n", err.c_str());
        return 1;
    }
    mz::Video video(screen, strcmp(argv[3], "whole") == 0 ? mz::Fit::Whole : mz::Fit::Fill);
    int w = 640, h = 360;
    if (argc > 6 && sscanf(argv[6], "%dx%d", &w, &h) != 2) return 2;
    mz::Zoom zoom(w, h, 320, 170);
    for (int i = argc > 5 ? atoi(argv[5]) : 0; i > 0; i--) zoom.closer();
    video.set_zoom(&zoom);
    if (video.setup(VIDEO_FORMAT_H264, w, h, 30) != 0) return 1;
    video.set_shown(true);
    if (argc > 4) video.set_label(argv[4]);
    if (argc > 4 && !strcmp(argv[4], "MOUSE")) video.set_overlay({"29/30 FPS  3.8 MBPS", "NET 58 MS  LOST 1%", "PC 5 MS  DECODE 12 MS"});

    // Split the file into access units as the stream's decode units are.
    AVCodecParserContext *parser = av_parser_init(AV_CODEC_ID_H264);
    AVCodecContext *pctx = avcodec_alloc_context3(avcodec_find_decoder(AV_CODEC_ID_H264));
    std::vector<uint8_t> unit;
    size_t off = 0;
    int units = 0, needs_idr = 0;
    auto t0 = std::chrono::steady_clock::now();
    while (off < data.size() || true) {
        uint8_t *out = nullptr;
        int out_len = 0;
        bool flush = off >= data.size();
        int used = av_parser_parse2(parser, pctx, &out, &out_len, flush ? nullptr : data.data() + off,
                                    flush ? 0 : static_cast<int>(data.size() - off), AV_NOPTS_VALUE,
                                    AV_NOPTS_VALUE, 0);
        off += static_cast<size_t>(used);
        if (out_len > 0) {
            unit.assign(out, out + out_len);
            unit.resize(unit.size() + AV_INPUT_BUFFER_PADDING_SIZE, 0);
            if (video.decode(unit.data(), static_cast<size_t>(out_len)) != DR_OK) needs_idr++;
            units++;
        }
        if (flush && out_len == 0) break;
    }
    double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    printf("units %d frames %d errors %d, %.2f ms a frame\n", units, video.frames(), needs_idr,
           video.frames() ? ms / video.frames() : 0.0);
    av_parser_close(parser);
    avcodec_free_context(&pctx);
    video.cleanup();
    return video.frames() > 0 ? 0 : 1;
}
