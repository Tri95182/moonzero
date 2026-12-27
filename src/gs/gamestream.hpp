// moonzero-gs: the GameStream HTTP API: who the PC is, pairing, its apps,
// and starting or quitting a stream.
//
// Copyright (C) 2026 Tri Nguyen
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "http.hpp"
#include "util.hpp"
#include "xml.hpp"

#include <Limelight.h>

#include <optional>
#include <string>
#include <vector>

namespace mz {

// This device as the PCs know it: a certificate, its key and an id. Kept
// in ~/.config/moonzero/client, readable only by the user.
struct Identity {
    std::string cert_pem;
    std::string key_pem;
    std::string unique_id; // 16 hex digits

    // Loads it; with `create`, makes it first if there is none.
    static std::optional<Identity> load(bool create, std::string &err);
};

struct ServerInfo {
    std::string hostname;
    std::string uniqueid; // the PC's own, to tell one PC on two addresses
    std::string app_version;
    std::string gfe_version;
    std::string state;
    bool paired = false;
    bool nvidia = false; // GeForce Experience rather than Sunshine
    int current_game = 0;
    int codec_support = SCM_H264;
    uint16_t https_port = 47984;
};

struct App {
    int id = 0;
    std::string title;
};

class Host {
public:
    explicit Host(Address a);

    // The pinned certificate, if this device is paired with the PC.
    bool load_pin();
    bool has_pin() const { return !pin_.empty(); }
    bool save_pin(const std::string &pem);
    void forget_pin();

    // /serverinfo over HTTP: always answers, but can't tell if we're paired.
    std::optional<ServerInfo> info_http(std::string &err);
    // /serverinfo over HTTPS with our certificate: says if we're paired.
    // `rejected` is set when the PC no longer accepts us.
    std::optional<ServerInfo> info_https(const Identity &me, std::string &err, bool &rejected);

    // Runs pairing with `pin`, the PIN the user types on the PC. Blocks
    // until the user types it there, or it fails.
    bool pair(const Identity &me, const ServerInfo &si, const std::string &pin, std::string &err);

    std::optional<std::vector<App>> apps(const Identity &me, std::string &err, bool &rejected);

    // /launch or /resume. Fills `rtsp_url` and the input keys in `cfg`.
    bool launch(const Identity &me, const ServerInfo &si, int app_id, bool pc_audio,
                STREAM_CONFIGURATION &cfg, std::string &rtsp_url, std::string &err);

    bool quit_app(const Identity &me, std::string &err);

    const Address &address() const { return addr_; }
    // The IP address the last request reached, for a phone to find the
    // PC's web page by.
    const std::string &peer() const { return peer_; }

private:
    std::string peer_;
    HttpResponse get(bool https, const std::string &path, const Identity *me,
                     uint32_t timeout_ms = 10000);
    std::string pin_path() const;

    Address addr_;
    uint16_t https_port_ = 47984;
    std::string pin_;
};

// The text to show for a failed GameStream answer.
std::string describe_status(const xml::Status &s);

} // namespace mz
