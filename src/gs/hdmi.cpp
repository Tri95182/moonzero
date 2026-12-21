// moonzero-gs: the stream on a TV (hdmi.hpp).
//
// Copyright (C) 2026 Tri Nguyen
// SPDX-License-Identifier: GPL-3.0-or-later
#include "hdmi.hpp"

#include "util.hpp"

#include <drm_fourcc.h>
#include <xf86drm.h>
#include <xf86drmMode.h>

#include <algorithm>
#include <cerrno>
#include <cmath>
#include <cstring>
#include <fcntl.h>
#include <sys/mman.h>
#include <unistd.h>

namespace mz {

namespace {

constexpr int kFrames = 4; // shown, on its way, ready, being filled

// A plane's type: overlay, primary or cursor.
uint64_t plane_type(int fd, uint32_t plane) {
    uint64_t type = DRM_PLANE_TYPE_OVERLAY;
    drmModeObjectProperties *props = drmModeObjectGetProperties(fd, plane, DRM_MODE_OBJECT_PLANE);
    if (!props) return type;
    for (uint32_t i = 0; i < props->count_props; i++) {
        drmModePropertyRes *p = drmModeGetProperty(fd, props->props[i]);
        if (p && strcmp(p->name, "type") == 0) type = props->prop_values[i];
        drmModeFreeProperty(p);
    }
    drmModeFreeObjectProperties(props);
    return type;
}

// The TV's own mode, but no wider than 1920: the display can't drive 4K,
// and a smaller screen costs less memory.
const drmModeModeInfo *pick_mode(const drmModeConnector *c) {
    const drmModeModeInfo *best = nullptr;
    for (int i = 0; i < c->count_modes; i++) {
        const drmModeModeInfo &m = c->modes[i];
        if ((m.type & DRM_MODE_TYPE_PREFERRED) && m.hdisplay <= 1920) return &m;
    }
    for (int i = 0; i < c->count_modes; i++) {
        const drmModeModeInfo &m = c->modes[i];
        if (m.hdisplay > 1920 || (m.flags & DRM_MODE_FLAG_INTERLACE)) continue;
        if (!best || m.hdisplay * m.vdisplay > best->hdisplay * best->vdisplay ||
            (m.hdisplay == best->hdisplay && m.vdisplay == best->vdisplay && m.vrefresh > best->vrefresh))
            best = &m;
    }
    return best;
}

} // namespace

Hdmi::Place Hdmi::place(int w, int h, int W, int H, bool fill) {
    Place p{0, 0, w, h, 0, 0, W, H};
    if (w <= 0 || h <= 0 || W <= 0 || H <= 0) return p;
    double sx = static_cast<double>(W) / w, sy = static_cast<double>(H) / h;
    if (fill) {
        // Scale to cover the screen; show the middle of the frame.
        double s = std::max(sx, sy);
        p.sw = std::min(w, static_cast<int>(std::lround(W / s)));
        p.sh = std::min(h, static_cast<int>(std::lround(H / s)));
        p.sx = (w - p.sw) / 2;
        p.sy = (h - p.sh) / 2;
    } else {
        // Scale to fit; bars where the shapes differ.
        double s = std::min(sx, sy);
        p.dw = std::min(W, static_cast<int>(std::lround(w * s)));
        p.dh = std::min(H, static_cast<int>(std::lround(h * s)));
        p.dx = (W - p.dw) / 2;
        p.dy = (H - p.dh) / 2;
    }
    return p;
}

bool Hdmi::is_open() const {
    std::lock_guard<std::mutex> lk(mu_);
    return open_;
}

bool Hdmi::make_dumb(uint32_t w, uint32_t h, uint32_t bpp, Buf &b) {
    drm_mode_create_dumb cd{};
    cd.width = w;
    cd.height = h;
    cd.bpp = bpp;
    if (drmIoctl(fd_, DRM_IOCTL_MODE_CREATE_DUMB, &cd) < 0) return false;
    b.handle = cd.handle;
    b.pitch = cd.pitch;
    b.size = cd.size;
    drm_mode_map_dumb md{};
    md.handle = cd.handle;
    if (drmIoctl(fd_, DRM_IOCTL_MODE_MAP_DUMB, &md) < 0) {
        free_dumb(b);
        return false;
    }
    void *m = mmap(nullptr, b.size, PROT_READ | PROT_WRITE, MAP_SHARED, fd_, static_cast<off_t>(md.offset));
    if (m == MAP_FAILED) {
        free_dumb(b);
        return false;
    }
    b.map = static_cast<uint8_t *>(m);
    return true;
}

void Hdmi::free_dumb(Buf &b) {
    if (b.fb) drmModeRmFB(fd_, b.fb);
    if (b.map) munmap(b.map, b.size);
    if (b.handle) {
        drm_mode_destroy_dumb dd{};
        dd.handle = b.handle;
        drmIoctl(fd_, DRM_IOCTL_MODE_DESTROY_DUMB, &dd);
    }
    b = Buf{};
}

bool Hdmi::open(bool fill, std::string &err) {
    close();
    fill_ = fill;
    // The card whose driver is vc4: the panel's card is another, and the
    // numbers change from boot to boot.
    for (int i = 0; i < 8 && fd_ < 0; i++) {
        std::string path = "/dev/dri/card" + std::to_string(i);
        int fd = ::open(path.c_str(), O_RDWR | O_CLOEXEC);
        if (fd < 0) continue;
        drmVersion *v = drmGetVersion(fd);
        bool vc4 = v && v->name && strcmp(v->name, "vc4") == 0;
        drmFreeVersion(v);
        if (vc4) fd_ = fd;
        else ::close(fd);
    }
    if (fd_ < 0) {
        err = "This device has no HDMI screen";
        return false;
    }
    drmSetClientCap(fd_, DRM_CLIENT_CAP_UNIVERSAL_PLANES, 1);
    drmSetMaster(fd_); // ours already if no one else drives the TV

    drmModeRes *res = drmModeGetResources(fd_);
    drmModeConnector *conn = nullptr;
    for (int i = 0; res && i < res->count_connectors && !conn; i++) {
        drmModeConnector *c = drmModeGetConnector(fd_, res->connectors[i]);
        bool hdmi = c && (c->connector_type == DRM_MODE_CONNECTOR_HDMIA || c->connector_type == DRM_MODE_CONNECTOR_HDMIB);
        if (hdmi && c->connection == DRM_MODE_CONNECTED && c->count_modes > 0) conn = c;
        else drmModeFreeConnector(c);
    }
    const drmModeModeInfo *mode = conn ? pick_mode(conn) : nullptr;
    if (!mode) {
        err = "No TV on the HDMI port";
        if (conn) drmModeFreeConnector(conn);
        drmModeFreeResources(res);
        close();
        return false;
    }
    drmModeModeInfo m = *mode;
    conn_ = conn->connector_id;
    // The CRTC: the one the port uses now, else the first it can.
    uint32_t possible = 0;
    if (conn->encoder_id) {
        if (drmModeEncoder *e = drmModeGetEncoder(fd_, conn->encoder_id)) {
            crtc_ = e->crtc_id;
            possible = e->possible_crtcs;
            drmModeFreeEncoder(e);
        }
    }
    for (int i = 0; i < conn->count_encoders && !crtc_; i++) {
        if (drmModeEncoder *e = drmModeGetEncoder(fd_, conn->encoders[i])) {
            possible = e->possible_crtcs;
            for (int k = 0; k < res->count_crtcs; k++)
                if (possible & (1u << k)) {
                    crtc_ = res->crtcs[k];
                    break;
                }
            drmModeFreeEncoder(e);
        }
    }
    int crtc_index = -1;
    for (int k = 0; k < res->count_crtcs; k++)
        if (res->crtcs[k] == crtc_) crtc_index = k;
    drmModeFreeConnector(conn);
    drmModeFreeResources(res);
    if (!crtc_ || crtc_index < 0) {
        err = "The HDMI port has no display controller free";
        close();
        return false;
    }
    // A YUV layer over the screen, on this controller.
    if (drmModePlaneRes *pr = drmModeGetPlaneResources(fd_)) {
        for (uint32_t i = 0; i < pr->count_planes && !plane_; i++) {
            drmModePlane *pl = drmModeGetPlane(fd_, pr->planes[i]);
            if (!pl) continue;
            bool on_crtc = pl->possible_crtcs & (1u << crtc_index);
            bool yuv = std::find(pl->formats, pl->formats + pl->count_formats, DRM_FORMAT_YUV420) !=
                       pl->formats + pl->count_formats;
            if (on_crtc && yuv && plane_type(fd_, pl->plane_id) == DRM_PLANE_TYPE_OVERLAY) plane_ = pl->plane_id;
            drmModeFreePlane(pl);
        }
        drmModeFreePlaneResources(pr);
    }
    if (!plane_) {
        err = "The HDMI display can't show video layers";
        close();
        return false;
    }
    // Black under the picture, at the TV's size.
    if (!make_dumb(m.hdisplay, m.vdisplay, 16, black_) ||
        drmModeAddFB(fd_, m.hdisplay, m.vdisplay, 16, 16, black_.pitch, black_.handle, &black_.fb) != 0) {
        err = "Not enough video memory for the TV";
        close();
        return false;
    }
    memset(black_.map, 0, black_.size);
    saved_crtc_ = drmModeGetCrtc(fd_, crtc_);
    if (drmModeSetCrtc(fd_, crtc_, black_.fb, 0, 0, &conn_, 1, &m) != 0) {
        int e = errno;
        err = e == EACCES || e == EPERM || e == EBUSY
                  ? "The TV is in use by another program, such as the Desktop"
                  : std::string("The TV refused the picture: ") + strerror(e);
        close();
        return false;
    }
    mode_w_ = m.hdisplay;
    mode_h_ = m.vdisplay;
    logf("hdmi: %dx%d@%u", mode_w_, mode_h_, m.vrefresh);
    {
        std::lock_guard<std::mutex> lk(mu_);
        open_ = true;
        quit_ = false;
    }
    thread_ = std::thread([this] { present_loop(); });
    return true;
}

void Hdmi::close() {
    {
        std::unique_lock<std::mutex> lk(mu_);
        open_ = false;
        quit_ = true;
        cv_.notify_all();
        // A frame being copied finishes first: its buffer goes below.
        cv_.wait(lk, [&] { return filling_ == 0; });
    }
    if (thread_.joinable()) thread_.join();
    if (fd_ < 0) return;
    if (plane_) drmModeSetPlane(fd_, plane_, crtc_, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0);
    // Back to what the console showed; closing the card gives it the TV.
    if (auto *c = static_cast<drmModeCrtc *>(saved_crtc_)) {
        if (c->mode_valid && c->buffer_id)
            drmModeSetCrtc(fd_, c->crtc_id, c->buffer_id, c->x, c->y, &conn_, 1, &c->mode);
        drmModeFreeCrtc(c);
        saved_crtc_ = nullptr;
    }
    free_frames();
    free_dumb(black_);
    drmDropMaster(fd_);
    ::close(fd_);
    fd_ = -1;
    crtc_ = conn_ = plane_ = 0;
    mode_w_ = mode_h_ = 0;
}

bool Hdmi::make_frames(int w, int h) {
    free_frames();
    frames_.assign(kFrames, Buf{});
    state_.assign(kFrames, State::Free);
    // One buffer per frame: Y, then U and V at half the pitch. A width of
    // 64s keeps every plane's rows aligned for the display.
    uint32_t aw = (static_cast<uint32_t>(w) + 63) & ~63u;
    uint32_t rows = static_cast<uint32_t>(h) + static_cast<uint32_t>(h) / 2;
    for (auto &b : frames_) {
        if (!make_dumb(aw, rows, 8, b)) return false;
        uint32_t p = b.pitch, hh = static_cast<uint32_t>(h);
        uint32_t handles[4] = {b.handle, b.handle, b.handle, 0};
        uint32_t pitches[4] = {p, p / 2, p / 2, 0};
        uint32_t offsets[4] = {0, p * hh, p * hh + (p / 2) * (hh / 2), 0};
        if (drmModeAddFB2(fd_, static_cast<uint32_t>(w), hh, DRM_FORMAT_YUV420, handles, pitches, offsets, &b.fb, 0) !=
            0)
            return false;
        // Black: Y 16, U and V 128.
        memset(b.map, 16, p * hh);
        memset(b.map + p * hh, 128, b.size - p * hh);
    }
    frame_w_ = w;
    frame_h_ = h;
    return true;
}

void Hdmi::free_frames() {
    for (auto &b : frames_) free_dumb(b);
    frames_.clear();
    state_.clear();
    frame_w_ = frame_h_ = 0;
}

void Hdmi::put(const uint8_t *const data[3], const int linesize[3], int w, int h) {
    if (w <= 0 || h <= 0 || (w | h) & 1) return;
    std::unique_lock<std::mutex> lk(mu_);
    if (!open_) return;
    if (w != frame_w_ || h != frame_h_) {
        // A new size: only at the start, or when the PC changes it. Wait
        // for the display to let go of the old frames.
        cv_.wait(lk, [&] {
            return !open_ || std::none_of(state_.begin(), state_.end(), [](State s) { return s == State::Presenting; });
        });
        if (!open_) return;
        if (plane_) drmModeSetPlane(fd_, plane_, crtc_, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0);
        if (!make_frames(w, h)) {
            logf("hdmi: no video memory for %dx%d frames", w, h);
            free_frames();
            open_ = false; // the panel's info stays; the TV shows black
            return;
        }
    }
    auto it = std::find(state_.begin(), state_.end(), State::Free);
    if (it == state_.end()) it = std::find(state_.begin(), state_.end(), State::Ready); // drop the older
    if (it == state_.end()) return;
    size_t i = static_cast<size_t>(it - state_.begin());
    state_[i] = State::Filling;
    filling_++;
    Buf &b = frames_[i];
    lk.unlock();

    size_t p = b.pitch, hw = static_cast<size_t>(w) / 2;
    uint8_t *y = b.map, *u = b.map + p * static_cast<size_t>(h), *v = u + (p / 2) * static_cast<size_t>(h / 2);
    for (int r = 0; r < h; r++)
        memcpy(y + static_cast<size_t>(r) * p, data[0] + static_cast<ptrdiff_t>(r) * linesize[0], static_cast<size_t>(w));
    for (int r = 0; r < h / 2; r++) {
        memcpy(u + static_cast<size_t>(r) * (p / 2), data[1] + static_cast<ptrdiff_t>(r) * linesize[1], hw);
        memcpy(v + static_cast<size_t>(r) * (p / 2), data[2] + static_cast<ptrdiff_t>(r) * linesize[2], hw);
    }

    lk.lock();
    filling_--;
    for (auto &s : state_)
        if (s == State::Ready) s = State::Free; // never shown: a newer one came
    state_[i] = State::Ready;
    cv_.notify_all();
}

void Hdmi::present_loop() {
    std::unique_lock<std::mutex> lk(mu_);
    for (;;) {
        cv_.wait(lk, [&] { return quit_ || std::find(state_.begin(), state_.end(), State::Ready) != state_.end(); });
        if (quit_) break;
        size_t i = static_cast<size_t>(std::find(state_.begin(), state_.end(), State::Ready) - state_.begin());
        state_[i] = State::Presenting;
        uint32_t fb = frames_[i].fb;
        Place pl = place(frame_w_, frame_h_, mode_w_, mode_h_, fill_);
        lk.unlock();
        // Waits for the TV's refresh: here, not in the decoder.
        int r = drmModeSetPlane(fd_, plane_, crtc_, fb, 0, pl.dx, pl.dy, static_cast<uint32_t>(pl.dw),
                                static_cast<uint32_t>(pl.dh), static_cast<uint32_t>(pl.sx) << 16,
                                static_cast<uint32_t>(pl.sy) << 16, static_cast<uint32_t>(pl.sw) << 16,
                                static_cast<uint32_t>(pl.sh) << 16);
        lk.lock();
        if (r != 0) {
            static bool told = false;
            if (!told) logf("hdmi: the display refused a frame: %s", strerror(errno));
            told = true;
            if (i < state_.size()) state_[i] = State::Free;
        } else if (i < state_.size()) {
            for (auto &s : state_)
                if (s == State::Shown) s = State::Free;
            state_[i] = State::Shown;
        }
        cv_.notify_all();
    }
}

} // namespace mz
