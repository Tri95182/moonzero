// A test of moonzero-gs's zoom, on a PC: the steps, the part in view as
// the pointer moves, and what would go to the PC.
//
//   tests/run-zoom-test.sh
//
// Copyright (C) 2026 Tri Nguyen
// SPDX-License-Identifier: GPL-3.0-or-later
#include "../src/gs/util.hpp"
#include "../src/gs/zoom.hpp"

#include <Limelight.h>

#include <cstdio>
#include <string>

static std::string sent;

extern "C" {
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
    Zoom::move_pointer(1, 1);
    check("whole again: relative moves", sent, "move 1 1");
    z.closer();
    z.off();
    check("off at once", part(z, 1920, 1080), "all");
    Zoom::use(nullptr);

    printf(failures ? "%d failed\n" : "all passed\n", failures);
    return failures ? 1 : 0;
}
