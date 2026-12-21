// moonzero-gs: the stream on a TV, through the CardputerZero's HDMI port.
//
// HDMI is the VideoCore's own display (the DRM card named "vc4"), apart
// from the panel's. Taking it, the decoded picture goes to a YUV layer
// that the display hardware scales to the TV, so the CPU only copies each
// frame once, whatever the TV's size. A thread of its own hands frames to
// the display, which waits for the TV's refresh; the decoder never does.
//
// One program drives a screen at a time: with Gh0st's Desktop open on the
// TV, open() says the screen is busy. close(), or the helper's end, gives
// the TV back to the console.
//
// Copyright (C) 2026 Tri Nguyen
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <mutex>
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

    // One frame of YUV 4:2:0 planes, as FFmpeg decodes it: copied, and
    // shown at the TV's next refresh. From the decoder's thread.
    void put(const uint8_t *const data[3], const int linesize[3], int w, int h);

    // Where the picture goes on a screen of sw x sh, and the part of the
    // frame it shows, for fill or whole. Pure, for tests.
    struct Place {
        int sx, sy, sw, sh; // in the frame
        int dx, dy, dw, dh; // on the screen
    };
    static Place place(int w, int h, int screen_w, int screen_h, bool fill);

private:
    struct Buf {
        uint32_t handle = 0, fb = 0, pitch = 0;
        uint8_t *map = nullptr;
        size_t size = 0;
    };
    enum class State { Free, Filling, Ready, Presenting, Shown };

    bool make_dumb(uint32_t w, uint32_t h, uint32_t bpp, Buf &b);
    void free_dumb(Buf &b);
    bool make_frames(int w, int h);
    void free_frames();
    void present_loop();

    int fd_ = -1;
    uint32_t crtc_ = 0, conn_ = 0, plane_ = 0;
    int mode_w_ = 0, mode_h_ = 0;
    bool fill_ = true;
    Buf black_;
    void *saved_crtc_ = nullptr; // drmModeCrtc*: what the console showed

    mutable std::mutex mu_;
    std::condition_variable cv_;
    bool open_ = false;
    bool quit_ = false;
    int filling_ = 0; // put() calls copying now, outside the lock
    int frame_w_ = 0, frame_h_ = 0;
    std::vector<Buf> frames_;
    std::vector<State> state_;
    std::thread thread_;
};

} // namespace mz
