// moonzero-gs: a built-in test clip (testclip.cpp).
//
// Copyright (C) 2026 Tri Nguyen
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <cstddef>
#include <cstdint>
#include <utility>
#include <vector>

namespace mz {

constexpr int kTestClipWidth = 1920, kTestClipHeight = 1080, kTestClipFps = 30;

// The clip's 30 frames, each an access unit in Annex B; the first is a key
// frame with SPS and PPS.
std::vector<std::pair<const uint8_t *, size_t>> test_clip();

} // namespace mz
