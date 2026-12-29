// moonzero-gs: one streaming session, from /launch to the end.
//
// Copyright (C) 2026 Tri Nguyen
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "sinks.hpp"
#include "input.hpp"
#include "util.hpp"
#include "video.hpp"

#include <string>

namespace mz {

struct StreamOptions {
    Address addr;
    int app_id = 0;
    int width = 640, height = 360, fps = 30;
    int bitrate = 0; // kbps; 0 picks one for the size
    Fit fit = Fit::Fill;
    bool sound = true;
    bool pc_sound = false;
    SoundOut sound_out = SoundOut::Auto; // where the sound plays (sinks.hpp)
    Input::Mode mode = Input::Mode::Keyboard;
    bool zoom_at_pointer = true; // or at the last place, moved by hand
    int screens = 2;                 // how many the PC has
    bool first_screen_right = false; // the first is the rightmost
    bool stats = false;      // the stream's numbers over the picture
    bool watch_only = false; // no keys, mouse or gamepad to the PC
    int air = 2; // the air mouse: 0 off, 1 slow, 2 normal, 3 fast
    bool hdmi = false; // start on the TV, if one is plugged in
    bool hw = true;    // the hardware decoder, where it answers
    int keys_fd = -1; // the app's pipe of keys and commands
    // Tests: draw into a plain file of this size instead of the panel.
    std::string fb_file;
    int fb_w = 320, fb_h = 170;
};

// The bitrate Moonlight picks for a size and frame rate, in kbps.
int auto_bitrate(int width, int height, int fps);

int run_stream(const StreamOptions &o);

} // namespace mz
