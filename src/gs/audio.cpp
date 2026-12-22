// Copyright (C) 2026 Tri Nguyen
// SPDX-License-Identifier: GPL-3.0-or-later
#include "audio.hpp"

#include "util.hpp"

#include <opus_multistream.h>
#include <pulse/error.h>
#include <pulse/simple.h>

#include <atomic>
#include <cstring>
#include <mutex>
#include <vector>

namespace mz::audio {

namespace {

OpusMSDecoder *dec = nullptr;
pa_simple *pa = nullptr;
std::vector<int16_t> pcm;
int channels = 2;
int frame_samples = 240;
bool warned = false;

// Where to play. The sound thread alone opens streams; others only ask.
SoundOut want_out = SoundOut::Auto;
std::atomic<bool> on_hdmi{false};
std::atomic<int> asked{0}; // bumped for each move of the picture
int handled = -1;          // the last `asked` the sound thread acted on
std::string sink_now;      // the sink playing; empty: the default
bool opened = false;
int retries = 0;           // looks left for a wanted output not there yet
int64_t retry_at = 0;
std::string pending_note; // said if the last look finds nothing either
pa_sample_spec spec{};
pa_channel_map chmap{};
pa_buffer_attr attr{};

std::mutex note_mu;
std::string note;

void post_note(const std::string &n) {
    std::lock_guard<std::mutex> l(note_mu);
    note = n;
}

// Picks the sink for the setting and where the picture is, and opens the
// stream there if it isn't already. Runs on the sound thread.
void place() {
    std::vector<Sink> sinks;
    std::string def, err;
    SinkPick p;
    bool hdmi = on_hdmi.load();
    if (want_out != SoundOut::Auto || hdmi) {
        if (list_sinks(sinks, def, err, 800)) p = pick_sink(sinks, def, want_out, hdmi);
        else logf("sound: %s", err.c_str());
    }
    // A wanted output may come a moment later: HDMI's once the TV has a
    // picture, Bluetooth once it connects. Look again for a few seconds
    // before saying it isn't there.
    if (!p.note.empty()) {
        if (retries == 0 && pending_note != p.note) retries = 5;
        if (retries > 0) {
            retries--;
            retry_at = now_ms() + 1000;
            pending_note = p.note;
        } else {
            retry_at = 0;
            if (pending_note == p.note) post_note(p.note);
            pending_note = p.note + "!"; // said: not again until it changes
        }
    } else {
        retries = 0;
        retry_at = 0;
        pending_note.clear();
    }
    if (opened && p.sink == sink_now) return;
    if (pa) {
        pa_simple_free(pa);
        pa = nullptr;
    }
    int e = 0;
    pa = pa_simple_new(nullptr, "moonzero", PA_STREAM_PLAYBACK, p.sink.empty() ? nullptr : p.sink.c_str(),
                       "Game stream", &spec, &chmap, &attr, &e);
    if (!pa && !p.sink.empty()) {
        logf("sound: %s refused: %s; the default instead", p.sink.c_str(), pa_strerror(e));
        p.sink.clear();
        pa = pa_simple_new(nullptr, "moonzero", PA_STREAM_PLAYBACK, nullptr, "Game stream", &spec, &chmap, &attr,
                           &e);
    }
    opened = true;
    sink_now = p.sink;
    warned = false;
    if (!pa) {
        logf("no sound server: %s", pa_strerror(e));
        post_note("NO SOUND");
        say("note", "No sound: the sound server didn't answer");
        return;
    }
    logf("sound: on %s", p.sink.empty() ? "the default output" : p.sink.c_str());
}

int init(int, const POPUS_MULTISTREAM_CONFIGURATION cfg, void *, int) {
    channels = cfg->channelCount;
    frame_samples = cfg->samplesPerFrame;
    pcm.assign(static_cast<size_t>(channels) * static_cast<size_t>(frame_samples), 0);
    int err = 0;
    // Moonlight's order is FL FR C LFE RL RR SL SR; for stereo it is plain.
    unsigned char mapping[AUDIO_CONFIGURATION_MAX_CHANNEL_COUNT];
    memcpy(mapping, cfg->mapping, sizeof mapping);
    dec = opus_multistream_decoder_create(cfg->sampleRate, cfg->channelCount, cfg->streams,
                                          cfg->coupledStreams, mapping, &err);
    if (!dec || err != OPUS_OK) {
        logf("couldn't start the Opus decoder: %d", err);
        dec = nullptr;
        return 0; // carry on without sound
    }
    spec = pa_sample_spec{};
    spec.format = PA_SAMPLE_S16LE;
    spec.rate = static_cast<uint32_t>(cfg->sampleRate);
    spec.channels = static_cast<uint8_t>(cfg->channelCount);
    pa_channel_map_init_auto(&chmap, spec.channels, PA_CHANNEL_MAP_DEFAULT);
    // About 60 ms queued: enough for Wi-Fi's jitter, little enough to stay
    // in step with the picture.
    attr = pa_buffer_attr{};
    uint32_t bytes_per_ms = spec.rate / 1000 * spec.channels * 2;
    attr.maxlength = static_cast<uint32_t>(-1);
    attr.tlength = bytes_per_ms * 60;
    attr.prebuf = static_cast<uint32_t>(-1);
    attr.minreq = static_cast<uint32_t>(-1);
    attr.fragsize = static_cast<uint32_t>(-1);
    opened = false;
    retries = 0;
    pending_note.clear();
    handled = asked.load();
    place();
    return 0;
}

void play(char *data, int len) {
    if (!dec) return;
    int a = asked.load();
    if (a != handled || (retry_at && now_ms() >= retry_at)) {
        if (a != handled) retries = 0; // a new move: look afresh
        handled = a;
        place();
    }
    if (!pa) return;
    int n = opus_multistream_decode(dec, reinterpret_cast<unsigned char *>(data), len, pcm.data(),
                                    frame_samples, 0);
    if (n <= 0) return;
    int err = 0;
    if (pa_simple_write(pa, pcm.data(), static_cast<size_t>(n) * static_cast<size_t>(channels) * 2, &err) < 0 &&
        !warned) {
        warned = true;
        logf("sound: %s", pa_strerror(err));
    }
}

void cleanup() {
    if (dec) {
        opus_multistream_decoder_destroy(dec);
        dec = nullptr;
    }
    if (pa) {
        pa_simple_free(pa);
        pa = nullptr;
    }
    std::vector<int16_t>().swap(pcm);
}

int init_off(int, const POPUS_MULTISTREAM_CONFIGURATION, void *, int) { return 0; }
void play_off(char *, int) {}

} // namespace

void set_on_hdmi(bool on) {
    on_hdmi = on;
    asked++;
}

std::string take_note() {
    std::lock_guard<std::mutex> l(note_mu);
    std::string n;
    n.swap(note);
    return n;
}

AUDIO_RENDERER_CALLBACKS callbacks(bool enabled, SoundOut out) {
    want_out = out;
    AUDIO_RENDERER_CALLBACKS cb;
    LiInitializeAudioCallbacks(&cb);
    if (enabled) {
        cb.init = init;
        cb.cleanup = cleanup;
        cb.decodeAndPlaySample = play;
    } else {
        cb.init = init_off;
        cb.decodeAndPlaySample = play_off;
    }
    cb.capabilities = CAPABILITY_SUPPORTS_ARBITRARY_AUDIO_DURATION;
    return cb;
}

} // namespace mz::audio
