// moonzero-gs: decodes the PC's H.264 stream and draws it on the panel.
//
// The VideoCore's hardware decoder where it answers (v4l2dec.hpp), else
// FFmpeg's software decoder; pictures scaled straight to the panel's size
// in RGB565. On HDMI (hdmi.hpp) the pictures go to the TV as they come
// from the decoder, the hardware's without a copy, and the panel says how
// to bring them back.
//
// Copyright (C) 2026 Tri Nguyen
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "hdmi.hpp"
#include "screen.hpp"
#include "v4l2dec.hpp"
#include "zoom.hpp"

#include <Limelight.h>

#include <atomic>
#include <cstdint>
#include <memory>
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
    // hw: try the hardware decoder first.
    Video(Screen &screen, Fit fit, bool hw = false) : screen_(screen), fit_(fit), want_hw_(hw) {}
    ~Video();

    // Moonlight's decoder callbacks, through the instance set below.
    static DECODER_RENDERER_CALLBACKS callbacks();
    static void use(Video *v);

    int setup(int format, int width, int height, int fps);
    int submit(PDECODE_UNIT du);
    void cleanup();

    // Decodes one packet of Annex B data, as a decode unit would carry, in
    // software. For tests.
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
    // Shows the part of the picture this one says, on the panel. Set it
    // before the stream starts.
    void set_zoom(const Zoom *zoom) { zoom_ = zoom; }

    int frames() const { return frames_; }
    // Whole pictures received, not changes to the last: one starts each
    // screen the PC goes to.
    int key_frames() const { return key_frames_; }
    // Frames received, and those lost on the way.
    int units() const { return units_; }
    int lost() const { return lost_; }
    // The mean time the PC took for a frame since the last call, in ms; 0
    // if it doesn't say.
    double take_host_ms();
    // Opens the hardware decoder afresh with the next frame: it takes
    // frames and gives no picture.
    void restart_decoder() { restart_ = true; }
    // Lines over the picture on the panel, small and at the bottom; none
    // clears them.
    void set_overlay(std::vector<std::string> lines);
    // Whether the hardware decodes now, and the mean time from a frame
    // going in to its picture coming out since the last call, in ms.
    bool hardware() const { return hardware_.load(); }
    double take_latency_ms();
    // Lines for the panel's HDMI note: the stream (stream_line()) and the
    // decoder with its speed.
    void set_stats(const std::string &stream, const std::string &decoder);

private:
    std::atomic<int> key_frames_{0}, units_{0}, lost_{0};
    std::atomic<int64_t> host_tenths_{0};
    std::atomic<int> host_n_{0};
    std::atomic<bool> restart_{false};
    int last_number_ = 0; // of the frame before
    std::vector<std::string> overlay_;
    void draw_overlay();
    bool open_software(int width, int height);
    int decode_unit(const uint8_t *data, size_t len);
    bool show_hw(const HwFrame &f);
    void show_soft(AVFrame *f);
    void scale(const uint8_t *const data[], const int linesize[], int w, int h, int fmt, bool uncached);
    bool behind();
    void present_locked();
    void draw_hdmi_note();
    void draw_map(const Rect &part);
    void add_latency(double ms);

    Screen &screen_;
    Fit fit_;
    AVCodecContext *ctx_ = nullptr;
    AVFrame *frame_ = nullptr;
    AVPacket *pkt_ = nullptr;
    SwsContext *sws_ = nullptr;
    std::vector<uint8_t> in_;     // one decode unit, with FFmpeg's padding
    std::vector<uint8_t> rows_;    // the rows to scale, out of the decoder's uncached memory
    std::vector<uint16_t> scaled_; // the picture at its scaled size
    std::vector<uint16_t> back_;   // the screen, without the label
    std::vector<uint16_t> out_;    // the screen, with the label
    int sw_ = 0, sh_ = 0;          // scaled size
    int src_w_ = 0, src_h_ = 0, src_fmt_ = -1; // what sws_ scales: the picture, or a part
    bool zoomed_ = false;
    const Zoom *zoom_ = nullptr;
    int step_ = 1;                 // every how many rows of it are read
    int skipped_ = 0;              // pictures not drawn in a row, being behind
    std::mutex mu_;
    bool shown_ = false;
    bool have_frame_ = false;
    std::string label_;
    std::string stream_line_, decoder_line_;
    std::atomic<Hdmi *> hdmi_{nullptr};
    std::atomic<int> frames_{0};
    bool want_hw_;
    std::shared_ptr<HwDecoder> hw_; // the decoder's thread's alone
    std::atomic<bool> hardware_{false};
    int hw_errors_ = 0;
    int64_t hw_since_ms_ = 0; // its first frame in
    int width_ = 0, height_ = 0; // the stream's
    std::atomic<int64_t> lat_us_{0};
    std::atomic<int> lat_n_{0};
};

} // namespace mz
