// moonzero-gs: plays the PC's sound through the sound server.
//
// Opus from the PC, decoded and played with PulseAudio's simple API, which
// Gh0st OS's PipeWire speaks. Never ALSA's hw: device. With no sound
// server the stream goes on silent.
//
// It plays on the output the Sound out setting picks (sinks.hpp). Auto
// follows the picture: the TV's sound while it's on HDMI, else the
// system's default. When the picture moves, or a wanted output wasn't
// there yet (HDMI's sound comes a moment after the TV's picture), the
// sound thread opens its stream again on the right one.
//
// Copyright (C) 2026 Tri Nguyen
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "sinks.hpp"

#include <Limelight.h>

#include <string>

namespace mz::audio {

// Moonlight's audio callbacks. `enabled` false plays nothing.
AUDIO_RENDERER_CALLBACKS callbacks(bool enabled, SoundOut out = SoundOut::Auto);

// The picture went to the TV, or came back. Any thread.
void set_on_hdmi(bool on);

// A note for the screen ("NO BLUETOOTH SOUND"), once; empty if none.
std::string take_note();

} // namespace mz::audio
