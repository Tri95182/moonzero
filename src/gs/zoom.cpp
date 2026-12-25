// Copyright (C) 2026 Tri Nguyen
// SPDX-License-Identifier: GPL-3.0-or-later
#include "zoom.hpp"

#include "util.hpp"

#include <Limelight.h>

#include <algorithm>

namespace mz {

namespace {

constexpr int kMaxScale = 3;
constexpr int64_t kMapMs = 1500;

std::mutex g_mu;
Zoom *g_zoom = nullptr;

} // namespace

Zoom::Zoom(int stream_w, int stream_h, int panel_w, int panel_h)
    : sw_(stream_w), sh_(stream_h), pw_(panel_w), ph_(panel_h), px_(stream_w / 2), py_(stream_h / 2) {}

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
    if (s > kMaxScale || !step_fits(s)) scale_ = 0;
    else set(s);
    return true;
}

// The pointer comes to the middle as the view changes around it.
void Zoom::set(int scale) {
    scale_ = scale;
    vx_ = px_ - pw_ * scale / 2;
    vy_ = py_ - ph_ * scale / 2;
    follow();
    send();
}

void Zoom::off() {
    std::lock_guard<std::mutex> l(mu_);
    scale_ = 0;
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
    vx_ = std::clamp(vx_, 0, sw_ - w);
    vy_ = std::clamp(vy_, 0, sh_ - h);
    map_until_ = now_ms() + kMapMs;
}

void Zoom::send() const {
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

void Zoom::use(Zoom *z) {
    std::lock_guard<std::mutex> l(g_mu);
    g_zoom = z;
}

void Zoom::move_pointer(int dx, int dy) {
    std::lock_guard<std::mutex> g(g_mu);
    if (g_zoom) {
        Zoom &z = *g_zoom;
        std::lock_guard<std::mutex> l(z.mu_);
        if (z.scale_) {
            // As far on the panel at every step.
            z.px_ = std::clamp(z.px_ + dx * z.scale_, 0, z.sw_ - 1);
            z.py_ = std::clamp(z.py_ + dy * z.scale_, 0, z.sh_ - 1);
            z.follow();
            z.send();
            return;
        }
    }
    LiSendMouseMoveEvent(static_cast<short>(dx), static_cast<short>(dy));
}

} // namespace mz
