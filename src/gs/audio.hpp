// moonzero-gs: plays the PC's sound through the sound server.
//
// Opus from the PC, decoded and played with PulseAudio's simple API, which
// Gh0st OS's PipeWire speaks. Never ALSA's hw: device. With no sound
// server the stream goes on silent.
//
// Copyright (C) 2026 Tri Nguyen
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <Limelight.h>

namespace mz::audio {

// Moonlight's audio callbacks. `enabled` false plays nothing.
AUDIO_RENDERER_CALLBACKS callbacks(bool enabled);

} // namespace mz::audio
