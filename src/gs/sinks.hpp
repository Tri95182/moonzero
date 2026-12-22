// moonzero-gs: where the stream's sound plays.
//
// The sound server (PipeWire on Gh0st OS, PulseAudio elsewhere) lists its
// outputs, "sinks"; each is put in a kind by its name and properties:
//
//   Builtin    the ES8389 codec: the speaker, or headphones in the jack,
//              which its driver switches to by itself when plugged in
//              (alsa_output.platform-sound.stereo-fallback)
//   Hdmi       the TV, through vc4's HDMI audio (alsa_output.*hdmi*)
//   Usb        a USB-C headset or any USB sound card (device.bus usb)
//   Bluetooth  a Bluetooth speaker or headphones (bluez_output.*)
//   Other      null sinks, Gh0st's parked apps' among them: never picked
//
// Only the stream's own sound goes there: the system's default output,
// which Gh0st's Settings picks, doesn't change.
//
// Copyright (C) 2026 Tri Nguyen
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <map>
#include <string>
#include <vector>

namespace mz {

// The setting.
enum class SoundOut { Auto, Builtin, Hdmi, Usb, Bluetooth };
// What a sink is.
enum class SinkKind { Builtin, Hdmi, Usb, Bluetooth, Other };

struct Sink {
    unsigned index = 0; // the server's; a newer sink has a higher one
    std::string name, description;
    SinkKind kind = SinkKind::Other;
};

// "auto", "builtin", "hdmi", "usb", "bluetooth"; anything else is Auto.
SoundOut parse_sound_out(const std::string &s);
const char *kind_name(SinkKind k);

// The kind of a sink, from its name and properties (device.bus,
// device.api, alsa.card_name, factory.name, media.class).
SinkKind classify(const std::string &name, const std::string &description,
                  const std::map<std::string, std::string> &props);

struct SinkPick {
    std::string sink; // empty: the server's default
    std::string note; // for the screen when the wanted kind isn't there
};

// The sink for the setting. Auto is the TV while the picture is on HDMI,
// else the default; a kind is the default if it's of that kind, else the
// newest of it, else the default with a note.
SinkPick pick_sink(const std::vector<Sink> &sinks, const std::string &default_sink, SoundOut want, bool on_hdmi);

// The server's sinks and its default, within `timeout_ms`. False, with
// `err`, if there's no server.
bool list_sinks(std::vector<Sink> &out, std::string &default_sink, std::string &err, int timeout_ms = 1500);

} // namespace mz
