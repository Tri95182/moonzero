// Copyright (C) 2026 Tri Nguyen
// SPDX-License-Identifier: GPL-3.0-or-later
#include "video.hpp"

#include "font.hpp"
#include "hdminote.hpp"
#include "util.hpp"

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavutil/imgutils.h>
#include <libavutil/log.h>
#include <libswscale/swscale.h>
}

#include <algorithm>
#include <cmath>
#include <cstring>

namespace mz {

namespace {

Video *g_video = nullptr;

int cb_setup(int format, int width, int height, int fps, void *, int) {
    return g_video ? g_video->setup(format, width, height, fps) : -1;
}
int cb_submit(PDECODE_UNIT du) { return g_video ? g_video->submit(du) : DR_OK; }
void cb_cleanup() {
    if (g_video) g_video->cleanup();
}

constexpr uint16_t rgb(int r, int g, int b) {
    return static_cast<uint16_t>(((r & 0xF8) << 8) | ((g & 0xFC) << 3) | (b >> 3));
}

// Slices the PC is asked to encode per frame, so they decode in parallel.
constexpr int kSlices = 4;
constexpr int kThreads = 3;

// Being behind, the most pictures in a row that are decoded but not drawn.
constexpr int kMaxSkips = 3;

} // namespace

DECODER_RENDERER_CALLBACKS Video::callbacks() {
    DECODER_RENDERER_CALLBACKS cb;
    LiInitializeVideoCallbacks(&cb);
    cb.setup = cb_setup;
    cb.cleanup = cb_cleanup;
    cb.submitDecodeUnit = cb_submit;
    cb.capabilities = CAPABILITY_SLICES_PER_FRAME(kSlices);
    return cb;
}

void Video::use(Video *v) { g_video = v; }

Video::~Video() { cleanup(); }

int Video::setup(int format, int width, int height, int fps) {
    (void)fps;
    if (!(format & VIDEO_FORMAT_MASK_H264)) {
        logf("the PC chose a video format this device can't decode: 0x%x", format);
        return -1;
    }
    av_log_set_level(AV_LOG_QUIET);
    width_ = width;
    height_ = height;
    {
        size_t n = static_cast<size_t>(screen_.width()) * static_cast<size_t>(screen_.height());
        std::lock_guard<std::mutex> l(mu_);
        back_.assign(n, 0);
        out_.assign(n, 0);
        src_w_ = src_h_ = 0;
        src_fmt_ = -1;
    }
    if (want_hw_) {
        auto hw = std::make_shared<HwDecoder>();
        std::string err;
        if (hw->open(width, height, err)) {
            hw_ = std::move(hw);
            hardware_ = true;
            logf("decoding %dx%d on the hardware", width, height);
            return 0;
        }
        logf("hardware decoding: %s; decoding in software", err.c_str());
    }
    return open_software(width, height) ? 0 : -1;
}

bool Video::open_software(int width, int height) {
    hardware_ = false;
    const AVCodec *codec = avcodec_find_decoder(AV_CODEC_ID_H264);
    if (!codec) {
        logf("FFmpeg has no H.264 decoder");
        return false;
    }
    ctx_ = avcodec_alloc_context3(codec);
    if (!ctx_) return false;
    ctx_->flags |= AV_CODEC_FLAG_LOW_DELAY;
    ctx_->flags2 |= AV_CODEC_FLAG2_FAST;
    // Report damage, so the PC is asked for a fresh key frame.
    ctx_->err_recognition = AV_EF_EXPLODE;
    ctx_->thread_type = FF_THREAD_SLICE;
    ctx_->thread_count = kThreads;
    ctx_->width = width;
    ctx_->height = height;
    ctx_->pix_fmt = AV_PIX_FMT_YUV420P;
    if (avcodec_open2(ctx_, codec, nullptr) < 0) {
        logf("couldn't open the H.264 decoder");
        avcodec_free_context(&ctx_);
        return false;
    }
    if (!frame_) frame_ = av_frame_alloc();
    if (!pkt_) pkt_ = av_packet_alloc();
    return frame_ && pkt_;
}

int Video::submit(PDECODE_UNIT du) {
    size_t need = static_cast<size_t>(du->fullLength) + AV_INPUT_BUFFER_PADDING_SIZE;
    if (in_.size() < need) in_.resize(need);
    size_t off = 0;
    for (PLENTRY e = du->bufferList; e; e = e->next) {
        if (off + static_cast<size_t>(e->length) > static_cast<size_t>(du->fullLength)) break;
        memcpy(in_.data() + off, e->data, static_cast<size_t>(e->length));
        off += static_cast<size_t>(e->length);
    }
    memset(in_.data() + off, 0, AV_INPUT_BUFFER_PADDING_SIZE);
    units_++;
    if (last_number_ && du->frameNumber > last_number_ + 1) lost_ += du->frameNumber - last_number_ - 1;
    last_number_ = du->frameNumber;
    if (du->frameHostProcessingLatency) {
        host_tenths_ += du->frameHostProcessingLatency;
        host_n_++;
    }
    if (du->frameType == FRAME_TYPE_IDR) key_frames_++;
    return decode_unit(in_.data(), off);
}

int Video::decode_unit(const uint8_t *data, size_t len) {
    if (restart_.exchange(false) && hw_) {
        logf("hardware decoder: frames in and no picture out: starting it again");
        hw_.reset();
        auto hw = std::make_shared<HwDecoder>();
        std::string err;
        hw_errors_ = 0;
        if (hw->open(width_, height_, err)) {
            hw_ = std::move(hw);
        } else {
            logf("hardware decoding: %s; decoding in software from here", err.c_str());
            open_software(width_, height_);
        }
        return DR_NEED_IDR;
    }
    if (!hw_) return decode(data, len);
    // Up to 40 ms for the picture: well over a hardware decode, and
    // inside a frame's time at 25 fps or more.
    // Behind, only a moment: the decoder works on several at once, and a
    // later call takes the picture.
    int wait_ms = LiGetPendingVideoFrames() >= 2 ? 5 : 40;
    bool ok = hw_->decode(data, len, wait_ms, [this](const HwFrame &f) { return show_hw(f); });
    if (ok && hw_->out() > 0) hw_errors_ = 0;
    // Three seconds in and not one picture: the decoder isn't working. By
    // the clock too, as 90 frames take 9 s at 10 a second.
    if (hw_->in() <= 1) hw_since_ms_ = now_ms();
    bool late = hw_->in() >= 90 || (hw_->in() >= 10 && now_ms() - hw_since_ms_ >= 3000);
    bool silent = late && hw_->out() == 0;
    if (ok && !silent) return DR_OK;
    if (!silent && ++hw_errors_ < 3) return DR_NEED_IDR;
    logf("hardware decoding failed%s; decoding in software from here", silent ? " (no pictures)" : "");
    hw_.reset(); // what the TV still shows stays alive until it lets go
    if (!open_software(width_, height_)) return DR_NEED_IDR;
    return DR_NEED_IDR; // a key frame for the new decoder
}

bool Video::show_hw(const HwFrame &f) {
    frames_++;
    add_latency(f.latency_ms);
    if (Hdmi *hdmi = hdmi_.load()) {
        // To the TV as it is, and back to the decoder once the TV is done.
        std::weak_ptr<HwDecoder> dec = hw_;
        uint64_t key = f.key;
        if (hdmi->put_shared(f.dmabuf, key, f.width, f.height, f.pitch, f.rows, [dec, key] {
                if (auto d = dec.lock()) d->release(key);
            }))
            return false;
        hdmi->put(f.data, f.linesize, f.width, f.height);
        return true;
    }
    if (!behind()) scale(f.data, f.linesize, f.width, f.height, AV_PIX_FMT_YUV420P, true);
    return true;
}

void Video::add_latency(double ms) {
    lat_us_ += static_cast<int64_t>(ms * 1000);
    lat_n_++;
}

double Video::take_latency_ms() {
    int n = lat_n_.exchange(0);
    int64_t us = lat_us_.exchange(0);
    return n > 0 ? static_cast<double>(us) / n / 1000 : 0;
}

double Video::take_host_ms() {
    int n = host_n_.exchange(0);
    int64_t t = host_tenths_.exchange(0);
    return n > 0 ? static_cast<double>(t) / n / 10 : 0;
}

void Video::set_overlay(std::vector<std::string> lines) {
    std::lock_guard<std::mutex> l(mu_);
    if (overlay_ == lines) return;
    overlay_ = std::move(lines);
    present_locked();
}

// Its own box at the bottom left: the label's is at the top.
void Video::draw_overlay() {
    int W = screen_.width(), H = screen_.height();
    const int scale = 2, pad = 4, line = 7 * scale + 3;
    int bw = 0, bh = static_cast<int>(overlay_.size()) * line - 3 + pad * 2;
    for (const auto &s : overlay_) bw = std::max(bw, font::measure(s, scale));
    bw += pad * 2;
    int by = std::max(0, H - bh);
    for (int y = by; y < H; y++)
        for (int x = 0; x < bw && x < W; x++)
            out_[static_cast<size_t>(y) * static_cast<size_t>(W) + static_cast<size_t>(x)] = rgb(16, 18, 26);
    for (size_t i = 0; i < overlay_.size(); i++)
        font::draw(out_.data(), W, H, pad, by + pad + static_cast<int>(i) * line, overlay_[i], scale,
                   rgb(255, 255, 255));
}

void Video::set_stats(const std::string &stream, const std::string &decoder) {
    std::lock_guard<std::mutex> l(mu_);
    if (stream_line_ == stream && decoder_line_ == decoder) return;
    stream_line_ = stream;
    decoder_line_ = decoder;
    if (hdmi_.load()) present_locked();
}

int Video::decode(const uint8_t *data, size_t len) {
    if (!ctx_) return DR_NEED_IDR;
    int64_t t0 = now_us();
    pkt_->data = const_cast<uint8_t *>(data);
    pkt_->size = static_cast<int>(len);
    int r = avcodec_send_packet(ctx_, pkt_);
    if (r < 0 && r != AVERROR(EAGAIN)) return DR_NEED_IDR;
    for (;;) {
        r = avcodec_receive_frame(ctx_, frame_);
        if (r == AVERROR(EAGAIN) || r == AVERROR_EOF) break;
        if (r < 0) return DR_NEED_IDR;
        add_latency(static_cast<double>(now_us() - t0) / 1000);
        show_soft(frame_);
        av_frame_unref(frame_);
    }
    return DR_OK;
}

void Video::show_soft(AVFrame *f) {
    frames_++;
    if (Hdmi *hdmi = hdmi_.load()) {
        if (f->format == AV_PIX_FMT_YUV420P || f->format == AV_PIX_FMT_YUVJ420P) {
            const uint8_t *planes[3] = {f->data[0], f->data[1], f->data[2]};
            hdmi->put(planes, f->linesize, f->width, f->height);
        }
        return;
    }
    if (!behind()) scale(f->data, f->linesize, f->width, f->height, f->format, false);
}

// Frames wait to be decoded: this picture is better not drawn, as newer ones
// are here. Left to grow, the queue overflows at 15, the library drops them
// all and counts them as lost on the network ("WEAK CONNECTION"). Some are
// still drawn, however far behind.
bool Video::behind() {
    if (LiGetPendingVideoFrames() < 2 || skipped_ >= kMaxSkips) {
        skipped_ = 0;
        return false;
    }
    skipped_++;
    return true;
}

void Video::scale(const uint8_t *const data[], const int linesize[], int w, int h, int fmt, bool uncached) {
    int W = screen_.width(), H = screen_.height();
    // Zoomed: only the part in view is scaled, which costs less than all.
    const uint8_t *src[4] = {data[0], data[1], data[2], nullptr};
    int stride[4] = {linesize[0], linesize[1], linesize[2], 0};
    Rect part;
    bool zoomed = zoom_ && (fmt == AV_PIX_FMT_YUV420P || fmt == AV_PIX_FMT_YUVJ420P) && zoom_->view(w, h, part);
    if (zoomed) {
        src[0] += static_cast<ptrdiff_t>(part.y) * stride[0] + part.x;
        for (int i = 1; i < 3; i++) src[i] += static_cast<ptrdiff_t>(part.y / 2) * stride[i] + part.x / 2;
        w = part.w;
        h = part.h;
    }
    if (w != src_w_ || h != src_h_ || fmt != src_fmt_ || zoomed != zoomed_) {
        zoomed_ = zoomed;
        src_w_ = w;
        src_h_ = h;
        src_fmt_ = fmt;
        double sx = static_cast<double>(W) / src_w_, sy = static_cast<double>(H) / src_h_;
        double s = fit_ == Fit::Fill ? std::max(sx, sy) : std::min(sx, sy);
        sw_ = std::max(1, static_cast<int>(std::lround(src_w_ * s)));
        sh_ = std::max(1, static_cast<int>(std::lround(src_h_ * s)));
        if (fit_ == Fit::Fill) {
            sw_ = std::max(sw_, W);
            sh_ = std::max(sh_, H);
        } else {
            sw_ = std::min(sw_, W);
            sh_ = std::min(sh_, H);
        }
        scaled_.assign(static_cast<size_t>(sw_) * static_cast<size_t>(sh_), 0);
        // Four rows or more to one of the panel's: every other one will do.
        step_ = src_h_ >= sh_ * 4 ? 2 : 1;
        sws_ = sws_getCachedContext(sws_, src_w_, src_h_ / step_ & ~1, static_cast<AVPixelFormat>(src_fmt_), sw_, sh_,
                                    AV_PIX_FMT_RGB565LE, SWS_BILINEAR, nullptr, nullptr, nullptr);
        std::lock_guard<std::mutex> l(mu_);
        std::fill(back_.begin(), back_.end(), 0);
    }
    if (!sws_) return;
    if (step_ > 1) {
        h = h / step_ & ~1;
        for (int &s : stride) s *= step_;
    }
    if (uncached && (fmt == AV_PIX_FMT_YUV420P || fmt == AV_PIX_FMT_YUVJ420P)) {
        // The decoder's memory isn't cached, and swscale reads it in small
        // pieces: a 1080p picture took 150 ms. Copied first, in big ones, 30.
        int pitch = (w + 63) & ~63, cp = pitch / 2;
        size_t luma = static_cast<size_t>(pitch) * static_cast<size_t>(h);
        rows_.resize(luma + luma / 2);
        uint8_t *to[3] = {rows_.data(), rows_.data() + luma, rows_.data() + luma + luma / 4};
        for (int i = 0; i < 3; i++) {
            int pw = i ? w / 2 : w, ph = i ? h / 2 : h, p = i ? cp : pitch;
            for (int y = 0; y < ph; y++)
                memcpy(to[i] + static_cast<ptrdiff_t>(y) * p, src[i] + static_cast<ptrdiff_t>(y) * stride[i],
                       static_cast<size_t>(pw));
            src[i] = to[i];
            stride[i] = p;
        }
    }
    uint8_t *dst[4] = {reinterpret_cast<uint8_t *>(scaled_.data()), nullptr, nullptr, nullptr};
    int dst_stride[4] = {sw_ * 2, 0, 0, 0};
    sws_scale(sws_, src, stride, 0, h, dst, dst_stride);

    std::lock_guard<std::mutex> l(mu_);
    // Fill crops the middle of a picture bigger than the screen; Whole
    // centres a picture that fits inside it.
    int sx0 = std::max(0, (sw_ - W) / 2), sy0 = std::max(0, (sh_ - H) / 2);
    int dx0 = std::max(0, (W - sw_) / 2), dy0 = std::max(0, (H - sh_) / 2);
    int cw = std::min(sw_, W), ch = std::min(sh_, H);
    for (int y = 0; y < ch; y++)
        memcpy(&back_[static_cast<size_t>(dy0 + y) * static_cast<size_t>(W) + static_cast<size_t>(dx0)],
               &scaled_[static_cast<size_t>(sy0 + y) * static_cast<size_t>(sw_) + static_cast<size_t>(sx0)],
               static_cast<size_t>(cw) * 2);
    have_frame_ = true;
    present_locked();
}

void Video::draw_hdmi_note() {
    int W = screen_.width(), H = screen_.height();
    out_.resize(static_cast<size_t>(W) * static_cast<size_t>(H));
    HdmiNote n;
    n.stream = stream_line_;
    n.decoder = decoder_line_;
    n.label = label_;
    // The TV's mode, and why it shows no picture if the display refuses.
    if (Hdmi *h = hdmi_.load()) n.tv = h->status();
    n.tv_bad = n.tv.find("NO PICTURE") != std::string::npos;
    mz::draw_hdmi_note(out_.data(), W, H, n);
    screen_.put(out_.data());
}

// The whole screen as a small box in the corner, the part in view filled.
void Video::draw_map(const Rect &part) {
    int W = screen_.width(), H = screen_.height();
    const int mw = 56, mh = 32, mx = W - mw - 8, my = H - mh - 8;
    int x0 = mx + part.x * mw / 1000, x1 = std::min(mx + mw, x0 + std::max(3, part.w * mw / 1000));
    int y0 = my + part.y * mh / 1000, y1 = std::min(my + mh, y0 + std::max(3, part.h * mh / 1000));
    uint16_t bg = rgb(16, 18, 26), edge = rgb(120, 130, 160), fg = rgb(255, 210, 60);
    for (int y = std::max(0, my - 1); y < my + mh + 1 && y < H; y++)
        for (int x = std::max(0, mx - 1); x < mx + mw + 1 && x < W; x++) {
            bool border = y < my || y == my + mh || x < mx || x == mx + mw;
            bool in = x >= x0 && x < x1 && y >= y0 && y < y1;
            out_[static_cast<size_t>(y) * static_cast<size_t>(W) + static_cast<size_t>(x)] =
                border ? edge : in ? fg : bg;
        }
}

void Video::present_locked() {
    if (!shown_) return;
    if (hdmi_.load()) return draw_hdmi_note();
    if (back_.empty()) return;
    Rect part;
    bool map = zoom_ && zoom_->map(now_ms(), part);
    if (label_.empty() && !map && overlay_.empty()) {
        screen_.put(back_.data());
        return;
    }
    out_ = back_;
    if (!overlay_.empty()) draw_overlay();
    if (map) draw_map(part);
    if (label_.empty()) {
        screen_.put(out_.data());
        return;
    }
    int W = screen_.width(), H = screen_.height();
    const int scale = 2, pad = 6;
    int tw = font::measure(label_, scale);
    int bw = tw + pad * 2, bh = 7 * scale + pad * 2;
    int bx = 8, by = 22; // clear of the strip Gh0st may lay over the top rows
    uint16_t bg = rgb(16, 18, 26), edge = rgb(120, 130, 160), fg = rgb(255, 255, 255);
    for (int y = by; y < by + bh && y < H; y++)
        for (int x = bx; x < bx + bw && x < W; x++) {
            bool border = y == by || y == by + bh - 1 || x == bx || x == bx + bw - 1;
            out_[static_cast<size_t>(y) * static_cast<size_t>(W) + static_cast<size_t>(x)] = border ? edge : bg;
        }
    font::draw(out_.data(), W, H, bx + pad, by + pad, label_, scale, fg);
    screen_.put(out_.data());
}

void Video::set_shown(bool shown) {
    std::lock_guard<std::mutex> l(mu_);
    shown_ = shown;
    present_locked();
}

void Video::set_label(const std::string &text) {
    std::lock_guard<std::mutex> l(mu_);
    if (label_ == text) return;
    label_ = text;
    present_locked();
}

void Video::set_hdmi(Hdmi *hdmi) {
    std::lock_guard<std::mutex> l(mu_);
    hdmi_ = hdmi;
    // Back on the panel, the last frame it had shows until the next comes.
    present_locked();
}

void Video::redraw() {
    std::lock_guard<std::mutex> l(mu_);
    present_locked();
}

void Video::cleanup() {
    hw_.reset();
    hardware_ = false;
    if (sws_) {
        sws_freeContext(sws_);
        sws_ = nullptr;
    }
    if (ctx_) avcodec_free_context(&ctx_);
    if (frame_) av_frame_free(&frame_);
    if (pkt_) av_packet_free(&pkt_);
    std::vector<uint8_t>().swap(in_);
    std::vector<uint8_t>().swap(rows_);
    std::vector<uint16_t>().swap(scaled_);
}

} // namespace mz
