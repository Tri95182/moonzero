// moonzero-gs: which of the PC's screens the stream shows.
//
// Sunshine takes Ctrl+Alt+Shift+F1 to F12 for itself: the stream goes to
// that screen of its list, the first at the start, and to the last one for
// a number past the end. It never says how many there are, where they
// stand or which one shows, so the count and the order are the user's.
//
// Copyright (C) 2026 Tri Nguyen
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <set>
#include <string>

namespace mz {

class Screens {
public:
    // How many, 1 to 12, and whether the first is the rightmost one.
    explicit Screens(int count, bool first_right = false);

    // To the next one, after the last the first, past those that gave no
    // picture; once none is left, they get another try. False with only one.
    bool next();
    // To the one beside this: -1 on the left, 1 on the right. False when
    // there is none.
    bool beside(int dir);
    // This one gives no picture: back to the one before, and next() and
    // beside() leave it out.
    void give_up();
    int count() const { return count_; }
    // "SCREEN 2".
    std::string label() const { return "SCREEN " + std::to_string(now_ + 1); }

private:
    void show(int n);

    const int count_;
    const bool first_right_;
    int now_ = 0, before_ = 0;
    std::set<int> bad_;
};

} // namespace mz
