// Copyright (C) 2026 Tri Nguyen
// SPDX-License-Identifier: GPL-3.0-or-later
#include "screen.hpp"

#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <linux/fb.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <unistd.h>

namespace mz {

Screen::~Screen() {
    if (map_) {
        if (file_) msync(map_, map_len_, MS_SYNC);
        munmap(map_, map_len_);
    }
    if (fd_ >= 0) close(fd_);
}

bool Screen::open(std::string &err) {
    const char *env = getenv("LV_LINUX_FBDEV_DEVICE");
    if (!env || !env[0]) env = getenv("APPLAUNCH_LINUX_FBDEV_DEVICE");
    std::string path = (env && env[0]) ? env : "/dev/fb_lcd";
    fd_ = ::open(path.c_str(), O_RDWR | O_CLOEXEC);
    if (fd_ < 0) {
        err = "Can't open the screen";
        return false;
    }
    fb_var_screeninfo v{};
    fb_fix_screeninfo f{};
    if (ioctl(fd_, FBIOGET_VSCREENINFO, &v) != 0 || ioctl(fd_, FBIOGET_FSCREENINFO, &f) != 0) {
        err = "The screen didn't say its size";
        return false;
    }
    if (v.bits_per_pixel != 16) {
        err = "The screen isn't 16-bit colour";
        return false;
    }
    w_ = static_cast<int>(v.xres);
    h_ = static_cast<int>(v.yres);
    stride_ = f.line_length;
    map_len_ = f.smem_len ? f.smem_len : stride_ * static_cast<size_t>(h_);
    if (map_len_ < stride_ * static_cast<size_t>(h_)) map_len_ = stride_ * static_cast<size_t>(h_);
    void *m = mmap(nullptr, map_len_, PROT_READ | PROT_WRITE, MAP_SHARED, fd_, 0);
    if (m == MAP_FAILED) {
        err = "Can't draw on the screen";
        return false;
    }
    map_ = static_cast<uint8_t *>(m);
    return w_ > 0 && h_ > 0;
}

bool Screen::open_file(const std::string &path, int w, int h, std::string &err) {
    file_ = true;
    w_ = w;
    h_ = h;
    stride_ = static_cast<size_t>(w) * 2;
    map_len_ = stride_ * static_cast<size_t>(h);
    fd_ = ::open(path.c_str(), O_RDWR | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
    if (fd_ < 0 || ftruncate(fd_, static_cast<off_t>(map_len_)) != 0) {
        err = "Can't write " + path;
        return false;
    }
    void *m = mmap(nullptr, map_len_, PROT_READ | PROT_WRITE, MAP_SHARED, fd_, 0);
    if (m == MAP_FAILED) {
        err = "Can't map " + path;
        return false;
    }
    map_ = static_cast<uint8_t *>(m);
    return true;
}

void Screen::put(const uint16_t *px) { put_rows(px, 0, h_); }

void Screen::put_rows(const uint16_t *px, int y0, int y1) {
    if (!map_) return;
    size_t row = static_cast<size_t>(w_) * 2;
    for (int y = y0; y < y1; y++)
        memcpy(map_ + static_cast<size_t>(y) * stride_, px + static_cast<size_t>(y) * static_cast<size_t>(w_), row);
}

} // namespace mz
