// A test of where moonzero-gs plays sound (src/gs/sinks.*, audio.*).
//
//   sound_test          sorting outputs into kinds and picking one, by hand
//   sound_test --live   also plays Opus through the sound server it finds
//                       and checks which output the stream lands on, as
//                       the picture moves; tests/run-sound-test.sh starts
//                       a private PulseAudio with outputs named as on a
//                       CardputerZero for it
//
// Copyright (C) 2026 Tri Nguyen
// SPDX-License-Identifier: GPL-3.0-or-later
#include "../src/gs/audio.hpp"
#include "../src/gs/sinks.hpp"

#include <opus.h>

#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

namespace {

int failures = 0;

void check(const char *what, bool ok) {
    printf("%s %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok) failures++;
}

using Props = std::map<std::string, std::string>;
using mz::SinkKind;
using mz::SoundOut;

void by_hand() {
    using mz::classify;
    check("the ES8389 is built-in",
          classify("alsa_output.platform-sound.stereo-fallback", "Built-in Audio Stereo",
                   {{"device.api", "alsa"}, {"alsa.card_name", "sound"}}) == SinkKind::Builtin);
    check("vc4's HDMI is HDMI",
          classify("alsa_output.platform-3f902000.hdmi.hdmi-stereo", "Built-in Audio Digital Stereo (HDMI)",
                   {{"device.api", "alsa"}, {"alsa.card_name", "vc4-hdmi"}}) == SinkKind::Hdmi);
    check("HDMI by its card's name alone",
          classify("alsa_output.platform-soc_sound.stereo", "x", {{"alsa.card_name", "vc4-hdmi"}}) == SinkKind::Hdmi);
    check("a USB-C dongle is USB",
          classify("alsa_output.usb-Apple__Inc._USB-C_to_3.5mm_Headphone_Jack_Adapter-00.analog-stereo", "USB-C",
                   {{"device.api", "alsa"}, {"device.bus", "usb"}}) == SinkKind::Usb);
    check("USB by its bus alone", classify("alsa_output.some-card", "x", {{"device.bus", "usb"}}) == SinkKind::Usb);
    check("a Bluetooth speaker is Bluetooth",
          classify("bluez_output.D8_37_3B_35_E0_81.1", "JBL Xtreme 3", {{"device.api", "bluez5"}}) ==
              SinkKind::Bluetooth);
    check("PulseAudio's Bluetooth name too", classify("bluez_sink.AA_BB.a2dp_sink", "Buds", {}) == SinkKind::Bluetooth);
    check("Gh0st's parked app's sink is nothing",
          classify("gh0st-parked-812", "Null Output", {{"factory.name", "support.null-audio-sink"}}) ==
              SinkKind::Other);
    check("PipeWire's null sink is nothing",
          classify("alsa_output.fake", "x", {{"factory.name", "support.null-audio-sink"}}) == SinkKind::Other);

    std::vector<mz::Sink> sinks = {
        {41, "alsa_output.platform-sound.stereo-fallback", "Built-in", SinkKind::Builtin},
        {50, "alsa_output.platform-3f902000.hdmi.hdmi-stereo", "HDMI", SinkKind::Hdmi},
        {77, "gh0st-parked-812", "Null", SinkKind::Other},
        {90, "bluez_output.OLD.1", "Old buds", SinkKind::Bluetooth},
        {95, "bluez_output.NEW.1", "New buds", SinkKind::Bluetooth},
    };
    const std::string def = "alsa_output.platform-sound.stereo-fallback";
    auto pick = [&](SoundOut o, bool hdmi, const std::string &d) { return mz::pick_sink(sinks, d, o, hdmi); };
    check("Auto on the panel is the default", pick(SoundOut::Auto, false, def).sink.empty());
    check("Auto on HDMI is the TV", pick(SoundOut::Auto, true, def).sink == sinks[1].name);
    check("Built-in is the codec", pick(SoundOut::Builtin, false, "bluez_output.OLD.1").sink == def);
    check("HDMI is the TV on the panel too", pick(SoundOut::Hdmi, false, def).sink == sinks[1].name);
    check("Bluetooth: the newest of two", pick(SoundOut::Bluetooth, false, def).sink == "bluez_output.NEW.1");
    check("Bluetooth: the default if it's one",
          pick(SoundOut::Bluetooth, false, "bluez_output.OLD.1").sink == "bluez_output.OLD.1");
    auto usb = pick(SoundOut::Usb, false, def);
    check("no USB: the default, with a note", usb.sink.empty() && usb.note == "NO USB SOUND");
    sinks.erase(sinks.begin() + 1);
    auto tv = pick(SoundOut::Auto, true, def);
    check("Auto on HDMI with no HDMI sound: the default, with a note", tv.sink.empty() && tv.note == "NO HDMI SOUND");
    check("the setting's words",
          mz::parse_sound_out("hdmi") == SoundOut::Hdmi && mz::parse_sound_out("bluetooth") == SoundOut::Bluetooth &&
              mz::parse_sound_out("builtin") == SoundOut::Builtin && mz::parse_sound_out("usb") == SoundOut::Usb &&
              mz::parse_sound_out("") == SoundOut::Auto && mz::parse_sound_out("x") == SoundOut::Auto);
}

std::string run(const char *cmd) {
    std::string out;
    if (FILE *p = popen(cmd, "r")) {
        char buf[512];
        while (fgets(buf, sizeof buf, p)) out += buf;
        pclose(p);
    }
    return out;
}

// The name of the sink our stream plays on, from pactl.
std::string our_sink() {
    std::string inputs = run("pactl list short sink-inputs"), sinks = run("pactl list short sinks");
    unsigned in = 0, sink = 0;
    if (sscanf(inputs.c_str(), "%u %u", &in, &sink) != 2) return "";
    size_t at = 0;
    while (at < sinks.size()) {
        size_t end = sinks.find('\n', at);
        std::string line = sinks.substr(at, end == std::string::npos ? std::string::npos : end - at);
        unsigned i = 0;
        char name[256] = {};
        if (sscanf(line.c_str(), "%u %255s", &i, name) == 2 && i == sink) return name;
        if (end == std::string::npos) break;
        at = end + 1;
    }
    return "";
}

void live() {
    OPUS_MULTISTREAM_CONFIGURATION cfg{};
    cfg.sampleRate = 48000;
    cfg.channelCount = 2;
    cfg.streams = 1;
    cfg.coupledStreams = 1;
    cfg.samplesPerFrame = 240;
    cfg.mapping[0] = 0;
    cfg.mapping[1] = 1;
    int err = 0;
    OpusEncoder *enc = opus_encoder_create(48000, 2, OPUS_APPLICATION_RESTRICTED_LOWDELAY, &err);
    std::vector<int16_t> pcm(480);
    unsigned char pkt[1500];
    auto play = [&](AUDIO_RENDERER_CALLBACKS &cb, int frames) {
        for (int i = 0; i < frames; i++) {
            int n = opus_encode(enc, pcm.data(), 240, pkt, sizeof pkt);
            if (n > 0) cb.decodeAndPlaySample(reinterpret_cast<char *>(pkt), n);
        }
    };
    const std::string builtin = "alsa_output.platform-sound.stereo-fallback",
                      hdmi = "alsa_output.platform-3f902000.hdmi.hdmi-stereo";

    AUDIO_RENDERER_CALLBACKS cb = mz::audio::callbacks(true, SoundOut::Auto);
    cb.init(AUDIO_CONFIGURATION_STEREO, &cfg, nullptr, 0);
    play(cb, 40);
    check("live: Auto plays on the default", our_sink() == builtin);
    mz::audio::set_on_hdmi(true);
    play(cb, 40);
    check("live: the picture on HDMI takes Auto's sound to the TV", our_sink() == hdmi);
    mz::audio::set_on_hdmi(false);
    play(cb, 40);
    check("live: and back", our_sink() == builtin);
    cb.cleanup();

    cb = mz::audio::callbacks(true, SoundOut::Bluetooth);
    cb.init(AUDIO_CONFIGURATION_STEREO, &cfg, nullptr, 0);
    play(cb, 40);
    check("live: Bluetooth plays on the Bluetooth speaker", our_sink() == "bluez_output.D8_37_3B_35_E0_81.1");
    cb.cleanup();

    // No USB sound: the default, and after looking for 5 s, a note. Writes
    // block at the sound's own pace, so 6.5 s of frames take 6.5 s.
    cb = mz::audio::callbacks(true, SoundOut::Usb);
    cb.init(AUDIO_CONFIGURATION_STEREO, &cfg, nullptr, 0);
    play(cb, 40);
    check("live: no USB sound plays on the default", our_sink() == builtin);
    check("live: no note while it may still come", mz::audio::take_note().empty());
    play(cb, 1300);
    check("live: then a note", mz::audio::take_note() == "NO USB SOUND");
    play(cb, 400);
    check("live: once", mz::audio::take_note().empty());
    cb.cleanup();
    opus_encoder_destroy(enc);
}

} // namespace

int main(int argc, char **argv) {
    by_hand();
    if (argc > 1 && strcmp(argv[1], "--live") == 0) live();
    printf(failures ? "%d failed\n" : "all passed\n", failures);
    return failures ? 1 : 0;
}
