// moonzero-gs: the stream on a TV (hdmi.hpp).
//
// Copyright (C) 2026 Tri Nguyen
// SPDX-License-Identifier: GPL-3.0-or-later
#include "hdmi.hpp"

#include "util.hpp"

#include <drm_fourcc.h>
#include <xf86drm.h>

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
// Mode choice leaves this much of vc4's budget spare.
constexpr uint64_t kLoadMargin = 12000000;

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

bool has_yuv420(const drmModePlane *pl) {
    return std::find(pl->formats, pl->formats + pl->count_formats, DRM_FORMAT_YUV420) != pl->formats + pl->count_formats;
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

uint64_t Hdmi::video_load(int w, int h, int hz) {
    // vc4_plane_calc_load(): the screen area once a colour plane, times
    // the refresh, halved for a scaled layer.
    return 3ull * static_cast<uint64_t>(w) * static_cast<uint64_t>(h) * static_cast<uint64_t>(hz) / 2;
}

std::vector<drmModeModeInfo> Hdmi::modes_to_try(const drmModeModeInfo *modes, int count) {
    std::vector<drmModeModeInfo> ok;
    for (int i = 0; i < count; i++) {
        const drmModeModeInfo &m = modes[i];
        if (m.hdisplay > 1920 || (m.flags & DRM_MODE_FLAG_INTERLACE) || m.hdisplay < 320) continue;
        if (video_load(m.hdisplay, m.vdisplay, static_cast<int>(m.vrefresh)) > kLoadLimit - kLoadMargin) continue;
        ok.push_back(m);
    }
    // The TV's own mode first, then the biggest, then the quickest.
    std::stable_sort(ok.begin(), ok.end(), [](const drmModeModeInfo &a, const drmModeModeInfo &b) {
        bool pa = a.type & DRM_MODE_TYPE_PREFERRED, pb = b.type & DRM_MODE_TYPE_PREFERRED;
        if (pa != pb) return pa;
        long aa = static_cast<long>(a.hdisplay) * a.vdisplay, ab = static_cast<long>(b.hdisplay) * b.vdisplay;
        if (aa != ab) return aa > ab;
        return a.vrefresh > b.vrefresh;
    });
    return ok;
}

bool Hdmi::is_open() const {
    std::lock_guard<std::mutex> lk(mu_);
    return open_;
}

std::string Hdmi::status() const {
    if (!mode_w_) return "";
    std::string s = "TV " + std::to_string(mode_w_) + "X" + std::to_string(mode_h_) + " " +
                    std::to_string(mode_hz_) + "HZ";
    int e = error_.load();
    if (e && !shown_count_.load()) s += " - NO PICTURE: ERR " + std::to_string(e);
    return s;
}

void Hdmi::changed() {
    if (on_change_) on_change_();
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
    shown_count_ = 0;
    error_ = 0;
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
    if (conn) modes_ = modes_to_try(conn->modes, conn->count_modes);
    if (modes_.empty()) {
        err = conn ? "The TV offers no mode this device can drive" : "No TV on the HDMI port";
        if (conn) drmModeFreeConnector(conn);
        drmModeFreeResources(res);
        close();
        return false;
    }
    conn_ = conn->connector_id;
    // The CRTC: the one the port uses now, else the first it can.
    if (conn->encoder_id) {
        if (drmModeEncoder *e = drmModeGetEncoder(fd_, conn->encoder_id)) {
            crtc_ = e->crtc_id;
            drmModeFreeEncoder(e);
        }
    }
    for (int i = 0; i < conn->count_encoders && !crtc_; i++) {
        if (drmModeEncoder *e = drmModeGetEncoder(fd_, conn->encoders[i])) {
            for (int k = 0; k < res->count_crtcs; k++)
                if (e->possible_crtcs & (1u << k)) {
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
    // The layer for the video: the screen's main one if it takes YUV, so
    // nothing else costs the display hardware; else one over it.
    uint32_t overlay = 0;
    if (drmModePlaneRes *pr = drmModeGetPlaneResources(fd_)) {
        for (uint32_t i = 0; i < pr->count_planes; i++) {
            drmModePlane *pl = drmModeGetPlane(fd_, pr->planes[i]);
            if (!pl) continue;
            if ((pl->possible_crtcs & (1u << crtc_index)) && has_yuv420(pl)) {
                uint64_t t = plane_type(fd_, pl->plane_id);
                if (t == DRM_PLANE_TYPE_PRIMARY && !plane_) plane_ = pl->plane_id;
                if (t == DRM_PLANE_TYPE_OVERLAY && !overlay) overlay = pl->plane_id;
            }
            drmModeFreePlane(pl);
        }
        drmModeFreePlaneResources(pr);
    }
    primary_ = plane_ != 0;
    if (!plane_) plane_ = overlay;
    if (!plane_) {
        err = "The HDMI display can't show video layers";
        close();
        return false;
    }
    // Black at the biggest mode to try, to light the TV up with.
    const drmModeModeInfo &m = modes_[0];
    if (!make_dumb(m.hdisplay, m.vdisplay, 16, black_) ||
        drmModeAddFB(fd_, m.hdisplay, m.vdisplay, 16, 16, black_.pitch, black_.handle, &black_.fb) != 0) {
        err = "Not enough video memory for the TV";
        close();
        return false;
    }
    memset(black_.map, 0, black_.size);
    saved_crtc_ = drmModeGetCrtc(fd_, crtc_);
    drmModeModeInfo mode = m;
    if (drmModeSetCrtc(fd_, crtc_, black_.fb, 0, 0, &conn_, 1, &mode) != 0) {
        int e = errno;
        err = e == EACCES || e == EPERM || e == EBUSY
                  ? "The TV is in use by another program, such as the Desktop"
                  : std::string("The TV refused the picture: ") + strerror(e);
        close();
        return false;
    }
    mode_i_ = 0;
    mode_w_ = m.hdisplay;
    mode_h_ = m.vdisplay;
    mode_hz_ = static_cast<int>(m.vrefresh);
    logf("hdmi: %dx%d@%d, the video on the %s layer", mode_w_, mode_h_, mode_hz_, primary_ ? "main" : "top");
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
    if (plane_ && !primary_) drmModeSetPlane(fd_, plane_, crtc_, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0);
    // Back to what the console showed; closing the card gives it the TV.
    if (saved_crtc_) {
        if (saved_crtc_->mode_valid && saved_crtc_->buffer_id)
            drmModeSetCrtc(fd_, saved_crtc_->crtc_id, saved_crtc_->buffer_id, saved_crtc_->x, saved_crtc_->y, &conn_,
                           1, &saved_crtc_->mode);
        drmModeFreeCrtc(saved_crtc_);
        saved_crtc_ = nullptr;
    }
    // The decoder's pictures go back to it, and their framebuffers go.
    std::vector<std::function<void()>> later;
    {
        std::lock_guard<std::mutex> lk(mu_);
        drop(ready_, later);
        drop(presenting_, later);
        drop(shown_, later);
    }
    for (auto &kv : shared_) {
        drmModeRmFB(fd_, kv.second.fb);
        drm_gem_close gc{};
        gc.handle = kv.second.handle;
        drmIoctl(fd_, DRM_IOCTL_GEM_CLOSE, &gc);
    }
    shared_.clear();
    for (auto &f : later) f();
    free_frames();
    free_dumb(black_);
    drmDropMaster(fd_);
    ::close(fd_);
    fd_ = -1;
    crtc_ = conn_ = plane_ = 0;
    primary_ = false;
    modes_.clear();
    mode_w_ = mode_h_ = mode_hz_ = 0;
}

// The layer shows black: before the first frame of a new size, whose
// buffers replace the old.
void Hdmi::show_black() {
    if (!plane_) return;
    if (primary_) {
        drmModeSetPlane(fd_, plane_, crtc_, black_.fb, 0, 0, 0, static_cast<uint32_t>(mode_w_),
                        static_cast<uint32_t>(mode_h_), 0, 0, static_cast<uint32_t>(mode_w_) << 16,
                        static_cast<uint32_t>(mode_h_) << 16);
    } else {
        drmModeSetPlane(fd_, plane_, crtc_, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0);
    }
}

// The display refused the layout: the next smaller mode, if any.
bool Hdmi::next_mode() {
    while (++mode_i_ < modes_.size()) {
        drmModeModeInfo m = modes_[mode_i_];
        if (m.hdisplay >= mode_w_ && m.vdisplay >= mode_h_) continue; // no smaller
        if (drmModeSetCrtc(fd_, crtc_, black_.fb, 0, 0, &conn_, 1, &m) != 0) continue;
        mode_w_ = m.hdisplay;
        mode_h_ = m.vdisplay;
        mode_hz_ = static_cast<int>(m.vrefresh);
        logf("hdmi: the display refused that; trying %dx%d@%d", mode_w_, mode_h_, mode_hz_);
        return true;
    }
    return false;
}

bool Hdmi::make_frames(int w, int h) {
    free_frames();
    frames_.assign(kFrames, Buf{});
    busy_.assign(kFrames, false);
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
    busy_.clear();
    frame_w_ = frame_h_ = 0;
}

void Hdmi::drop(std::optional<Item> &it, std::vector<std::function<void()>> &later) {
    if (!it) return;
    if (it->own >= 0 && static_cast<size_t>(it->own) < busy_.size()) busy_[static_cast<size_t>(it->own)] = false;
    if (it->done) later.push_back(std::move(it->done));
    it.reset();
}

void Hdmi::set_ready(Item it, std::vector<std::function<void()>> &later) {
    drop(ready_, later); // never shown: a newer one came
    ready_ = std::move(it);
    cv_.notify_all();
}

void Hdmi::put(const uint8_t *const data[3], const int linesize[3], int w, int h) {
    if (w <= 0 || h <= 0 || (w | h) & 1) return;
    std::vector<std::function<void()>> later;
    std::unique_lock<std::mutex> lk(mu_);
    if (!open_) return;
    if (w != frame_w_ || h != frame_h_) {
        // A new size: at the start, or when the PC or the decoder
        // changes it. Our old buffers go once the TV lets go of them.
        cv_.wait(lk, [&] { return !open_ || !presenting_; });
        if (!open_) return;
        show_black();
        drop(shown_, later);
        if (ready_ && ready_->own >= 0) drop(ready_, later);
        if (!make_frames(w, h)) {
            logf("hdmi: no video memory for %dx%d frames", w, h);
            free_frames();
            open_ = false; // the TV stays black; the panel says so
            error_ = ENOMEM;
            lk.unlock();
            for (auto &f : later) f();
            changed();
            return;
        }
    }
    auto it = std::find(busy_.begin(), busy_.end(), false);
    if (it == busy_.end()) return; // the TV is behind: skip this one
    size_t i = static_cast<size_t>(it - busy_.begin());
    busy_[i] = true;
    filling_++;
    Buf &b = frames_[i];
    lk.unlock();
    for (auto &f : later) f();
    later.clear();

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
    if (open_) {
        Item item;
        item.fb = b.fb;
        item.w = w;
        item.h = h;
        item.own = static_cast<int>(i);
        set_ready(std::move(item), later);
    } else {
        busy_[i] = false;
    }
    cv_.notify_all();
    lk.unlock();
    for (auto &f : later) f();
}

bool Hdmi::put_shared(int dmabuf, uint64_t key, int w, int h, int pitch, int rows, std::function<void()> done) {
    if (dmabuf < 0 || w <= 0 || h <= 0 || (w | h) & 1 || pitch <= 0 || rows < h) return false;
    std::vector<std::function<void()>> later;
    std::unique_lock<std::mutex> lk(mu_);
    if (!open_) return false;
    auto sh = shared_.find(key);
    if (sh == shared_.end()) {
        // The decoder's buffer, made a framebuffer once.
        Shared s;
        if (drmPrimeFDToHandle(fd_, dmabuf, &s.handle) != 0) {
            static bool told = false;
            if (!told) logf("hdmi: can't take the decoder's pictures: %s", strerror(errno));
            told = true;
            return false;
        }
        uint32_t p = static_cast<uint32_t>(pitch), r = static_cast<uint32_t>(rows);
        uint32_t handles[4] = {s.handle, s.handle, s.handle, 0};
        uint32_t pitches[4] = {p, p / 2, p / 2, 0};
        uint32_t offsets[4] = {0, p * r, p * r + (p / 2) * (r / 2), 0};
        if (drmModeAddFB2(fd_, static_cast<uint32_t>(w), static_cast<uint32_t>(h), DRM_FORMAT_YUV420, handles, pitches,
                          offsets, &s.fb, 0) != 0) {
            static bool told = false;
            if (!told) logf("hdmi: the display refused the decoder's pictures: %s", strerror(errno));
            told = true;
            drm_gem_close gc{};
            gc.handle = s.handle;
            drmIoctl(fd_, DRM_IOCTL_GEM_CLOSE, &gc);
            return false;
        }
        sh = shared_.emplace(key, s).first;
    }
    Item item;
    item.fb = sh->second.fb;
    item.w = w;
    item.h = h;
    item.done = std::move(done);
    set_ready(std::move(item), later);
    lk.unlock();
    for (auto &f : later) f();
    return true;
}

void Hdmi::present_loop() {
    std::unique_lock<std::mutex> lk(mu_);
    int last_error = 0;
    for (;;) {
        cv_.wait(lk, [&] { return quit_ || ready_.has_value(); });
        if (quit_) break;
        presenting_ = std::move(ready_);
        ready_.reset();
        uint32_t fb = presenting_->fb;
        Place pl = place(presenting_->w, presenting_->h, mode_w_, mode_h_, fill_);
        lk.unlock();
        // Waits for the TV's refresh: here, not in the decoder.
        int r = drmModeSetPlane(fd_, plane_, crtc_, fb, 0, pl.dx, pl.dy, static_cast<uint32_t>(pl.dw),
                                static_cast<uint32_t>(pl.dh), static_cast<uint32_t>(pl.sx) << 16,
                                static_cast<uint32_t>(pl.sy) << 16, static_cast<uint32_t>(pl.sw) << 16,
                                static_cast<uint32_t>(pl.sh) << 16);
        int e = r != 0 ? errno : 0;
        std::vector<std::function<void()>> later;
        bool tell = false;
        lk.lock();
        if (e) {
            drop(presenting_, later);
            if (e != last_error) logf("hdmi: the display refused a frame: %s", strerror(e));
            // Over the display hardware's budget: a smaller mode costs less.
            bool retry = e == ENOSPC && next_mode();
            if (!shown_count_.load() && e != last_error) {
                error_ = e;
                tell = true;
            }
            last_error = retry ? 0 : e;
            if (retry) tell = true; // the mode the panel names
        } else {
            drop(shown_, later);
            shown_ = std::move(presenting_);
            presenting_.reset();
            if (shown_count_++ == 0) {
                error_ = 0;
                tell = true;
            }
        }
        cv_.notify_all();
        lk.unlock();
        for (auto &f : later) f();
        if (tell) changed();
        lk.lock();
    }
}

} // namespace mz
