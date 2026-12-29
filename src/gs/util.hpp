// moonzero-gs: small helpers shared by every part of the helper.
//
// Copyright (C) 2026 Tri Nguyen
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace mz {

// One line to the app: "mz <verb> <args>". The app reads these from the
// helper's stdout; anything else the helper prints is only a log line.
void say(std::string_view verb, std::string_view args = {});
// A log line for the journal. Never the user's data.
void logf(const char *fmt, ...) __attribute__((format(printf, 1, 2)));

std::string hex(const uint8_t *p, size_t n);
std::string random_hex(size_t bytes);
std::string random_uuid();

// Files. write_private writes a temp file beside `path` with mode 0600,
// then renames it over `path`, so a crash leaves the old file whole.
std::optional<std::string> read_file(const std::string &path);
bool write_private(const std::string &path, std::string_view data);
bool make_dirs(const std::string &path, int mode);

// ~/.config/moonzero, or $XDG_CONFIG_HOME/moonzero.
std::string config_dir();

// A host address as a file name: letters, digits, '.', '-', '_' and ':'.
std::string host_key(std::string_view address);

// One line safe to print: no tabs or line breaks, at most `max` bytes.
std::string one_line(std::string_view s, size_t max = 200);

// "host", "host:port" or "[v6]:port" split into host and port.
struct Address {
    std::string host;      // as the user typed it: pins are kept by it
    uint16_t port = 47989;
    std::string connect;   // where to connect, if not `host`: a NAME.local
                           // that only multicast DNS could find
    std::string pin;       // "host:port" the certificate is kept by, if this
                           // is another address of a PC paired by that one
    const std::string &dial() const { return connect.empty() ? host : connect; }
};
std::optional<Address> parse_address(std::string_view s);

int64_t now_ms();
// The same clock in microseconds.
int64_t now_us();

// Moonlight's log lines, to stderr (the journal), never to stdout where
// the app reads answers.
void moonlight_log(const char *fmt, ...) __attribute__((format(printf, 1, 2)));

} // namespace mz
