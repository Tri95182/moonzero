// Copyright (C) 2026 Tri Nguyen
// SPDX-License-Identifier: GPL-3.0-or-later
#include "input.hpp"

#include "util.hpp"
#include "zoom.hpp"

#include <Limelight.h>

#include <algorithm>
#include <atomic>
#include <string>

namespace mz {

namespace {

// Linux input codes (linux/input-event-codes.h) this file names.
enum : uint16_t {
    K_ESC = 1,
    K_MINUS = 12,
    // What the CardputerZero's Fn and Sym send: KEY_DVD and KEY_CD.
    K_FN = 389,
    K_SYM = 383,
    K_EQUAL = 13,
    K_BACKSPACE = 14,
    K_TAB = 15,
    K_P = 25,
    K_LEFTBRACE = 26,
    K_RIGHTBRACE = 27,
    K_ENTER = 28,
    K_LEFTCTRL = 29,
    K_R = 19,
    K_D = 32,
    K_F = 33,
    K_SEMICOLON = 39,
    K_APOSTROPHE = 40,
    K_GRAVE = 41,
    K_LEFTSHIFT = 42,
    K_BACKSLASH = 43,
    K_Z = 44,
    K_X = 45,
    K_C = 46,
    K_V = 47,
    K_COMMA = 51,
    K_DOT = 52,
    K_SLASH = 53,
    K_RIGHTSHIFT = 54,
    K_LEFTALT = 56,
    K_SPACE = 57,
    K_RIGHTCTRL = 97,
    K_RIGHTALT = 100,
    K_UP = 103,
    K_LEFT = 105,
    K_RIGHT = 106,
    K_DOWN = 108,
    K_LEFTMETA = 125,
    K_RIGHTMETA = 126,
};

// Windows virtual keys, which GameStream speaks.
enum : uint16_t {
    VK_BACK = 0x08,
    VK_TAB = 0x09,
    VK_RETURN = 0x0D,
    VK_PAUSE = 0x13,
    VK_CAPITAL = 0x14,
    VK_ESCAPE = 0x1B,
    VK_SPACE = 0x20,
    VK_PRIOR = 0x21,
    VK_NEXT = 0x22,
    VK_END = 0x23,
    VK_HOME = 0x24,
    VK_LEFT = 0x25,
    VK_UP = 0x26,
    VK_RIGHT = 0x27,
    VK_DOWN = 0x28,
    VK_SNAPSHOT = 0x2C,
    VK_INSERT = 0x2D,
    VK_DELETE = 0x2E,
    VK_LWIN = 0x5B,
    VK_RWIN = 0x5C,
    VK_APPS = 0x5D,
    VK_NUMPAD0 = 0x60,
    VK_MULTIPLY = 0x6A,
    VK_ADD = 0x6B,
    VK_SUBTRACT = 0x6D,
    VK_DECIMAL = 0x6E,
    VK_DIVIDE = 0x6F,
    VK_F1 = 0x70,
    VK_NUMLOCK = 0x90,
    VK_SCROLL = 0x91,
    VK_LSHIFT = 0xA0,
    VK_RSHIFT = 0xA1,
    VK_LCONTROL = 0xA2,
    VK_RCONTROL = 0xA3,
    VK_LMENU = 0xA4,
    VK_RMENU = 0xA5,
    VK_VOLUME_MUTE = 0xAD,
    VK_VOLUME_DOWN = 0xAE,
    VK_VOLUME_UP = 0xAF,
    VK_MEDIA_NEXT = 0xB0,
    VK_MEDIA_PREV = 0xB1,
    VK_MEDIA_STOP = 0xB2,
    VK_MEDIA_PLAY = 0xB3,
    VK_OEM_1 = 0xBA,      // ; :
    VK_OEM_PLUS = 0xBB,   // = +
    VK_OEM_COMMA = 0xBC,  // , <
    VK_OEM_MINUS = 0xBD,  // - _
    VK_OEM_PERIOD = 0xBE, // . >
    VK_OEM_2 = 0xBF,      // / ?
    VK_OEM_3 = 0xC0,      // ` ~
    VK_OEM_4 = 0xDB,      // [ {
    VK_OEM_5 = 0xDC,      // \ |
    VK_OEM_6 = 0xDD,      // ] }
    VK_OEM_7 = 0xDE,      // ' "
};

std::atomic<bool> g_watch_only{false};

void send_button(char action, int button) {
    if (!g_watch_only) LiSendMouseButtonEvent(action, button);
}
void send_scroll(signed char clicks) {
    if (!g_watch_only) LiSendScrollEvent(clicks);
}
void send_text(const char *s, unsigned n) {
    if (!g_watch_only) LiSendUtf8TextEvent(s, n);
}

// Moonlight clients mark virtual keys with the high bit.
void send_key(uint16_t vk, bool down, uint8_t mods) {
    if (g_watch_only) return;
    LiSendKeyboardEvent(static_cast<short>(0x8000 | vk), down ? KEY_ACTION_DOWN : KEY_ACTION_UP,
                        static_cast<char>(mods));
}

// Keys whose US-layout virtual key types what the key shows: for these the
// code says it all, with the PC's Shift held as ours is.
bool plain_key(uint16_t code) {
    return (code >= 2 && code <= 13) || (code >= 16 && code <= 27) || (code >= 30 && code <= 41) ||
           (code >= 43 && code <= 53) || code == K_SPACE;
}

uint8_t modifier_of(uint16_t code) {
    switch (code) {
    case K_LEFTSHIFT:
    case K_RIGHTSHIFT: return MODIFIER_SHIFT;
    case K_LEFTCTRL:
    case K_RIGHTCTRL: return MODIFIER_CTRL;
    case K_LEFTALT:
    case K_RIGHTALT: return MODIFIER_ALT;
    case K_LEFTMETA:
    case K_RIGHTMETA: return MODIFIER_META;
    default: return 0;
    }
}

std::string utf8(char32_t c) {
    std::string s;
    if (c < 0x80) {
        s.push_back(static_cast<char>(c));
    } else if (c < 0x800) {
        s.push_back(static_cast<char>(0xC0 | (c >> 6)));
        s.push_back(static_cast<char>(0x80 | (c & 0x3F)));
    } else if (c < 0x10000) {
        s.push_back(static_cast<char>(0xE0 | (c >> 12)));
        s.push_back(static_cast<char>(0x80 | ((c >> 6) & 0x3F)));
        s.push_back(static_cast<char>(0x80 | (c & 0x3F)));
    } else {
        s.push_back(static_cast<char>(0xF0 | (c >> 18)));
        s.push_back(static_cast<char>(0x80 | ((c >> 12) & 0x3F)));
        s.push_back(static_cast<char>(0x80 | ((c >> 6) & 0x3F)));
        s.push_back(static_cast<char>(0x80 | (c & 0x3F)));
    }
    return s;
}

// The pointer's speed in pixels a tick: from a careful start up to a
// sweep across the screen, over about 0.7 s of holding.
constexpr int kTickMs = 16;
int speed(int64_t held_ms, bool fast) {
    int s = 2 + static_cast<int>(std::min<int64_t>(held_ms, 700) / 60);
    return fast ? s * 3 : s;
}

} // namespace

Shortcut shortcut_for(uint16_t code, uint8_t mods) {
    constexpr uint16_t kQ = 16, kE = 18, kI = 23, kS = 31, kN = 49, kM = 50;
    if ((mods & (MODIFIER_CTRL | MODIFIER_ALT)) != (MODIFIER_CTRL | MODIFIER_ALT)) return Shortcut::None;
    bool shift = mods & MODIFIER_SHIFT;
    if (code == kQ && shift) return Shortcut::Quit;
    if (code == kM && !shift) return Shortcut::Mode;
    if (code == kN && !shift) return Shortcut::Hdmi;
    if (code == K_EQUAL && !shift) return Shortcut::ZoomIn;
    if (code == K_MINUS && !shift) return Shortcut::ZoomOut;
    if (code == K_V && !shift) return Shortcut::Pan;
    if (code == kS && !shift) return Shortcut::Screen;
    if (code == kE && !shift) return Shortcut::Edges;
    if (code == kI && !shift) return Shortcut::Stats;
    return Shortcut::None;
}

void Input::set_watch_only(bool on) {
    g_watch_only = on;
    Zoom::set_watch_only(on);
}

uint16_t Input::vk_for_code(uint16_t code) {
    // Letters, by their place on the keyboard: Q W E R T Y U I O P,
    // A S D F G H J K L, Z X C V B N M.
    static const char rows[] = "QWERTYUIOP\0\0\0\0ASDFGHJKL\0\0\0\0\0ZXCVBNM";
    if (code >= 16 && code <= 50) {
        char c = rows[code - 16];
        if (c) return static_cast<uint16_t>(c);
    }
    if (code >= 2 && code <= 10) return static_cast<uint16_t>('1' + (code - 2)); // 1-9
    if (code >= 59 && code <= 68) return static_cast<uint16_t>(VK_F1 + (code - 59)); // F1-F10
    switch (code) {
    case K_ESC: return VK_ESCAPE;
    case 11: return '0';
    case K_MINUS: return VK_OEM_MINUS;
    case K_EQUAL: return VK_OEM_PLUS;
    case K_BACKSPACE: return VK_BACK;
    case K_TAB: return VK_TAB;
    case K_LEFTBRACE: return VK_OEM_4;
    case K_RIGHTBRACE: return VK_OEM_6;
    case K_ENTER: return VK_RETURN;
    case K_LEFTCTRL: return VK_LCONTROL;
    case K_SEMICOLON: return VK_OEM_1;
    case K_APOSTROPHE: return VK_OEM_7;
    case K_GRAVE: return VK_OEM_3;
    case K_LEFTSHIFT: return VK_LSHIFT;
    case K_BACKSLASH: return VK_OEM_5;
    case K_COMMA: return VK_OEM_COMMA;
    case K_DOT: return VK_OEM_PERIOD;
    case K_SLASH: return VK_OEM_2;
    case K_RIGHTSHIFT: return VK_RSHIFT;
    case 55: return VK_MULTIPLY;
    case K_LEFTALT: return VK_LMENU;
    case K_SPACE: return VK_SPACE;
    case 58: return VK_CAPITAL;
    case 69: return VK_NUMLOCK;
    case 70: return VK_SCROLL;
    case 71: return VK_NUMPAD0 + 7;
    case 72: return VK_NUMPAD0 + 8;
    case 73: return VK_NUMPAD0 + 9;
    case 74: return VK_SUBTRACT;
    case 75: return VK_NUMPAD0 + 4;
    case 76: return VK_NUMPAD0 + 5;
    case 77: return VK_NUMPAD0 + 6;
    case 78: return VK_ADD;
    case 79: return VK_NUMPAD0 + 1;
    case 80: return VK_NUMPAD0 + 2;
    case 81: return VK_NUMPAD0 + 3;
    case 82: return VK_NUMPAD0;
    case 83: return VK_DECIMAL;
    case 87: return VK_F1 + 10; // F11
    case 88: return VK_F1 + 11; // F12
    case 96: return VK_RETURN;  // keypad Enter
    case K_RIGHTCTRL: return VK_RCONTROL;
    case 98: return VK_DIVIDE;
    case 99: return VK_SNAPSHOT; // SysRq, Print Screen
    case K_RIGHTALT: return VK_RMENU;
    case 102: return VK_HOME;
    case K_UP: return VK_UP;
    case 104: return VK_PRIOR;
    case K_LEFT: return VK_LEFT;
    case K_RIGHT: return VK_RIGHT;
    case 107: return VK_END;
    case K_DOWN: return VK_DOWN;
    case 109: return VK_NEXT;
    case 110: return VK_INSERT;
    case 111: return VK_DELETE;
    case 113: return VK_VOLUME_MUTE;
    case 114: return VK_VOLUME_DOWN;
    case 115: return VK_VOLUME_UP;
    case 119: return VK_PAUSE;
    case K_LEFTMETA: return VK_LWIN;
    case K_RIGHTMETA: return VK_RWIN;
    case 127: return VK_APPS;
    case 163: return VK_MEDIA_NEXT;
    case 164: return VK_MEDIA_PLAY;
    case 165: return VK_MEDIA_PREV;
    case 166: return VK_MEDIA_STOP;
    default: return 0; // Fn, Sym and the like: nothing on a PC
    }
}

bool Input::vk_for_char(char32_t c, uint16_t &vk, bool &shift) {
    shift = false;
    if (c >= 'a' && c <= 'z') {
        vk = static_cast<uint16_t>('A' + (c - 'a'));
        return true;
    }
    if (c >= 'A' && c <= 'Z') {
        vk = static_cast<uint16_t>(c);
        shift = true;
        return true;
    }
    if (c >= '0' && c <= '9') {
        vk = static_cast<uint16_t>(c);
        return true;
    }
    struct M {
        char32_t c;
        uint16_t vk;
        bool shift;
    };
    static const M map[] = {
        {' ', VK_SPACE, false},     {'-', VK_OEM_MINUS, false},  {'_', VK_OEM_MINUS, true},
        {'=', VK_OEM_PLUS, false},  {'+', VK_OEM_PLUS, true},    {'[', VK_OEM_4, false},
        {'{', VK_OEM_4, true},      {']', VK_OEM_6, false},      {'}', VK_OEM_6, true},
        {'\\', VK_OEM_5, false},    {'|', VK_OEM_5, true},       {';', VK_OEM_1, false},
        {':', VK_OEM_1, true},      {'\'', VK_OEM_7, false},     {'"', VK_OEM_7, true},
        {',', VK_OEM_COMMA, false}, {'<', VK_OEM_COMMA, true},   {'.', VK_OEM_PERIOD, false},
        {'>', VK_OEM_PERIOD, true}, {'/', VK_OEM_2, false},      {'?', VK_OEM_2, true},
        {'`', VK_OEM_3, false},     {'~', VK_OEM_3, true},       {'!', '1', true},
        {'@', '2', true},           {'#', '3', true},            {'$', '4', true},
        {'%', '5', true},           {'^', '6', true},            {'&', '7', true},
        {'*', '8', true},           {'(', '9', true},            {')', '0', true},
    };
    for (const auto &m : map)
        if (m.c == c) {
            vk = m.vk;
            shift = m.shift;
            return true;
        }
    return false;
}

uint8_t Input::modifiers() const {
    uint8_t m = 0;
    for (const auto &h : held_) m |= modifier_of(h.first);
    return m;
}

bool Input::shift_held() const {
    return held_.count(K_LEFTSHIFT) || held_.count(K_RIGHTSHIFT);
}

void Input::key_down(uint16_t code, uint32_t ch) {
    if (held_.count(code)) return; // already down: a lost release
    uint16_t vk = vk_for_code(code);
    bool synthetic = false;
    // A key that isn't a plain key of a US keyboard, typing a character
    // (the Sym layer's symbols): send the key that types that character,
    // with Shift if it needs it.
    if (ch >= 0x20 && ch < 0x7f && !plain_key(code)) {
        uint16_t cvk;
        bool needs_shift;
        if (vk_for_char(static_cast<char32_t>(ch), cvk, needs_shift)) {
            vk = cvk;
            synthetic = needs_shift && !shift_held();
        }
    }
    if (!vk) {
        // Not on a US keyboard at all: type it as text.
        if (ch >= 0x80 && ch < 0x110000) {
            std::string s = utf8(static_cast<char32_t>(ch));
            send_text(s.c_str(), static_cast<unsigned>(s.size()));
        }
        return;
    }
    uint8_t mods = modifiers() | modifier_of(code);
    if (synthetic) {
        mods |= MODIFIER_SHIFT;
        send_key(VK_LSHIFT, true, mods);
    }
    send_key(vk, true, mods);
    held_[code] = Held{vk, synthetic};
}

void Input::key_up(uint16_t code) {
    auto it = held_.find(code);
    if (it == held_.end()) return;
    Held h = it->second;
    held_.erase(it);
    uint8_t mods = modifiers();
    send_key(h.vk, false, h.synthetic_shift ? static_cast<uint8_t>(mods | MODIFIER_SHIFT) : mods);
    if (h.synthetic_shift) send_key(VK_LSHIFT, false, mods);
}

bool Input::pan_while_fn() {
    bool was = fn_pan_;
    fn_pan_ = fn_ && Zoom::begin_pan();
    // Tilting doesn't move it too; zoomed out again, it's the pointer's.
    if (fn_pan_ || was) set_hold(fn_pan_);
    return fn_pan_;
}

// A direction still held as panning ends doesn't go on to move the pointer.
// Shift, if held, is still the mouse modes' speed.
void Input::stop_moving() {
    dirs_.clear();
    if (mode_ == Mode::Keyboard) fast_ = false;
}

void Input::end_fn_pan() {
    if (!fn_pan_) return;
    fn_pan_ = false;
    stop_moving();
    set_hold(false);
    Zoom::end_pan();
}

bool Input::pan_press(uint16_t code, int64_t now) { return Zoom::panning() && pan_down(code, now); }

// While the zoomed part is being moved, in any mode: the direction keys
// move it, faster with Shift, Enter and Space end that, and any other key ends it and
// goes on to the PC. True if the key stops here.
bool Input::pan_down(uint16_t code, int64_t now) {
    switch (code) {
    case K_F:
    case K_UP:
    case K_X:
    case K_DOWN:
    case K_Z:
    case K_LEFT:
    case K_C:
    case K_RIGHT: mouse_down(code, now); return true;
    // Speed, and still Shift on the PC: the key that ends this may need it.
    case K_LEFTSHIFT:
    case K_RIGHTSHIFT: fast_ = true; return false;
    case K_ENTER:
    case K_SPACE: shortcut_keys_.insert(code); break;
    default:
        if (modifier_of(code) || code == K_SYM) return false; // a shortcut may follow
    }
    end_fn_pan();
    stop_moving();
    Zoom::end_pan();
    return code == K_ENTER || code == K_SPACE;
}

void Input::mouse_down(uint16_t code, int64_t now) {
    int dx = 0, dy = 0, button = 0;
    switch (code) {
    case K_F:
    case K_UP: dy = -1; break;
    case K_X:
    case K_DOWN: dy = 1; break;
    case K_Z:
    case K_LEFT: dx = -1; break;
    case K_C:
    case K_RIGHT: dx = 1; break;
    case K_SPACE:
    case K_ENTER: button = BUTTON_LEFT; break;
    case K_BACKSPACE: button = BUTTON_RIGHT; break;
    case K_P: button = BUTTON_MIDDLE; break;
    case K_D:
        // The air mouse's lift: the pointer stays while D is held.
        if (mode_ == Mode::Air) set_hold(true);
        return;
    case K_R: send_scroll(1); return;
    case K_V: send_scroll(-1); return;
    case K_LEFTSHIFT:
    case K_RIGHTSHIFT: fast_ = true; return;
    default:
        // Ctrl and Alt still reach the PC, for Ctrl+click and the like;
        // Tab, Esc and the F keys too. Letters and digits don't.
        if (modifier_of(code) || !plain_key(code)) key_down(code, 0);
        return;
    }
    if (button) {
        if (buttons_.count(code)) return;
        send_button(BUTTON_ACTION_PRESS, button);
        buttons_[code] = button;
        return;
    }
    bool was_moving = !dirs_.empty();
    dirs_[code] = {dx, dy};
    if (!was_moving) {
        moving_since_ = now;
        last_tick_ = now;
        Zoom::move_pointer(dx * speed(0, fast_), dy * speed(0, fast_));
    }
}

void Input::mouse_up(uint16_t code, int64_t now) {
    (void)now;
    if (code == K_LEFTSHIFT || code == K_RIGHTSHIFT) {
        fast_ = false;
        return;
    }
    if (code == K_D) {
        set_hold(false);
        return;
    }
    auto b = buttons_.find(code);
    if (b != buttons_.end()) {
        send_button(BUTTON_ACTION_RELEASE, b->second);
        buttons_.erase(b);
        return;
    }
    if (dirs_.erase(code)) return;
    key_up(code);
}

void Input::set_hold(bool on) {
    if (holding_ == on) return;
    holding_ = on;
    if (hold_) hold_(on);
}

Shortcut Input::press(uint16_t code, uint32_t ch, int64_t now) {
    if (code == K_FN) {
        fn_ = true;
        return Shortcut::None;
    }
    // Mouse modes keep Shift for speed, off the PC: it still counts here.
    uint8_t mods = modifiers() | (fast_ ? MODIFIER_SHIFT : 0);
    Shortcut s = shortcut_for(code, mods);
    if (s != Shortcut::None) {
        shortcut_keys_.insert(code);
        return s;
    }
    shortcut_keys_.erase(code); // its release was lost
    if (pan_press(code, now)) return Shortcut::None;
    if (mode_ != Mode::Keyboard) mouse_down(code, now);
    else key_down(code, ch);
    return Shortcut::None;
}

void Input::repeat(uint16_t code, uint32_t ch) {
    (void)ch;
    if (shortcut_keys_.count(code)) return;
    if (mode_ != Mode::Keyboard) {
        // Scrolling goes on while held; movement has its own ticks.
        if (code == K_R) send_scroll(1);
        if (code == K_V) send_scroll(-1);
        return;
    }
    // A held key repeats on the PC as a real keyboard's does.
    auto it = held_.find(code);
    if (it == held_.end()) return;
    uint8_t mods = modifiers();
    if (it->second.synthetic_shift) mods |= MODIFIER_SHIFT;
    send_key(it->second.vk, true, mods);
}

void Input::release(uint16_t code, int64_t now) {
    if (code == K_FN) {
        fn_ = false;
        end_fn_pan();
        return;
    }
    if (shortcut_keys_.erase(code)) return;
    // Directions and speed are there in keyboard mode only from panning.
    if (mode_ == Mode::Keyboard && modifier_of(code) == MODIFIER_SHIFT) fast_ = false;
    if (mode_ != Mode::Keyboard || dirs_.count(code)) mouse_up(code, now);
    else key_up(code);
}

void Input::release_all() {
    fn_ = false;
    end_fn_pan();
    // Plain keys first, then the modifiers, as fingers would lift.
    for (int pass = 0; pass < 2; pass++) {
        for (auto it = held_.begin(); it != held_.end();) {
            bool mod = modifier_of(it->first) != 0;
            if ((pass == 0) == mod) {
                ++it;
                continue;
            }
            uint16_t code = it->first;
            ++it;
            key_up(code);
        }
    }
    for (const auto &b : buttons_) send_button(BUTTON_ACTION_RELEASE, b.second);
    buttons_.clear();
    dirs_.clear();
    fast_ = false;
    set_hold(false);
    shortcut_keys_.clear(); // their releases go to what covers the stream
}

Input::Mode Input::toggle() {
    bool fn = fn_;
    release_all();
    fn_ = fn; // still held from Fn+Space: Fn+T may follow
    switch (mode_) {
    case Mode::Keyboard: mode_ = Mode::Mouse; break;
    case Mode::Mouse: mode_ = air_ ? Mode::Air : Mode::Keyboard; break;
    case Mode::Air: mode_ = Mode::Keyboard; break;
    }
    return mode_;
}

int64_t Input::next_tick() const { return dirs_.empty() ? -1 : last_tick_ + kTickMs; }

void Input::tick(int64_t now) {
    if (dirs_.empty() || now < last_tick_ + kTickMs) return;
    if (mode_ == Mode::Keyboard && !Zoom::panning()) { // it ended with the key held
        stop_moving();
        return;
    }
    int dx = 0, dy = 0;
    for (const auto &d : dirs_) {
        dx += d.second.first;
        dy += d.second.second;
    }
    dx = std::clamp(dx, -1, 1);
    dy = std::clamp(dy, -1, 1);
    // Catch up on ticks a slow loop missed, without a jump.
    int64_t ticks = std::min<int64_t>((now - last_tick_) / kTickMs, 4);
    int s = speed(now - moving_since_, fast_) * static_cast<int>(ticks);
    if (dx || dy) Zoom::move_pointer(dx * s, dy * s);
    last_tick_ += ticks * kTickMs;
}

} // namespace mz
