// Copyright (C) 2026 Tri Nguyen
// SPDX-License-Identifier: GPL-3.0-or-later
#include "video.hpp"

#include "font.hpp"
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
    const AVCodec *codec = avcodec_find_decoder(AV_CODEC_ID_H264);
    if (!codec) {
        logf("FFmpeg has no H.264 decoder");
        return -1;
    }
    ctx_ = avcodec_alloc_context3(codec);
    if (!ctx_) return -1;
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
        return -1;
    }
    frame_ = av_frame_alloc();
    pkt_ = av_packet_alloc();
    if (!frame_ || !pkt_) return -1;
    size_t n = static_cast<size_t>(screen_.width()) * static_cast<size_t>(screen_.height());
    std::lock_guard<std::mutex> l(mu_);
    back_.assign(n, 0);
    out_.assign(n, 0);
    src_w_ = src_h_ = 0;
    src_fmt_ = -1;
    return 0;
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
    return decode(in_.data(), off);
}

int Video::decode(const uint8_t *data, size_t len) {
    if (!ctx_) return DR_NEED_IDR;
    pkt_->data = const_cast<uint8_t *>(data);
    pkt_->size = static_cast<int>(len);
    int r = avcodec_send_packet(ctx_, pkt_);
    if (r < 0 && r != AVERROR(EAGAIN)) return DR_NEED_IDR;
    for (;;) {
        r = avcodec_receive_frame(ctx_, frame_);
        if (r == AVERROR(EAGAIN) || r == AVERROR_EOF) break;
        if (r < 0) return DR_NEED_IDR;
        scale(frame_);
        av_frame_unref(frame_);
    }
    return DR_OK;
}

void Video::scale(AVFrame *f) {
    if (Hdmi *hdmi = hdmi_.load()) {
        if (f->format == AV_PIX_FMT_YUV420P || f->format == AV_PIX_FMT_YUVJ420P) {
            const uint8_t *planes[3] = {f->data[0], f->data[1], f->data[2]};
            hdmi->put(planes, f->linesize, f->width, f->height);
        }
        frames_++;
        return;
    }
    int W = screen_.width(), H = screen_.height();
    if (f->width != src_w_ || f->height != src_h_ || f->format != src_fmt_) {
        src_w_ = f->width;
        src_h_ = f->height;
        src_fmt_ = f->format;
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
        sws_ = sws_getCachedContext(sws_, src_w_, src_h_, static_cast<AVPixelFormat>(src_fmt_), sw_, sh_,
                                    AV_PIX_FMT_RGB565LE, SWS_BILINEAR, nullptr, nullptr, nullptr);
        std::lock_guard<std::mutex> l(mu_);
        std::fill(back_.begin(), back_.end(), 0);
    }
    if (!sws_) return;
    uint8_t *dst[4] = {reinterpret_cast<uint8_t *>(scaled_.data()), nullptr, nullptr, nullptr};
    int dst_stride[4] = {sw_ * 2, 0, 0, 0};
    sws_scale(sws_, f->data, f->linesize, 0, f->height, dst, dst_stride);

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
    frames_++;
    present_locked();
}

void Video::draw_hdmi_note() {
    int W = screen_.width(), H = screen_.height();
    out_.assign(static_cast<size_t>(W) * static_cast<size_t>(H), rgb(12, 14, 22));
    auto centre = [&](const std::string &s, int y, int scale, uint16_t c) {
        font::draw(out_.data(), W, H, (W - font::measure(s, scale)) / 2, y, s, scale, c);
    };
    int y = std::max(22, H / 2 - 50);
    centre("ON HDMI", y, 4, rgb(255, 255, 255));
    centre("CTRL+ALT+N: BACK HERE", y + 38, 2, rgb(150, 160, 190));
    // The TV's mode, and why it shows no picture if the display refuses.
    Hdmi *h = hdmi_.load();
    std::string st = h ? h->status() : "";
    bool bad = st.find("NO PICTURE") != std::string::npos;
    if (!st.empty()) centre(st, y + 60, 1, bad ? rgb(255, 120, 90) : rgb(110, 120, 150));
    if (!label_.empty()) centre(label_, y + 76, 2, rgb(120, 220, 160));
    screen_.put(out_.data());
}

void Video::present_locked() {
    if (!shown_) return;
    if (hdmi_.load()) return draw_hdmi_note();
    if (back_.empty()) return;
    if (label_.empty()) {
        screen_.put(back_.data());
        return;
    }
    out_ = back_;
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
    if (sws_) {
        sws_freeContext(sws_);
        sws_ = nullptr;
    }
    if (ctx_) avcodec_free_context(&ctx_);
    if (frame_) av_frame_free(&frame_);
    if (pkt_) av_packet_free(&pkt_);
    std::vector<uint8_t>().swap(in_);
    std::vector<uint16_t>().swap(scaled_);
}

} // namespace mz
