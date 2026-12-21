// moonzero-gs: decodes the PC's H.264 stream and draws it on the panel.
//
// Software decoding with FFmpeg, scaled straight to the panel's size in
// RGB565. The stream is asked for at a small size (640x360 by default),
// so a frame is cheap to decode on the CardputerZero's four cores. On HDMI
// (hdmi.hpp) the frames go to the TV as they come from the decoder, and
// the panel says how to bring them back.
//
// Copyright (C) 2026 Tri Nguyen
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "hdmi.hpp"
#include "screen.hpp"

#include <Limelight.h>

#include <atomic>
#include <cstdint>
#include <mutex>
#include <string>
#include <vector>

struct AVCodecContext;
struct AVFrame;
struct AVPacket;
struct SwsContext;

namespace mz {

enum class Fit { Fill, Whole };

class Video {
public:
    Video(Screen &screen, Fit fit) : screen_(screen), fit_(fit) {}
    ~Video();

    // Moonlight's decoder callbacks, through the instance set below.
    static DECODER_RENDERER_CALLBACKS callbacks();
    static void use(Video *v);

    int setup(int format, int width, int height, int fps);
    int submit(PDECODE_UNIT du);
    void cleanup();

    // Decodes one packet of Annex B data, as a decode unit would carry.
    // For tests.
    int decode(const uint8_t *data, size_t len);

    // Shown: frames go to the panel. Hidden while the app draws over it.
    void set_shown(bool shown);
    // A label in the corner for a moment ("MOUSE"); empty clears it. On
    // HDMI it shows on the panel.
    void set_label(const std::string &text);
    // Frames to the TV (open), or back to the panel (nullptr).
    void set_hdmi(Hdmi *hdmi);
    bool on_hdmi() const { return hdmi_.load() != nullptr; }
    void redraw();

    int frames() const { return frames_; }

private:
    void scale(AVFrame *f);
    void present_locked();
    void draw_hdmi_note();

    Screen &screen_;
    Fit fit_;
    AVCodecContext *ctx_ = nullptr;
    AVFrame *frame_ = nullptr;
    AVPacket *pkt_ = nullptr;
    SwsContext *sws_ = nullptr;
    std::vector<uint8_t> in_;     // one decode unit, with FFmpeg's padding
    std::vector<uint16_t> scaled_; // the picture at its scaled size
    std::vector<uint16_t> back_;   // the screen, without the label
    std::vector<uint16_t> out_;    // the screen, with the label
    int sw_ = 0, sh_ = 0;          // scaled size
    int src_w_ = 0, src_h_ = 0, src_fmt_ = -1;
    std::mutex mu_;
    bool shown_ = false;
    bool have_frame_ = false;
    std::string label_;
    std::atomic<Hdmi *> hdmi_{nullptr};
    std::atomic<int> frames_{0};
};

} // namespace mz
