// A test of moonzero-gs's key handling, on a PC: feeds key presses and
// releases to Input and checks what would go to the PC.
//
//   tests/run-input-test.sh
//
// Copyright (C) 2026 Tri Nguyen
// SPDX-License-Identifier: GPL-3.0-or-later
#include "../src/gs/input.hpp"
#include "../src/gs/zoom.hpp"

#include <Limelight.h>

#include <cstdio>
#include <string>
#include <vector>

static std::vector<std::string> sent;

extern "C" {
int LiSendKeyboardEvent(short code, char action, char mods) {
    char b[64];
    snprintf(b, sizeof b, "%s %02X m%d", action == KEY_ACTION_DOWN ? "down" : "up", code & 0xff, mods);
    sent.push_back(b);
    return 0;
}
int LiSendUtf8TextEvent(const char *text, unsigned int len) {
    sent.push_back("text " + std::string(text, len));
    return 0;
}
int LiSendMouseMoveEvent(short dx, short dy) {
    sent.push_back("move " + std::to_string(dx) + " " + std::to_string(dy));
    return 0;
}
int LiSendMousePositionEvent(short x, short y, short, short) {
    sent.push_back("at " + std::to_string(x) + " " + std::to_string(y));
    return 0;
}
int LiSendMouseButtonEvent(char action, int button) {
    sent.push_back(std::string(action == BUTTON_ACTION_PRESS ? "press " : "release ") + std::to_string(button));
    return 0;
}
int LiSendScrollEvent(signed char clicks) {
    sent.push_back("scroll " + std::to_string(clicks));
    return 0;
}
}

static int failures = 0;
static void expect(const char *what, std::vector<std::string> want) {
    if (sent != want) {
        failures++;
        printf("FAIL %s\n  got:", what);
        for (auto &s : sent) printf(" [%s]", s.c_str());
        printf("\n  want:");
        for (auto &s : want) printf(" [%s]", s.c_str());
        printf("\n");
    } else {
        printf("ok   %s\n", what);
    }
    sent.clear();
}

