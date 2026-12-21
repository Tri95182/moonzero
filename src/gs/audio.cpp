// Copyright (C) 2026 Tri Nguyen
// SPDX-License-Identifier: GPL-3.0-or-later
#include "audio.hpp"

#include "util.hpp"

#include <opus_multistream.h>
#include <pulse/error.h>
#include <pulse/simple.h>

#include <cstring>
#include <vector>

namespace mz::audio {

namespace {

OpusMSDecoder *dec = nullptr;
pa_simple *pa = nullptr;
std::vector<int16_t> pcm;
int channels = 2;
int frame_samples = 240;
bool warned = false;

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
    pa_sample_spec spec{};
    spec.format = PA_SAMPLE_S16LE;
    spec.rate = static_cast<uint32_t>(cfg->sampleRate);
    spec.channels = static_cast<uint8_t>(cfg->channelCount);
    pa_channel_map map;
    pa_channel_map_init_auto(&map, spec.channels, PA_CHANNEL_MAP_DEFAULT);
    // About 60 ms queued: enough for Wi-Fi's jitter, little enough to stay
    // in step with the picture.
    pa_buffer_attr attr{};
    uint32_t bytes_per_ms = spec.rate / 1000 * spec.channels * 2;
    attr.maxlength = static_cast<uint32_t>(-1);
    attr.tlength = bytes_per_ms * 60;
    attr.prebuf = static_cast<uint32_t>(-1);
    attr.minreq = static_cast<uint32_t>(-1);
    attr.fragsize = static_cast<uint32_t>(-1);
    pa = pa_simple_new(nullptr, "moonzero", PA_STREAM_PLAYBACK, nullptr, "Game stream", &spec, &map,
                       &attr, &err);
    if (!pa) {
        logf("no sound server: %s", pa_strerror(err));
        say("note", "No sound: the sound server didn't answer");
    }
    return 0;
}

void play(char *data, int len) {
    if (!dec || !pa) return;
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

AUDIO_RENDERER_CALLBACKS callbacks(bool enabled) {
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
