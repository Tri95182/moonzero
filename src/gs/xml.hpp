// moonzero-gs: just enough XML for GameStream's answers.
//
// The host's answers are flat: a <root> with a status code, holding
// simple elements, and for the app list a run of <App> elements.
//
// Copyright (C) 2026 Tri Nguyen
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace mz::xml {

// The first <name>...</name> in `doc`, unescaped.
std::optional<std::string> text(std::string_view doc, std::string_view name);

// Every <name>...</name> block, raw, for lists such as <App>.
std::vector<std::string_view> blocks(std::string_view doc, std::string_view name);

// The root's status_code (200 if it says none) and status_message.
struct Status {
    int code = 0;
    std::string message;
};
std::optional<Status> root_status(std::string_view doc);

std::string unescape(std::string_view s);

} // namespace mz::xml
