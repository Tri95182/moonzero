// moonzero-gs: turns the CardputerZero's keys into a keyboard or a mouse
// on the PC.
//
// The app's stream page is a raw-key page: it passes on each key's press,
// repeat and release, by Linux input code, with the character the key
// types (the SDK applies Shift and the Sym layer). So a held key stays held
// on the PC, as on a real keyboard, and a held button drags.
//
// Copyright (C) 2026 Tri Nguyen
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <cstdint>
#include <map>

namespace mz {

class Input {
public:
    enum class Mode { Keyboard, Mouse };

    explicit Input(Mode m) : mode_(m) {}

    void press(uint16_t code, uint32_t ch, int64_t now);
    void repeat(uint16_t code, uint32_t ch);
    void release(uint16_t code, int64_t now);
    // Lets go of every key and button the PC holds: before Help, on a mode
    // switch, and when the stream ends.
    void release_all();
    Mode toggle();
    Mode mode() const { return mode_; }
    const char *label() const { return mode_ == Mode::Keyboard ? "KEYBOARD" : "MOUSE"; }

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
    void mouse_down(uint16_t code, int64_t now);
    void mouse_up(uint16_t code, int64_t now);
    uint8_t modifiers() const;
    bool shift_held() const;

    Mode mode_;
    std::map<uint16_t, Held> held_;   // keys down on the PC, by our code
    std::map<uint16_t, int> buttons_; // mouse buttons down, by our code
    // Directions held, by code: -1 left/up, 1 right/down.
    std::map<uint16_t, std::pair<int, int>> dirs_;
    bool fast_ = false;
    int64_t moving_since_ = 0;
    int64_t last_tick_ = 0;
};

} // namespace mz
