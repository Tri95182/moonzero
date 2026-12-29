// A test of moonzero-gs's zoom, on a PC: the steps, the part in view as
// the pointer moves, and what would go to the PC.
//
//   tests/run-zoom-test.sh
//
// Copyright (C) 2026 Tri Nguyen
// SPDX-License-Identifier: GPL-3.0-or-later
#include "../src/gs/screens.hpp"
#include "../src/gs/switchwatch.hpp"
#include "../src/gs/util.hpp"
#include "../src/gs/zoom.hpp"

#include <Limelight.h>

#include <algorithm>
#include <algorithm>
#include <array>
#include <cstdio>
#include <functional>
#include <set>
#include <string>

static std::string sent;

// Sunshine's part in changing screens, as its input.cpp and
// video_capture_groups.h have it: with Ctrl, Alt and Shift down, F1 to F13
// pick a screen, the last one for a number past the end.
struct Sunshine {
    int count = 2, now = 0, to_pc = 0;
    std::set<int> down;
    void key(int vk, bool press) {
        bool all = down.count(0xA2) && down.count(0xA4) && down.count(0xA0);
        if (press && all && vk >= 0x70 && vk <= 0x7C) {
            now = std::clamp(vk - 0x70, 0, count - 1);
            return;
        }
        if (press && vk >= 0x70 && vk <= 0x7C) to_pc++;
        if (press) down.insert(vk);
        else down.erase(vk);
    }
};
static Sunshine pc;

extern "C" {
int LiSendKeyboardEvent(short code, char action, char) {
    pc.key(code & 0x7fff, action == KEY_ACTION_DOWN);
    return 0;
}
int LiSendMouseMoveEvent(short dx, short dy) {
    sent = "move " + std::to_string(dx) + " " + std::to_string(dy);
    return 0;
}
int LiSendMousePositionEvent(short x, short y, short w, short h) {
    sent = "at " + std::to_string(x) + " " + std::to_string(y) + " of " + std::to_string(w) + " " +
           std::to_string(h);
    return 0;
}
}

static int failures = 0;
static void check(const char *what, const std::string &got, const std::string &want) {
    bool ok = got == want;
    if (!ok) failures++;
    printf("%s %s", ok ? "ok  " : "FAIL", what);
    if (!ok) printf("\n  got: %s\n  want: %s", got.c_str(), want.c_str());
    printf("\n");
}

static std::string part(const mz::Zoom &z, int w, int h) {
    mz::Rect r;
    if (!z.view(w, h, r)) return "all";
    return std::to_string(r.x) + "," + std::to_string(r.y) + " " + std::to_string(r.w) + "x" + std::to_string(r.h);
}

static std::string steps(int w, int h) {
    mz::Zoom z(w, h, 320, 170);
    std::string s;
    for (int i = 0; i < 4; i++) s += z.closer() ? z.label() + ";" : "end;";
    s += " back ";
    for (int i = 0; i < 4; i++) s += z.back() ? z.label() + ";" : "end;";
    return s;
}

