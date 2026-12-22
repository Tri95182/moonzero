// moonzero-gs: what the panel shows while the picture is on a TV.
//
//          ON HDMI
//   PC 1920X1080 29/30 FPS     the stream: its size, frames a second
//   TV 1920X1200 60HZ          the TV's mode, and why it shows nothing
//    HARDWARE DECODE 8 MS      the decoder, and its time a frame
//          KEYBOARD            the keys' mode, for a moment
//   CTRL+ALT+N: BACK HERE
//
// No files, threads or FFmpeg, so tests can draw it.
//
// Copyright (C) 2026 Tri Nguyen
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <cstdint>
#include <string>

namespace mz {

struct HdmiNote {
    std::string stream;  // stream_line()
    std::string tv;      // Hdmi::status()
    bool tv_bad = false; // the display refuses the picture
    std::string decoder; // "HARDWARE DECODE  8 MS"
    std::string label;   // "MOUSE"; empty most of the time
};

// Draws the note over the whole of an RGB565 screen `w` by `h`.
void draw_hdmi_note(uint16_t *px, int w, int h, const HdmiNote &n);

// "PC 1920X1080 29/30 FPS": the stream's size, and the frames a second
// that arrived and were decoded, out of those asked for. got < 0: not
// measured yet ("PC 1920X1080 30 FPS"). A still desktop sends fewer.
std::string stream_line(int w, int h, int got, int want);

// Frames a second from `frames` in `ms`, rounded, never over `want`: a
// second measured a little short would otherwise say 31 of 30.
int measured_fps(int frames, int64_t ms, int want);

} // namespace mz
