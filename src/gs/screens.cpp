// Copyright (C) 2026 Tri Nguyen
// SPDX-License-Identifier: GPL-3.0-or-later
#include "screens.hpp"

#include <Limelight.h>

#include <algorithm>

namespace mz {

Screens::Screens(int count, bool first_right) : count_(std::clamp(count, 1, 12)), first_right_(first_right) {}

bool Screens::next() {
    if (count_ < 2) return false;
    for (int pass = 0; pass < 2; pass++) {
        for (int i = 1; i < count_; i++) {
            int n = (now_ + i) % count_;
            if (bad_.count(n)) continue;
            show(n);
            return true;
        }
        bad_.clear();
    }
    return false;
}

bool Screens::beside(int dir) {
    int n = now_ + (first_right_ ? -dir : dir);
    if (n < 0 || n >= count_ || bad_.count(n)) return false;
    show(n);
    return true;
}

void Screens::give_up() {
    bad_.insert(now_);
    bad_.erase(before_);
    show(before_);
}

void Screens::show(int n) {
    before_ = now_;
    now_ = n;
    auto key = [](int vk, bool down, int mods) {
        LiSendKeyboardEvent(static_cast<short>(0x8000 | vk), down ? KEY_ACTION_DOWN : KEY_ACTION_UP,
                            static_cast<char>(mods));
    };
    // Left Ctrl, Alt and Shift, which Sunshine watches for, then the F key,
    // which it keeps from the PC.
    constexpr int kCtrl = 0xA2, kAlt = 0xA4, kShift = 0xA0, kF1 = 0x70;
    constexpr int kAll = MODIFIER_CTRL | MODIFIER_ALT | MODIFIER_SHIFT;
    key(kCtrl, true, MODIFIER_CTRL);
    key(kAlt, true, MODIFIER_CTRL | MODIFIER_ALT);
    key(kShift, true, kAll);
    key(kF1 + n, true, kAll);
    key(kF1 + n, false, kAll);
    key(kShift, false, MODIFIER_CTRL | MODIFIER_ALT);
    key(kAlt, false, MODIFIER_CTRL);
    key(kCtrl, false, 0);
}

} // namespace mz