int main() {
    using mz::Zoom;
    check("1920x1080 has three steps", steps(1920, 1080), "ZOOM 3:1;ZOOM 2:1;ZOOM 1:1;end; back ZOOM 2:1;ZOOM 3:1;WHOLE SCREEN;end;");
    check("1280x720 has three steps", steps(1280, 720), "ZOOM 3:1;ZOOM 2:1;ZOOM 1:1;end; back ZOOM 2:1;ZOOM 3:1;WHOLE SCREEN;end;");
    check("854x480 has two", steps(854, 480), "ZOOM 2:1;ZOOM 1:1;end;end; back ZOOM 2:1;WHOLE SCREEN;end;end;");
    check("640x360 has one", steps(640, 360), "ZOOM 1:1;end;end;end; back WHOLE SCREEN;end;end;end;");
    check("320x180 has none", steps(320, 180), "end;end;end;end; back end;end;end;end;");

    Zoom::move_pointer(5, -3);
    check("no zoom: a relative move", sent, "move 5 -3");

    Zoom z(1920, 1080, 320, 170);
    Zoom::use(&z);
    Zoom::move_pointer(4, 4);
    check("zoom off: a relative move", sent, "move 4 4");
    check("off: the whole picture", part(z, 1920, 1080), "all");
    z.closer();
    check("3:1 in the middle", part(z, 1920, 1080), "480,284 960x510");
    check("the pointer is put there", sent, "at 960 540 of 1920 1080");
    check("a picture of another size is left whole", part(z, 1280, 720), "all");
    mz::Rect m;
    check("the map shows for a moment", z.map(mz::now_ms(), m) ? "yes" : "no", "yes");
    check("and goes", z.map(mz::now_ms() + 5000, m) ? "yes" : "no", "no");

    Zoom::move_pointer(10, 0);
    check("3:1: a move is three times as far", sent, "at 990 540 of 1920 1080");
    check("a small move doesn't scroll", part(z, 1920, 1080), "480,284 960x510");
    z.closer();
    z.closer();
    check("1:1 around the pointer", part(z, 1920, 1080), "830,454 320x170");
    Zoom::move_pointer(100, 0);
    check("1:1: a move is as far as it says", sent, "at 1090 540 of 1920 1080");
    check("near the edge the view follows", part(z, 1920, 1080), "850,454 320x170");
    Zoom::move_pointer(-32000, -32000);
    check("the corner stops the pointer", sent, "at 0 0 of 1920 1080");
    check("and the view", part(z, 1920, 1080), "0,0 320x170");
    Zoom::move_pointer(32000, 32000);
    check("the other corner too", sent, "at 1919 1079 of 1920 1080");
    check("with the view inside the picture", part(z, 1920, 1080), "1600,910 320x170");
    z.back();
    check("back a step around the pointer, inside the picture", part(z, 1920, 1080), "1280,740 640x340");
    z.back();
    z.back();
    Zoom::move_pointer(-100, -100);
    check("whole again: still a place, 3 for 1", sent, "at 1619 779 of 1920 1080");
    z.closer();
    check("the next zoom is where the pointer went", part(z, 1920, 1080), "960,524 960x510");
    check("and leaves it there", sent, "at 1619 779 of 1920 1080");

    z.closer();
    z.closer();
    check("1:1 there", part(z, 1920, 1080), "1458,694 320x170");
    sent = "nothing";
    check("panning starts", z.toggle_pan() && Zoom::panning() ? "yes" : "no", "yes");
    Zoom::move_pointer(-58, 6);
    check("panning moves the view", part(z, 1920, 1080), "1400,700 320x170");
    Zoom::end_pan();
    check("not a pointer still in view", sent, "nothing");
    z.toggle_pan();
    Zoom::move_pointer(-1000, 0);
    check("further", part(z, 1920, 1080), "400,700 320x170");
    z.back();
    check("a step back stays around the view", part(z, 1920, 1080), "240,614 640x340");
    check("still without the pointer", sent, "nothing");
    z.toggle_pan();
    check("the end brings the pointer into view", sent, "at 561 785 of 1920 1080");
    check("and the view stays", part(z, 1920, 1080), "240,614 640x340");
    z.toggle_pan();
    Zoom::move_pointer(-32000, -32000);
    check("panning stops at the edge", part(z, 1920, 1080), "0,0 640x340");
    z.back();
    z.back();
    check("the whole picture ends panning", Zoom::panning() ? "yes" : "no", "no");
    check("which needs a zoom", z.toggle_pan() ? "yes" : "no", "no");
    z.closer();
    z.off();
    check("off at once", part(z, 1920, 1080), "all");
    Zoom::move_pointer(1, 1);
    check("off: relative moves again", sent, "move 1 1");

    Zoom l(1920, 1080, 320, 170, false);
    Zoom::use(&l);
    sent = "nothing";
    l.closer();
    check("at the last place: first the middle", part(l, 1920, 1080), "480,284 960x510");
    check("the pointer is left alone", sent, "nothing");
    Zoom::move_pointer(400, 7);
    check("its moves stay relative", sent, "move 400 7");
    check("and don't move the view", part(l, 1920, 1080), "480,284 960x510");
    sent = "nothing";
    l.toggle_pan();
    Zoom::move_pointer(-100, 0);
    l.toggle_pan();
    check("panning does", part(l, 1920, 1080), "180,284 960x510");
    l.back();
    l.closer();
    check("the next zoom is at the last place", part(l, 1920, 1080), "180,284 960x510");
    l.closer();
    check("and goes closer around its middle", part(l, 1920, 1080), "340,370 640x340");
    check("all without the pointer", sent, "nothing");
    Zoom::use(nullptr);

    auto on = [] { return std::to_string(pc.now + 1) + (pc.down.empty() ? "" : " keys down"); };
    mz::Screens s2(2);
    s2.next();
    check("next: the second screen, no key left down", on() + s2.label(), "2SCREEN 2");
    s2.next();
    check("next: the first again", on() + s2.label(), "1SCREEN 1");
    check("no F key reached the PC", std::to_string(pc.to_pc), "0");
    check("nothing left of the first", s2.beside(-1) ? "yes" : "no", "no");
    s2.beside(1);
    check("right of it the second", on(), "2");
    check("nothing right of that", s2.beside(1) ? "yes" : "no", "no");
    s2.beside(-1);
    mz::Screens r(3, true);
    check("first rightmost: nothing right of it", r.beside(1) ? "yes" : "no", "no");
    r.beside(-1);
    check("and the second on its left", on(), "2");
    {
        // Three screens, the second without a picture.
        pc.count = 3;
        mz::Screens s(3);
        s.next();
        check("to the second", on(), "2");
        s.give_up();
        check("no picture there: back to the first", on(), "1");
        s.next();
        check("next is now the third", on(), "3");
        check("follow mouse stops at the bad one", s.beside(-1) ? "yes" : "no", "no");
        s.give_up();
        check("no picture there either: the first", on(), "1");
        check("then they get another try", s.next() ? "yes" : "no", "yes");
        check("from the second again", on(), "2");
    }
    {
        using W = mz::SwitchWatch;
        // Runs a watch from 0 ms, asking each 30 ms; what(ms) gives units,
        // keys and pictures. Returns what it said, with the times.
        auto run = [](std::function<std::array<int, 3>(int)> what) {
            W w;
            std::string said;
            auto a = what(0);
            w.start(0, a[0], a[1], a[2]);
            for (int t = 30; w.on() && t < 20000; t += 30) {
                a = what(t);
                W::Say s = w.step(t, a[0], a[1], a[2]);
                const char *n = s == W::Say::Arrived ? "arrived" : s == W::Say::Restart ? "restart" : "failed";
                if (s != W::Say::Nothing) said += std::string(said.empty() ? "" : ", ") + n + " " + std::to_string(t / 1000);
            }
            return said + (w.on() ? ", never ends" : "");
        };
        using A = std::array<int, 3>;
        check("a good switch", run([](int t) { return t < 600 ? A{9, 1, 9} : A{9 + t / 33, 2, 9 + t / 33}; }), "arrived 0");
        check("a still screen is no failure", run([](int t) { return t < 600 ? A{9, 1, 9} : A{10, 2, 10}; }), "arrived 0");
        check("no frames at all: back", run([](int) { return A{9, 1, 9}; }), "arrived 2, failed 4");
        check("the old screen's last frames, then none: back",
              run([](int t) { return A{9 + std::min(t / 33, 5), 1, 9 + std::min(t / 33, 5)}; }), "arrived 2, failed 4");
        check("frames and no picture: a new decoder, then back",
              run([](int t) { return A{9 + t / 33, 2 , 9}; }), "restart 1, arrived 2, failed 5");
        check("a new decoder that helps",
              run([](int t) { return A{9 + t / 33, t < 1500 ? 1 + (t >= 300) : 3, t < 1500 ? 9 : 9 + t / 33}; }),
              "arrived 0, restart 1");
        check("a PC that ignores the switch", run([](int t) { return A{9 + t / 33, 1, 9 + t / 33}; }), "arrived 2");
    }
    mz::Screens one(1);
    check("one screen: no next", one.next() ? "yes" : "no", "no");

    Zoom e(1920, 1080, 320, 170);
    Zoom::use(&e);
    int crossed = 0;
    e.set_on_cross([&] { crossed++; });
    Zoom::move_pointer(1, 0);
    check("not following: a relative move", sent, "move 1 0");
    e.set_edges(true);
    check("following: the pointer is placed", sent, "at 960 540 of 1920 1080");
    Zoom::move_pointer(320, 0);
    check("to the edge", sent, "at 1919 540 of 1920 1080");
    check("touching it is not a push", std::to_string(e.take_cross()), "0");
    Zoom::move_pointer(50, 0);
    Zoom::move_pointer(-1, 0);
    Zoom::move_pointer(50, 0);
    check("nor two small ones with a turn between", std::to_string(e.take_cross()), "0");
    Zoom::move_pointer(50, 0);
    check("a push on is, once", std::to_string(crossed), "1");
    check("on the right", std::to_string(e.take_cross()), "1");
    check("and taken once", std::to_string(e.take_cross()), "0");
    e.leave(1);
    sent = "nothing";
    Zoom::move_pointer(10, 10);
    check("between screens nothing is sent", sent, "nothing");
    e.arrive();
    check("then it is at the other side, moved meanwhile", sent, "at 30 570 of 1920 1080");
    e.arrive();
    Zoom::move_pointer(-100, 0);
    check("back past the left edge", std::to_string(e.take_cross()), "-1");
    e.leave(-1);
    e.arrive();
    check("comes in on the right", sent, "at 1919 570 of 1920 1080");
    e.closer();
    e.leave(1);
    e.arrive();
    check("zoomed, the view comes along", part(e, 1920, 1080), "0,314 960x510");
    e.off();
    Zoom::move_pointer(1, 0);
    check("on HDMI it still follows", sent, "at 3 570 of 1920 1080");
    e.set_edges(false);
    Zoom::move_pointer(1, 0);
    check("not following: relative again", sent, "move 1 0");
    e.leave(0);
    sent = "nothing";
    Zoom::move_pointer(5, 5);
    check("a change without following: nothing between", sent, "nothing");
    e.arrive();
    check("then the pointer is in the middle", sent, "at 960 540 of 1920 1080");
    Zoom::move_pointer(5, 5);
    check("and its moves relative", sent, "move 5 5");
    Zoom::use(nullptr);

    printf(failures ? "%d failed\n" : "all passed\n", failures);
    return failures ? 1 : 0;
}
