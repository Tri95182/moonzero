// moonzero-gs: the stream on a TV, through the CardputerZero's HDMI port.
//
// HDMI is the VideoCore's own display (the DRM card named "vc4"), apart
// from the panel's. Taking it, the decoded picture goes to the screen's
// main layer as YUV, which the display hardware scales to the TV, so the
// CPU only copies each frame once, whatever the TV's size. A thread of its
// own hands frames to the display, which waits for the TV's refresh; the
// decoder never does.
//
// The display hardware (the HVS) has a budget: vc4 refuses a layout that
// needs more than 240 M cycles a second, and a scaled YUV layer costs its
// screen area three times over, once a colour plane. A video layer over a
// black one at 1920x1200 is just past it, so the video is the only layer,
// and the mode is one whose cost fits (video_load()). If the display still
// refuses (ENOSPC), a smaller mode is tried.
//
// One program drives a screen at a time: with Gh0st's Desktop open on the
// TV, open() says the screen is busy. close(), or the helper's end, gives
// the TV back to the console.
//
// Copyright (C) 2026 Tri Nguyen
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <xf86drmMode.h>

#include <atomic>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <vector>

namespace mz {

class Hdmi {
public:
    Hdmi() = default;
    Hdmi(const Hdmi &) = delete;
    Hdmi &operator=(const Hdmi &) = delete;
    ~Hdmi() { close(); }

    // Takes the TV: finds the HDMI card, a TV plugged in and its mode.
    // fill: crop a picture to fill the TV; else show it whole. False with
    // err saying why: no TV, or the screen is in use.
    bool open(bool fill, std::string &err);
    void close();
    bool is_open() const;
    int width() const { return mode_w_; }
    int height() const { return mode_h_; }
    int refresh() const { return mode_hz_; }
    // The video is the screen's main layer (true), or one over it.
    bool on_primary() const { return primary_; }

    // One frame of YUV 4:2:0 planes, as FFmpeg decodes it: copied, and
    // shown at the TV's next refresh. From the decoder's thread.
    void put(const uint8_t *const data[3], const int linesize[3], int w, int h);

    // A hardware decoder's picture, shown as it is, without a copy: an
    // I420 dma-buf of `rows` rows at `pitch` bytes, w x h of it showing.
    // `key` names the buffer, which keeps its display framebuffer from one
    // frame to the next. `done` is called, from any thread, once the TV no
    // longer needs it. False if the display can't take it: copy instead.
    bool put_shared(int dmabuf, uint64_t key, int w, int h, int pitch, int rows, std::function<void()> done);

    // Frames the TV has shown, and the display's last refusal (an errno,
    // 0 for none).
    int shown() const { return shown_count_.load(); }
    int error() const { return error_.load(); }
    // For the panel, in the label font's letters: "TV 1920X1200 60HZ",
    // and why there's no picture if the display refuses it.
    std::string status() const;
    // Called, from the display's thread, when status() changes.
    void set_on_change(std::function<void()> f) { on_change_ = std::move(f); }

    // Where the picture goes on a screen of sw x sh, and the part of the
    // frame it shows, for fill or whole. Pure, for tests.
    struct Place {
        int sx, sy, sw, sh; // in the frame
        int dx, dy, dw, dh; // on the screen
    };
    static Place place(int w, int h, int screen_w, int screen_h, bool fill);
    // What a scaled YUV 4:2:0 picture filling w x h at hz costs the
    // display hardware, as vc4 counts it.
    static uint64_t video_load(int w, int h, int hz);
    static constexpr uint64_t kLoadLimit = 240000000; // vc4's
    // The modes to try, best first: no wider than 1920, not interlaced,
    // within the display's budget with a margin; the TV's preferred one
    // first if it fits. Pure, for tests.
    static std::vector<drmModeModeInfo> modes_to_try(const drmModeModeInfo *modes, int count);

private:
    struct Buf {
        uint32_t handle = 0, fb = 0, pitch = 0;
        uint8_t *map = nullptr;
        size_t size = 0;
    };
    // A frame on its way to the TV: one of our own buffers (own >= 0), or
    // a decoder's, given back with done.
    struct Item {
        uint32_t fb = 0;
        int w = 0, h = 0;
        int own = -1;
        std::function<void()> done;
    };

    bool make_dumb(uint32_t w, uint32_t h, uint32_t bpp, Buf &b);
    void free_dumb(Buf &b);
    bool make_frames(int w, int h);
    void free_frames();
    void show_black();
    bool next_mode();
    void present_loop();
    void changed();
    // An item the TV is done with: our buffer is free again, a decoder's
    // goes on `later`, to call once unlocked.
    void drop(std::optional<Item> &it, std::vector<std::function<void()>> &later);
    void set_ready(Item it, std::vector<std::function<void()>> &later);

    int fd_ = -1;
    uint32_t crtc_ = 0, conn_ = 0, plane_ = 0;
    bool primary_ = false;
    std::vector<drmModeModeInfo> modes_; // to try, best first
    size_t mode_i_ = 0;
    int mode_w_ = 0, mode_h_ = 0, mode_hz_ = 0;
    bool fill_ = true;
    Buf black_;
    drmModeCrtc *saved_crtc_ = nullptr; // what the console showed

    mutable std::mutex mu_;
    std::condition_variable cv_;
    bool open_ = false;
    bool quit_ = false;
    int filling_ = 0; // put() calls copying now, outside the lock
    int frame_w_ = 0, frame_h_ = 0; // our own buffers' size
    std::vector<Buf> frames_;       // our own buffers, for copies
    std::vector<bool> busy_;        // ...in use: filling, or an item
    std::optional<Item> ready_, presenting_, shown_;
    // Decoders' buffers as framebuffers, by key.
    struct Shared {
        uint32_t handle = 0, fb = 0;
    };
    std::map<uint64_t, Shared> shared_;
    std::thread thread_;
    std::atomic<int> shown_count_{0};
    std::atomic<int> error_{0};
    std::function<void()> on_change_;
};

} // namespace mz