int main() {
    using mz::Input;
    Input in(Input::Mode::Keyboard);
    // Shift held, then A: the PC sees Shift, then A held, as typed.
    in.press(42, 0, 0);
    in.press(30, 'A', 0);
    in.repeat(30, 'A');
    in.release(30, 0);
    in.release(42, 0);
    expect("Shift+A held, repeated and let go",
           {"down A0 m1", "down 41 m1", "down 41 m1", "up 41 m1", "up A0 m0"});
    // W held for a game: one press, then one release later.
    in.press(17, 'w', 0);
    in.release(17, 0);
    expect("W held", {"down 57 m0", "up 57 m0"});
    // The Sym layer's ';' comes on another code: send the ; key.
    in.press(79, ';', 0);
    in.release(79, 0);
    expect("Sym ; as the ; key", {"down BA m0", "up BA m0"});
    // A symbol needing Shift, without Shift held: Shift for that key alone.
    in.press(80, ':', 0);
    in.release(80, 0);
    expect("Sym : with its own Shift", {"down A0 m1", "down BA m1", "up BA m1", "up A0 m0"});
    // Ctrl+C
    in.press(29, 0, 0);
    in.press(46, 'c', 0);
    in.release(46, 0);
    in.release(29, 0);
    expect("Ctrl+C", {"down A2 m2", "down 43 m2", "up 43 m2", "up A2 m0"});
    // Esc (Fn+Esc on the device) and an arrow.
    in.press(1, 0, 0);
    in.release(1, 0);
    in.press(103, 0, 0);
    in.release(103, 0);
    expect("Esc and Up", {"down 1B m0", "up 1B m0", "down 26 m0", "up 26 m0"});
    // Fn (389) and Sym (383) send nothing.
    in.press(389, 0, 0);
    in.release(389, 0);
    expect("Fn alone", {});
    // Held keys come up when the app takes the screen back.
    in.press(42, 0, 0);
    in.press(17, 'W', 0);
    in.release_all();
    expect("release all", {"down A0 m1", "down 57 m1", "up 57 m1", "up A0 m0"});

    Input m(Input::Mode::Mouse);
    m.press(33, 'f', 1000); // F: up
    expect("F starts moving up", {"move 0 -2"});
    if (m.next_tick() != 1016) {
        failures++;
        printf("FAIL next tick %lld\n", static_cast<long long>(m.next_tick()));
    }
    m.tick(1016);
    m.tick(1500);
    m.release(33, 1510);
    if (m.next_tick() != -1) {
        failures++;
        printf("FAIL still ticking after release\n");
    }
    expect("held F moves faster", {"move 0 -2", "move 0 -40"});
    m.press(57, ' ', 0);
    m.press(46, 'c', 0);
    m.release(57, 0);
    m.release(46, 0);
    expect("Space held drags", {"press 1", "move 2 0", "release 1"});
    m.press(19, 'r', 0);
    m.repeat(19, 'r');
    m.release(19, 0);
    m.press(14, 0, 0);
    m.release(14, 0);
    expect("R scrolls, Bksp right-clicks", {"scroll 1", "scroll 1", "press 3", "release 3"});
    m.press(30, 'a', 0);
    m.release(30, 0);
    expect("letters do nothing in mouse mode", {});

    // Fn+Space: keyboard, mouse, air mouse, keyboard; no air mouse
    // without a gyro.
    auto modes = [](Input &in) {
        std::string s = in.label();
        for (int i = 0; i < 3; i++) s += std::string(" > ") + (in.toggle(), in.label());
        return s;
    };
    Input no_gyro(Input::Mode::Keyboard);
    std::string got = modes(no_gyro);
    if (got != "KEYBOARD > MOUSE > KEYBOARD > MOUSE") {
        failures++;
        printf("FAIL modes without a gyro: %s\n", got.c_str());
    } else {
        printf("ok   modes without a gyro\n");
    }
    std::vector<std::string> holds;
    Input air(Input::Mode::Keyboard, true, [&](bool h) { holds.push_back(h ? "hold" : "let go"); });
    got = modes(air);
    if (got != "KEYBOARD > MOUSE > AIR MOUSE > KEYBOARD") {
        failures++;
        printf("FAIL modes with a gyro: %s\n", got.c_str());
    } else {
        printf("ok   modes with a gyro\n");
    }
    Input asked(Input::Mode::Air);
    if (asked.mode() != Input::Mode::Mouse) {
        failures++;
        printf("FAIL starting in air mouse without a gyro\n");
    } else {
        printf("ok   starting in air mouse without a gyro is the mouse\n");
    }

    // In the air mouse, the keys are the mouse's, and D holds the pointer.
    Input a(Input::Mode::Air, true, [&](bool h) { holds.push_back(h ? "hold" : "let go"); });
    holds.clear();
    a.press(32, 'd', 0);
    a.repeat(32, 'd');
    a.press(57, ' ', 0);
    a.release(57, 0);
    a.release(32, 0);
    expect("air mouse: Space clicks", {"press 1", "release 1"});
    auto hold_check = [&](const char *what, std::vector<std::string> want) {
        if (holds != want) {
            failures++;
            printf("FAIL %s:", what);
            for (auto &h : holds) printf(" [%s]", h.c_str());
            printf("\n");
        } else {
            printf("ok   %s\n", what);
        }
        holds.clear();
    };
    hold_check("air mouse: D holds the pointer while held", {"hold", "let go"});
    a.press(32, 'd', 0);
    a.release_all();
    a.release(32, 0);
    hold_check("air mouse: Help lets go of D", {"hold", "let go"});
    a.press(103, 0, 0);
    a.release(103, 0);
    expect("air mouse: the arrows still move it", {"move 0 -2"});
    Input mm(Input::Mode::Mouse, true, [&](bool h) { holds.push_back(h ? "hold" : "let go"); });
    mm.press(32, 'd', 0);
    mm.release(32, 0);
    hold_check("mouse: D does nothing", {});
    expect("mouse: D sends nothing", {});

    // Ctrl+Alt+M, Ctrl+Alt+N and Ctrl+Alt+Shift+Q are moonzero's: the
    // letter never reaches the PC, its release neither.
    auto check_shortcut = [&](const char *what, mz::Shortcut got, mz::Shortcut want) {
        if (got != want) {
            failures++;
            printf("FAIL %s: shortcut %d, wanted %d\n", what, static_cast<int>(got), static_cast<int>(want));
        } else {
            printf("ok   %s\n", what);
        }
    };
    {
        Input k(Input::Mode::Keyboard);
        k.press(29, 0, 0); // Ctrl
        k.press(56, 0, 0); // Alt
        check_shortcut("Ctrl+Alt+M is the mode", k.press(50, 'm', 0), mz::Shortcut::Mode);
        k.repeat(50, 'm');
        k.release(50, 0);
        check_shortcut("Ctrl+Alt+N is HDMI", k.press(49, 'n', 0), mz::Shortcut::Hdmi);
        k.release(49, 0);
        k.release(56, 0);
        k.release(29, 0);
        expect("Ctrl+Alt+M and N: only Ctrl and Alt reach the PC",
               {"down A2 m2", "down A4 m6", "up A4 m2", "up A2 m0"});
        k.press(29, 0, 0);
        k.press(56, 0, 0);
        k.press(42, 0, 0); // Shift
        check_shortcut("Ctrl+Alt+Shift+Q ends the stream", k.press(16, 'Q', 0), mz::Shortcut::Quit);
        check_shortcut("Ctrl+Alt+Shift+M is no shortcut", k.press(50, 'M', 0), mz::Shortcut::None);
        k.release_all();
        sent.clear();
        check_shortcut("M alone types", k.press(50, 'm', 0), mz::Shortcut::None);
        k.release(50, 0);
        expect("M alone reaches the PC", {"down 4D m0", "up 4D m0"});
    }
    {
        // In the mouse modes Shift is speed, not sent: it still counts.
        Input m(Input::Mode::Mouse);
        m.press(29, 0, 0);
        m.press(56, 0, 0);
        check_shortcut("mouse mode: Ctrl+Alt+M", m.press(50, 'm', 0), mz::Shortcut::Mode);
        m.press(42, 0, 0);
        check_shortcut("mouse mode: Ctrl+Alt+Shift+Q", m.press(16, 'Q', 0), mz::Shortcut::Quit);
        m.release_all();
        sent.clear();
    }

    {
        // Moving the zoomed part, in keyboard mode.
        mz::Zoom z(1920, 1080, 320, 170);
        mz::Zoom::use(&z);
        Input k(Input::Mode::Keyboard);
        k.press(29, 0, 0);
        k.press(56, 0, 0);
        check_shortcut("Ctrl+Alt+V moves the part", k.press(47, 'v', 0), mz::Shortcut::Pan);
        check_shortcut("Ctrl+Alt+S is the next screen", k.press(31, 's', 0), mz::Shortcut::Screen);
        check_shortcut("Ctrl+Alt+I shows the numbers", k.press(23, 'i', 0), mz::Shortcut::Stats);
        check_shortcut("Ctrl+Alt+E follows the mouse", k.press(18, 'e', 0), mz::Shortcut::Edges);
        k.release_all();
        z.closer();
        z.toggle_pan();
        sent.clear();
        mz::Rect a, b;
        z.view(1920, 1080, a);
        k.press(46, 'c', 0); // C: right
        k.repeat(46, 'c');
        k.tick(200);
        k.release(46, 200);
        z.view(1920, 1080, b);
        expect("panning: C stays off the PC", {});
        check_shortcut("panning: C moves the view right", b.x > a.x && b.y == a.y ? mz::Shortcut::Pan : mz::Shortcut::None, mz::Shortcut::Pan);
        k.press(28, 0, 300);
        k.release(28, 300);
        expect("Enter ends it, off the PC", {});
        k.press(46, 'c', 400);
        k.release(46, 400);
        expect("then C types", {"down 43 m0", "up 43 m0"});
        z.toggle_pan();
        k.press(30, 'a', 500);
        k.release(30, 500);
        expect("another key ends it and types", {"down 41 m0", "up 41 m0"});
        // Fn (389) kept held after Fn+T: its arrows move the part.
        z.off();
        auto pans = [] { return mz::Zoom::panning() ? mz::Shortcut::Pan : mz::Shortcut::None; };
        k.press(389, 0, 600);
        check_shortcut("Fn, nothing zoomed: no panning", k.pan_while_fn() ? mz::Shortcut::Pan : mz::Shortcut::None, mz::Shortcut::None);
        k.press(103, 0, 610);
        k.release(103, 620);
        expect("so Fn+F is Up on the PC", {"down 26 m0", "up 26 m0"});
        z.closer();
        k.pan_while_fn();
        sent.clear();
        z.view(1920, 1080, a);
        k.press(103, 0, 700); // Fn+F: up
        k.tick(800);
        z.view(1920, 1080, b);
        check_shortcut("Fn held after a zoom: Fn+F moves the view up", b.y < a.y && b.x == a.x ? mz::Shortcut::Pan : mz::Shortcut::None, mz::Shortcut::Pan);
        k.release(389, 810); // Fn first, F still down
        check_shortcut("Fn up ends it", pans(), mz::Shortcut::None);
        sent.clear();
        k.tick(900);
        k.release(103, 910);
        expect("and F still held does nothing", {});
        k.press(46, 'c', 920);
        k.release(46, 930);
        expect("the keys type again", {"down 43 m0", "up 43 m0"});
        k.press(389, 0, 940);
        k.press(103, 0, 950);
        k.release(103, 960);
        k.release(389, 970);
        expect("a new Fn+F is Up again, zoomed too", {"down 26 m0", "up 26 m0"});
        Input p(Input::Mode::Mouse);
        p.press(389, 0, 1000);
        p.pan_while_fn();
        sent.clear();
        p.press(106, 0, 1010);
        p.release(106, 1020);
        expect("mouse mode: Fn held moves the view only", {});
        p.release(389, 1030);
        p.press(389, 0, 1040);
        p.press(28, 0, 1050);
        p.release(28, 1060);
        p.release(389, 1070);
        expect("then Enter clicks again", {"press 1", "release 1"});
        z.toggle_pan();
        k.press(389, 0, 1100);
        k.release(389, 1110);
        check_shortcut("Fn alone doesn't end panning without it", pans(), mz::Shortcut::Pan);
        z.toggle_pan();
        check_shortcut("and it has ended", mz::Zoom::panning() ? mz::Shortcut::Pan : mz::Shortcut::None, mz::Shortcut::None);
        // Shift is speed while the part moves, and still Shift.
        z.closer();
        z.toggle_pan();
        sent.clear();
        k.press(42, 0, 1120);
        k.press(30, 'A', 1130);
        k.release(30, 1140);
        k.release(42, 1150);
        expect("Shift held while panning, then A: Shift+A", {"down A0 m1", "down 41 m1", "up 41 m1", "up A0 m0"});
        // The air mouse is still only while the part moves.
        bool frozen = false;
        z.off();
        Input air(Input::Mode::Air, true, [&](bool on) { frozen = on; });
        auto is = [&] { return frozen ? mz::Shortcut::Pan : mz::Shortcut::None; };
        air.press(389, 0, 1200);
        z.closer();
        air.pan_while_fn();
        check_shortcut("panning holds the air mouse still", is(), mz::Shortcut::Pan);
        z.back();
        air.pan_while_fn();
        check_shortcut("zoomed out with Fn held, it moves again", is(), mz::Shortcut::None);
        air.release(389, 1210);
        air.press(389, 0, 1220);
        air.toggle();
        z.closer();
        check_shortcut("Fn+Space then Fn+T, Fn never let go: pans", air.pan_while_fn() ? mz::Shortcut::Pan : mz::Shortcut::None, mz::Shortcut::Pan);
        air.release(389, 1230);
        check_shortcut("and Fn up ends that", pans(), mz::Shortcut::None);
        mz::Zoom::use(nullptr);
    }

    {
        // Watch only: moonzero's shortcuts work and nothing else leaves.
        Input::set_watch_only(true);
        mz::Zoom z(1920, 1080, 320, 170);
        mz::Zoom::use(&z);
        Input k(Input::Mode::Keyboard), m(Input::Mode::Mouse);
        sent.clear();
        k.press(30, 'a', 0);
        k.release(30, 10);
        k.press(40, 0xe9, 20);
        k.release(40, 30);
        m.press(28, 0, 40);
        m.release(28, 50);
        m.press(19, 'r', 60);
        m.release(19, 70);
        m.press(106, 0, 80);
        m.release(106, 90);
        z.set_edges(true);
        mz::Zoom::move_pointer(5, 5);
        k.press(29, 0, 100);
        k.press(56, 0, 110);
        check_shortcut("watch only: the shortcuts still work", k.press(31, 's', 120), mz::Shortcut::Screen);
        expect("watch only: nothing goes to the PC", {});
        mz::Zoom::use(nullptr);
        Input::set_watch_only(false);
    }

    printf(failures ? "%d failed\n" : "all passed\n", failures);
    return failures ? 1 : 0;
}
