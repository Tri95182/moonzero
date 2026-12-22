// moonzero-gs: H.264 decoding on the VideoCore's own decoder.
//
// The CardputerZero's chip decodes H.264 in hardware, up to 1080p30, and
// Raspberry Pi's kernel offers that decoder as a V4L2 memory-to-memory
// device (the driver "bcm2835-codec", usually /dev/video10). This is a
// stateful V4L2 decoder client: H.264 access units go in on the OUTPUT
// queue, I420 pictures come out on the CAPTURE queue once the decoder has
// seen the stream and said its size (V4L2_EVENT_SOURCE_CHANGE).
//
// The pictures stay in the decoder's buffers. Each is also a dma-buf, so
// the HDMI display can show it without a copy (Hdmi::put_shared); it goes
// back to the decoder with release(). The panel's path reads it and
// releases it at once.
//
// Anything wrong here and video.cpp goes back to FFmpeg's software
// decoder: no device, a refused format, errors, or no pictures.
//
// Copyright (C) 2026 Tri Nguyen
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <mutex>
#include <string>
#include <vector>

namespace mz {

// A decoded picture, in one of the decoder's buffers.
struct HwFrame {
    int index = -1;
    const uint8_t *data[3] = {};  // Y, U, V, in the buffer's map
    int linesize[3] = {};
    int width = 0, height = 0;    // what shows
    int pitch = 0, rows = 0;      // the Y plane's stride and rows (16s)
    int dmabuf = -1;              // the buffer as a dma-buf, -1 if none
    uint64_t key = 0;             // this buffer, for this decoder's life: release() takes it
    double latency_ms = 0;        // from going in to coming out
};

class HwDecoder {
public:
    HwDecoder() = default;
    HwDecoder(const HwDecoder &) = delete;
    HwDecoder &operator=(const HwDecoder &) = delete;
    ~HwDecoder();

    // Finds the hardware H.264 decoder and sets it up for w x h. False,
    // with err, if there is none or it won't take the stream.
    bool open(int w, int h, std::string &err);
    const std::string &device() const { return device_; }

    // A picture out. Return true when done with it (it goes back to the
    // decoder now), false to keep it until release().
    using Got = std::function<bool(const HwFrame &)>;

    // Decodes one access unit (Annex B, SPS and PPS before a key frame),
    // and waits up to wait_ms for its picture: every picture that comes
    // out meanwhile goes to got. False on an error the decoder can't
    // recover from by itself; ask the PC for a key frame.
    bool decode(const uint8_t *data, size_t len, int wait_ms, const Got &got);

    // Gives a kept picture back, by its key. From any thread: it goes
    // back to the decoder at the next decode().
    void release(uint64_t key);

    // Pictures out, and access units in, so far.
    int out() const { return out_; }
    int in() const { return in_; }

private:
    struct Buf {
        uint8_t *map = nullptr;
        size_t length = 0;
        int dmabuf = -1;
        bool queued = false;
    };

    bool setup_capture(std::string &err);
    void free_capture();
    void requeue_released();
    bool queue_capture(int i);
    bool take_pictures(const Got &got, uint32_t want, bool &got_want);

    int fd_ = -1;
    std::string device_;
    std::vector<Buf> outq_, capq_;
    bool cap_on_ = false;
    bool stalled_ = false;       // said once that no input buffer comes back
    int width_ = 0, height_ = 0; // what shows
    int pitch_ = 0, rows_ = 0;   // capture layout
    uint32_t seq_ = 0;           // access units in, as timestamps
    uint64_t generation_ = 0;    // capture buffers set up so far
    std::vector<int64_t> sent_us_; // when each recent seq went in, by seq % size
    int in_ = 0, out_ = 0;
    std::mutex released_mu_;
    std::vector<uint64_t> released_;
};

} // namespace mz
