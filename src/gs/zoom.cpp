// Copyright (C) 2026 Tri Nguyen
// SPDX-License-Identifier: GPL-3.0-or-later
#include "zoom.hpp"

#include "util.hpp"

#include <Limelight.h>

#include <algorithm>
#include <atomic>

namespace mz {

namespace {

constexpr int kMaxScale = 3;
constexpr int64_t kMapMs = 1500;
// Past an edge by one part in this many of the width: not by accident.
constexpr int kPush = 10;

std::mutex g_mu;
Zoom *g_zoom = nullptr;
std::atomic<bool> g_watch_only{false};

} // namespace

Zoom::Zoom(int stream_w, int stream_h, int panel_w, int panel_h, bool at_pointer)
    : sw_(stream_w), sh_(stream_h), pw_(panel_w), ph_(panel_h), px_(stream_w / 2), py_(stream_h / 2),
      at_pointer_(at_pointer), cx_(stream_w / 2), cy_(stream_h / 2) {}

// A step has to show less than the whole width, and fit in the height.
bool Zoom::step_fits(int scale) const { return pw_ * scale < sw_ && ph_ * scale <= sh_; }

bool Zoom::closer() {
    std::lock_guard<std::mutex> l(mu_);
    int s = scale_ ? scale_ - 1 : kMaxScale;
    while (s > 0 && !step_fits(s)) s--;
    if (s == 0) return false;
    set(s);
    return true;
}

bool Zoom::back() {
    std::lock_guard<std::mutex> l(mu_);
    if (!scale_) return false;
    int s = scale_ + 1;
    if (s > kMaxScale || !step_fits(s)) {
        scale_ = 0;
        pan_ = false;
    } else {
        set(s);
    }
    return true;
}

// Around the pointer; around the middle of the view if that was moved away
// from it, or has nothing to do with it.
void Zoom::set(int scale) {
    bool to_pointer = at_pointer_ && (!scale_ || (!(pan_ && panned_) && pointer_in_view()));
    int cx = to_pointer ? px_ : cx_, cy = to_pointer ? py_ : cy_;
    scale_ = scale;
    vx_ = cx - pw_ * scale / 2;
    vy_ = cy - ph_ * scale / 2;
    clamp_view();
    if (!to_pointer) return;
    placed_ = true;
    send();
}

void Zoom::off() {
    std::lock_guard<std::mutex> l(mu_);
    scale_ = 0;
    pan_ = false;
    placed_ = edges_;
}

void Zoom::set_edges(bool on) {
    std::lock_guard<std::mutex> l(mu_);
    if (edges_ == on) return;
    edges_ = on;
    push_ = cross_ = 0;
    if (!on) {
        placed_ = scale_ && at_pointer_;
    } else if (!placed_) {
        placed_ = true;
        px_ = sw_ / 2;
        py_ = sh_ / 2;
        send();
    }
}

bool Zoom::edges() const {
    std::lock_guard<std::mutex> l(mu_);
    return edges_;
}

int Zoom::take_cross() {
    std::lock_guard<std::mutex> l(mu_);
    int c = cross_;
    cross_ = 0;
    return c;
}

void Zoom::leave(int dir) {
    std::lock_guard<std::mutex> l(mu_);
    away_ = true;
    push_ = cross_ = 0;
    if (dir) {
        px_ = dir > 0 ? 0 : sw_ - 1;
    } else {
        px_ = sw_ / 2;
        py_ = sh_ / 2;
    }
    if (scale_ && at_pointer_) follow();
}

void Zoom::arrive() {
    std::lock_guard<std::mutex> l(mu_);
    if (!away_) return;
    away_ = false;
    send();
}

bool Zoom::toggle_pan() {
    std::lock_guard<std::mutex> l(mu_);
    if (!scale_) return false;
    if (pan_) stop_pan();
    else start_pan();
    return true;
}

void Zoom::start_pan() {
    if (!pan_) panned_ = false;
    pan_ = true;
    map_until_ = now_ms() + kMapMs;
}

bool Zoom::pointer_in_view() const {
    return px_ >= vx_ && px_ < vx_ + pw_ * scale_ && py_ >= vy_ && py_ < vy_ + ph_ * scale_;
}

void Zoom::stop_pan() {
    pan_ = false;
    if (!at_pointer_ || pointer_in_view()) return;
    px_ = vx_ + pw_ * scale_ / 2;
    py_ = vy_ + ph_ * scale_ / 2;
    send();
}

std::string Zoom::label() const {
    std::lock_guard<std::mutex> l(mu_);
    return scale_ ? "ZOOM " + std::to_string(scale_) + ":1" : "WHOLE SCREEN";
}

// Moves the view just enough to keep the pointer out of its outer quarter,
// so small moves don't scroll it.
void Zoom::follow() {
    int w = pw_ * scale_, h = ph_ * scale_;
    vx_ = std::clamp(vx_, px_ - w * 3 / 4, px_ - w / 4);
    vy_ = std::clamp(vy_, py_ - h * 3 / 4, py_ - h / 4);
    clamp_view();
}

void Zoom::clamp_view() {
    vx_ = std::clamp(vx_, 0, sw_ - pw_ * scale_);
    vy_ = std::clamp(vy_, 0, sh_ - ph_ * scale_);
    cx_ = vx_ + pw_ * scale_ / 2;
    cy_ = vy_ + ph_ * scale_ / 2;
    map_until_ = now_ms() + kMapMs;
}

void Zoom::send() const {
    if (away_ || g_watch_only) return;
    LiSendMousePositionEvent(static_cast<short>(px_), static_cast<short>(py_), static_cast<short>(sw_),
                             static_cast<short>(sh_));
}

bool Zoom::view(int w, int h, Rect &r) const {
    std::lock_guard<std::mutex> l(mu_);
    if (!scale_ || w != sw_ || h != sh_) return false;
    // Even, as the colour planes have half the picture's pixels.
    r = {vx_ & ~1, vy_ & ~1, pw_ * scale_, ph_ * scale_};
    return true;
}

bool Zoom::map(int64_t now, Rect &r) const {
    std::lock_guard<std::mutex> l(mu_);
    if (!scale_ || now >= map_until_) return false;
    r = {vx_ * 1000 / sw_, vy_ * 1000 / sh_, pw_ * scale_ * 1000 / sw_, ph_ * scale_ * 1000 / sh_};
    return true;
}

void Zoom::set_watch_only(bool on) { g_watch_only = on; }

void Zoom::use(Zoom *z) {
    std::lock_guard<std::mutex> l(g_mu);
    g_zoom = z;
}

void Zoom::move_pointer(int dx, int dy) {
    std::lock_guard<std::mutex> g(g_mu);
    if (g_zoom) {
        Zoom &z = *g_zoom;
        std::lock_guard<std::mutex> l(z.mu_);
        if (z.pan_) {
            z.panned_ = true;
            z.vx_ += dx * z.scale_;
            z.vy_ += dy * z.scale_;
            z.clamp_view();
            return;
        }
        if (z.placed_) {
            // As far on the panel at every step; on the whole picture half
            // that at most, or small things would be hard to hit.
            int s = z.scale_ ? z.scale_ : std::clamp(z.sw_ / z.pw_ / 2, 1, kMaxScale);
            int x = z.px_ + dx * s;
            z.px_ = std::clamp(x, 0, z.sw_ - 1);
            z.py_ = std::clamp(z.py_ + dy * s, 0, z.sh_ - 1);
            if (z.scale_ && z.at_pointer_) z.follow();
            z.send();
            if (!z.edges_ || z.away_ || !dx) return;
            int over = x - z.px_;
            // Off the edge, or turned back from it: start again.
            if (!over) z.push_ = 0;
            else if ((over > 0) != (z.push_ > 0)) z.push_ = over;
            else z.push_ += over;
            if (z.push_ > -z.sw_ / kPush && z.push_ < z.sw_ / kPush) return;
            z.cross_ = z.push_ > 0 ? 1 : -1;
            z.push_ = 0;
            if (z.on_cross_) z.on_cross_();
            return;
        }
        if (z.away_) return;
    }
    if (!g_watch_only) LiSendMouseMoveEvent(static_cast<short>(dx), static_cast<short>(dy));
}

bool Zoom::panning() {
    std::lock_guard<std::mutex> g(g_mu);
    if (!g_zoom) return false;
    std::lock_guard<std::mutex> l(g_zoom->mu_);
    return g_zoom->pan_;
}

bool Zoom::begin_pan() {
    std::lock_guard<std::mutex> g(g_mu);
    if (!g_zoom) return false;
    std::lock_guard<std::mutex> l(g_zoom->mu_);
    if (!g_zoom->scale_) return false;
    g_zoom->start_pan();
    return true;
}

void Zoom::end_pan() {
    std::lock_guard<std::mutex> g(g_mu);
    if (!g_zoom) return;
    std::lock_guard<std::mutex> l(g_zoom->mu_);
    if (g_zoom->pan_) g_zoom->stop_pan();
}

} // namespace mz
