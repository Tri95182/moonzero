// moonzero-gs: watches the picture after the PC is told to show another
// of its screens.
//
// Sunshine starts the new screen with a key frame. A screen it can't
// capture (one on another graphics chip, say) it tries again and again,
// sending nothing, so the last picture would stand still for good.
//
// Copyright (C) 2026 Tri Nguyen
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <cstdint>

namespace mz {

class SwitchWatch {
public:
    enum class Say {
        Nothing,
        Arrived, // the new screen's first frame came, or it's been long enough
        Restart, // frames come, but no picture out of the decoder
        Failed,  // no picture: go back
    };

    void start(int64_t now, int units, int keys, int pictures) {
        on_ = true;
        arrived_ = restarted_ = seen_ = false;
        begun_ = last_ = now;
        units_ = units;
        keys_ = keys;
        pictures_ = pictures;
    }
    bool on() const { return on_; }
    // Still waiting for the new screen's first picture.
    bool waiting() const { return on_ && !seen_; }
    void stop() { on_ = false; }

    // units: frames received, whole or changes; keys: the whole ones;
    // pictures: those the decoder gave.
    Say step(int64_t now, int units, int keys, int pictures) {
        if (!on_) return Say::Nothing;
        if (pictures != pictures_) {
            pictures_ = pictures;
            units_ = units;
            last_ = now;
            if (keys != keys_) seen_ = true;
        }
        if (!arrived_ && (keys != keys_ || now - begun_ >= kArriveMs)) {
            arrived_ = true;
            return Say::Arrived;
        }
        if (!restarted_ && units - units_ >= 5 && now - last_ >= kRestartMs) {
            restarted_ = true;
            last_ = now; // time for the new decoder's key frame
            return Say::Restart;
        }
        // Nothing more of a screen that was seen: it's still, not stuck.
        if (now - last_ >= kFailMs && (!seen_ || units - units_ >= 5)) {
            on_ = false;
            return Say::Failed;
        }
        // The first frames may be all that comes out: watch on a while.
        if (now - begun_ >= kWatchMs && (now - last_ < 1000 || units == units_)) on_ = false;
        return Say::Nothing;
    }

    static constexpr int kArriveMs = 2500, kRestartMs = 1200, kFailMs = 4000, kWatchMs = 6000;

private:
    bool on_ = false, arrived_ = false, restarted_ = false, seen_ = false;
    int64_t begun_ = 0, last_ = 0;
    int units_ = 0, keys_ = 0, pictures_ = 0;
};

} // namespace mz
