// moonzero-gs: turns the CardputerZero's keys into a keyboard or a mouse
// on the PC.
//
// The app's stream page is a raw-key page: it passes on each key's press,
// repeat and release, by Linux input code, with the character the key
// types (the SDK applies Shift and the Sym layer). So a held key stays held
// on the PC, as on a real keyboard, and a held button drags.
//
// Three modes, in turn with Fn+Space or Ctrl+Alt+M: the keyboard; the
// mouse, moved by keys; and the air mouse, moved by turning the device
// (gyro.hpp), with the mouse's keys for the buttons.
//
// Copyright (C) 2026 Tri Nguyen
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <cstdint>
#include <functional>
#include <map>
#include <set>

namespace mz {

// moonzero's own shortcuts, on any keyboard, in any mode. Their letter
// never reaches the PC.
enum class Shortcut {
    None,
    Mode,    // Ctrl+Alt+M: keyboard, mouse, air mouse
    Hdmi,    // Ctrl+Alt+N: the panel or HDMI
    ZoomIn,  // Ctrl+Alt+=: closer by a step
    ZoomOut, // Ctrl+Alt+-: back by a step, up to the whole screen
    Pan,     // Ctrl+Alt+V: the direction keys move the part in view, or stop that
    Screen,  // Ctrl+Alt+S: the next of the PC's screens
    Edges,   // Ctrl+Alt+E: the stream follows the mouse to the next screen, or not
    Stats,   // Ctrl+Alt+I: the stream's numbers over the picture, or not
    Quit,    // Ctrl+Alt+Shift+Q, as in Moonlight's other clients: end the stream
};

// The shortcut a key press makes with these modifiers (MODIFIER_*).
Shortcut shortcut_for(uint16_t code, uint8_t mods);

class Input {
public:
    enum class Mode { Keyboard, Mouse, Air };

    // air: whether there is an air mouse. hold: called with true while D
    // holds the air mouse's pointer still, and false when it lets go.
    explicit Input(Mode m, bool air = false, std::function<void(bool)> hold = {})
        : mode_(m == Mode::Air && !air ? Mode::Mouse : m), air_(air), hold_(std::move(hold)) {}

    // A shortcut's key goes no further: its release neither.
    Shortcut press(uint16_t code, uint32_t ch, int64_t now);
    void repeat(uint16_t code, uint32_t ch);
    void release(uint16_t code, int64_t now);
    // Lets go of every key and button the PC holds: before Help, on a mode
    // switch, and when the stream ends.
    void release_all();
    // Fn is held, on the device's own keyboard.
    bool fn_held() const { return fn_; }
    // While Fn stays held, the direction keys move the zoomed part. False
    // when Fn isn't down or nothing is zoomed.
    bool pan_while_fn();
    // A key from another keyboard, while the zoomed part is being moved.
    // True if it was for that: its release then comes to release().
    bool pan_press(uint16_t code, int64_t now);
    // Keyboard, mouse, air mouse (if there is one), keyboard.
    Mode toggle();
    // Nothing goes to the PC, from any Input or Zoom: keys only work
    // moonzero's own shortcuts.
    static void set_watch_only(bool on);
    Mode mode() const { return mode_; }
    const char *label() const {
        return mode_ == Mode::Keyboard ? "KEYBOARD" : mode_ == Mode::Mouse ? "MOUSE" : "AIR MOUSE";
    }

    // The pointer moves while a direction is held: when to call tick()
    // next, on the monotonic clock in ms, or -1 when nothing moves.
    int64_t next_tick() const;
    void tick(int64_t now);

    // The Windows virtual key for a Linux input code, 0 for none.
    static uint16_t vk_for_code(uint16_t code);
    // The virtual key and Shift for a character on a US keyboard.
    static bool vk_for_char(char32_t c, uint16_t &vk, bool &shift);

private:
    struct Held {
        uint16_t vk;
        bool synthetic_shift; // we pressed Shift for this key alone
    };

    void key_down(uint16_t code, uint32_t ch);
    void key_up(uint16_t code);
    bool pan_down(uint16_t code, int64_t now);
    void end_fn_pan();
    void stop_moving();
    void mouse_down(uint16_t code, int64_t now);
    void mouse_up(uint16_t code, int64_t now);
    uint8_t modifiers() const;
    bool shift_held() const;

    void set_hold(bool on);

    Mode mode_;
    bool air_;
    std::function<void(bool)> hold_;
    bool holding_ = false; // D holds the air mouse's pointer still
    std::set<uint16_t> shortcut_keys_; // pressed for a shortcut, until let go
    std::map<uint16_t, Held> held_;   // keys down on the PC, by our code
    std::map<uint16_t, int> buttons_; // mouse buttons down, by our code
    // Directions held, by code: -1 left/up, 1 right/down.
    std::map<uint16_t, std::pair<int, int>> dirs_;
    bool fast_ = false;
    bool fn_ = false;
    bool fn_pan_ = false; // panning ends as Fn comes up
    int64_t moving_since_ = 0;
    int64_t last_tick_ = 0;
};

} // namespace mz
