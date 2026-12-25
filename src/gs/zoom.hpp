// moonzero-gs: a closer look at part of the PC's screen, on the panel.
//
// A desktop squeezed onto 320x170 can't be read. Zoomed, the panel shows a
// part of the picture at 3, 2 or 1 of the stream's pixels to one of its
// own, and the part follows the pointer.
//
// The PC never says where its pointer is, and speeds up relative moves in
// its own way. So while zoomed the pointer is kept here and sent as a
// place on the screen, not as a move.
//
// Copyright (C) 2026 Tri Nguyen
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <cstdint>
#include <mutex>
#include <string>

namespace mz {

struct Rect {
    int x = 0, y = 0, w = 0, h = 0;
};

class Zoom {
public:
    // The stream's size, and the panel's.
    Zoom(int stream_w, int stream_h, int panel_w, int panel_h);

    // Closer by a step (3:1, 2:1, 1:1, those the stream is big enough
    // for), or back by one, up to the whole picture. False at the end.
    bool closer();
    bool back();
    void off();
    // "ZOOM 2:1", or "WHOLE SCREEN".
    std::string label() const;

    // The part to show of a w by h picture, on even pixels. False: all of it.
    bool view(int w, int h, Rect &r) const;
    // For a moment after the part changed: where it is, in 1/1000 of the
    // picture, for the little map.
    bool map(int64_t now_ms, Rect &r) const;

    // Moves the PC's pointer, from any thread: through the zoom in use
    // when it is on, as a plain relative move when not.
    static void move_pointer(int dx, int dy);
    static void use(Zoom *z);

private:
    bool step_fits(int scale) const;
    void set(int scale);
    void follow();
    void send() const;

    const int sw_, sh_, pw_, ph_;
    mutable std::mutex mu_;
    int scale_ = 0;       // the stream's pixels to one of the panel's, 0 when off
    int px_, py_;         // the pointer, on the stream's picture
    int vx_ = 0, vy_ = 0; // the part's corner
    int64_t map_until_ = 0;
};

} // namespace mz
