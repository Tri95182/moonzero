// A test of moonzero-gs's key handling, on a PC: feeds key presses and
// releases to Input and checks what would go to the PC.
//
//   tests/run-input-test.sh
//
// Copyright (C) 2026 Tri Nguyen
// SPDX-License-Identifier: GPL-3.0-or-later
#include "../src/gs/input.hpp"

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
    printf(failures ? "%d failed\n" : "all passed\n", failures);
    return failures ? 1 : 0;
}
