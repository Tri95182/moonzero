// moonzero-gs: a closer look at part of the PC's screen, on the panel.
//
// A desktop squeezed onto 320x170 can't be read. Zoomed, the panel shows a
// part of the picture at 3, 2 or 1 of the stream's pixels to one of its
// own, and the part follows the pointer.
//
// The PC never says where its pointer is, and speeds up relative moves in
// its own way. So from the first zoom on, the pointer is kept here and sent
// as a place on the screen, not as a move: the next zoom finds it.
//
// The part can also be moved by itself (panning), with the pointer left
// where it is. When that ends, a pointer left outside comes into view.
//
// Or, without at_pointer, the part has nothing to do with the pointer: only
// panning moves it, a zoom opens where the last one was (first the middle),
// and the pointer's moves stay relative.
//
// The pointer can also lead from one of the PC's screens to the next
// (edges): it is then always kept here, and a push on past the left or
// right edge says so. While the PC changes screens nothing is sent, as it
// would land on the old one.
//
// Copyright (C) 2026 Tri Nguyen
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <cstdint>
#include <functional>
#include <mutex>
#include <string>

namespace mz {

struct Rect {
    int x = 0, y = 0, w = 0, h = 0;
};

class Zoom {
public:
    // The stream's size, and the panel's.
    Zoom(int stream_w, int stream_h, int panel_w, int panel_h, bool at_pointer = true);

    // Closer by a step (3:1, 2:1, 1:1, those the stream is big enough
    // for), or back by one, up to the whole picture. False at the end.
    bool closer();
    bool back();
    // The whole picture, and relative moves again.
    void off();
    // Starts or ends moving the part by itself. False when not zoomed.
    bool toggle_pan();
    // "ZOOM 2:1", or "WHOLE SCREEN".
    std::string label() const;

    // Whether pushing the pointer past the left or right edge leads to the
    // next screen. on_cross is called, on the mover's thread, when it was.
    void set_edges(bool on);
    bool edges() const;
    void set_on_cross(std::function<void()> f) { on_cross_ = std::move(f); }
    // The edge pushed past since the last call: -1 left, 1 right, 0 none.
    int take_cross();
    // The PC is changing screens: the pointer comes in at the other side,
    // having left by this one (-1, 1), or in the middle (0).
    void leave(int dir);
    // The new screen is here, and with it the pointer.
    void arrive();

    // The part to show of a w by h picture, on even pixels. False: all of it.
    bool view(int w, int h, Rect &r) const;
    // For a moment after the part changed: where it is, in 1/1000 of the
    // picture, for the little map.
    bool map(int64_t now_ms, Rect &r) const;

    // These act on the zoom in use, from any thread.
    //
    // Moves the PC's pointer: to a place once zoomed, as a plain relative
    // move before. While panning it moves the part in view instead.
    static void move_pointer(int dx, int dy);
    static bool panning();
    // Starts panning; false when not zoomed.
    static bool begin_pan();
    // Ends panning, before a click or a key that isn't for it.
    static void end_pan();
    // The pointer on the PC stays where it is.
    static void set_watch_only(bool on);
    static void use(Zoom *z);

private:
    bool step_fits(int scale) const;
    void set(int scale);
    void follow();
    void clamp_view();
    bool pointer_in_view() const;
    void start_pan();
    void stop_pan();
    void send() const;

    const int sw_, sh_, pw_, ph_;
    mutable std::mutex mu_;
    int scale_ = 0;       // the stream's pixels to one of the panel's, 0 when off
    int px_, py_;         // the pointer, on the stream's picture
    int vx_ = 0, vy_ = 0; // the part's corner
    const bool at_pointer_;
    int cx_, cy_; // the middle of the view, or of the last one
    bool placed_ = false; // the pointer is ours to place, since the first zoom
    bool pan_ = false;
    bool panned_ = false; // this panning has moved the view
    int64_t map_until_ = 0;
    bool edges_ = false;
    bool away_ = false; // between screens
    int push_ = 0;      // how far past an edge, left below 0
    int cross_ = 0;
    std::function<void()> on_cross_;
};

} // namespace mz
