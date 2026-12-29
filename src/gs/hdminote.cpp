// moonzero-gs: what the panel shows while the picture is on a TV.
//
// Copyright (C) 2026 Tri Nguyen
// SPDX-License-Identifier: GPL-3.0-or-later
#include "hdminote.hpp"

#include <cstdio>
#include "font.hpp"

#include <algorithm>
#include <cmath>
#include <vector>

namespace mz {

namespace {

constexpr uint16_t rgb(int r, int g, int b) {
    return static_cast<uint16_t>(((r & 0xF8) << 8) | ((g & 0xFC) << 3) | (b >> 3));
}

struct Line {
    const std::string *text;
    int scale; // as big as it gets; smaller if it's wider than the screen
    uint16_t color;
    int gap; // below it
};

} // namespace

void draw_hdmi_note(uint16_t *px, int w, int h, const HdmiNote &n) {
    std::fill(px, px + static_cast<size_t>(w) * static_cast<size_t>(h), rgb(12, 14, 22));
    static const std::string title = "ON HDMI", back = "CTRL+ALT+N: BACK HERE";
    const uint16_t dim = rgb(110, 120, 150);
    // Each line keeps its place when it's empty, so nothing jumps as the
    // mode's label comes and goes.
    const Line lines[] = {
        {&title, 3, rgb(255, 255, 255), 9},
        {&n.stream, 2, rgb(230, 236, 255), 6},
        {&n.tv, 2, n.tv_bad ? rgb(255, 120, 90) : rgb(150, 160, 190), 6},
        {&n.decoder, 1, dim, 9},
        {&n.label, 2, rgb(120, 220, 160), 9},
        {&back, 1, dim, 0},
    };
    int total = 0;
    for (const Line &l : lines) total += 7 * l.scale + l.gap;
    // Centred below the strip Gh0st may lay over the top rows.
    const int top = 22;
    int y = std::max(top, top + (h - top - total) / 2);
    for (const Line &l : lines) {
        const std::string &s = *l.text;
        int scale = l.scale;
        while (scale > 1 && font::measure(s, scale) > w - 8) scale--;
        if (!s.empty())
            font::draw(px, w, h, (w - font::measure(s, scale)) / 2, y + (7 * (l.scale - scale)) / 2, s, scale,
                       l.color);
        y += 7 * l.scale + l.gap;
    }
}

std::string stream_line(int w, int h, int got, int want) {
    std::string s = "PC " + std::to_string(w) + "X" + std::to_string(h) + " ";
    if (got >= 0) s += std::to_string(got) + "/";
    return s + std::to_string(want) + " FPS";
}

int measured_fps(int frames, int64_t ms, int want) {
    if (frames <= 0 || ms <= 0) return 0;
    int fps = static_cast<int>(std::lround(frames * 1000.0 / static_cast<double>(ms)));
    return want > 0 ? std::min(fps, want) : fps;
}

std::vector<std::string> stats_text(int fps, int want, double mbps, int rtt, int lost, int got, double host_ms,
                                    double decode_ms) {
    char a[48], b[48], c[48], net[16] = "NET -";
    snprintf(a, sizeof a, "%d/%d FPS  %.1f MBPS", fps, want, mbps);
    if (rtt >= 0) snprintf(net, sizeof net, "NET %d MS", std::min(rtt, 9999));
    int all = lost + got, pct = all > 0 ? (lost * 100 + all - 1) / all : 0; // any loss is at least 1
    snprintf(b, sizeof b, "%s  LOST %d%%", net, pct);
    int dec = static_cast<int>(decode_ms + 0.5);
    if (host_ms > 0) snprintf(c, sizeof c, "PC %d MS  DECODE %d MS", static_cast<int>(host_ms + 0.5), dec);
    else snprintf(c, sizeof c, "DECODE %d MS", dec);
    return {a, b, c};
}

} // namespace mz
