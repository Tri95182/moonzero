// moonzero-gs: the panel, as the launcher gives it.
//
// The rules: open $LV_LINUX_FBDEV_DEVICE, or /dev/fb_lcd, and ask the
// driver for the size and the row stride. Never fb0 or fb1 by number.
//
// Copyright (C) 2026 Tri Nguyen
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>

namespace mz {

class Screen {
public:
    ~Screen();
    // The device's framebuffer. `test_path` with `w`x`h` writes a plain
    // file of RGB565 pixels instead, for tests on a PC.
    bool open(std::string &err);
    bool open_file(const std::string &path, int w, int h, std::string &err);

    int width() const { return w_; }
    int height() const { return h_; }
    // Copies a whole frame of w*h pixels to the panel, row by row.
    void put(const uint16_t *px);
    // Copies only rows y0 to y1 (exclusive).
    void put_rows(const uint16_t *px, int y0, int y1);

private:
    int fd_ = -1;
    uint8_t *map_ = nullptr;
    size_t map_len_ = 0;
    int w_ = 0, h_ = 0;
    size_t stride_ = 0; // bytes
    bool file_ = false;
};

} // namespace mz
