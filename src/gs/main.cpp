// moonzero-gs: moonzero's helper. It does the network work for the app,
// one job at a time, and the stream itself:
//
//   moonzero-gs info   --host ADDR          is the PC there, and are we paired
//   moonzero-gs pair   --host ADDR --pin N  pair, the user typing N on the PC
//   moonzero-gs apps   --host ADDR          the PC's apps
//   moonzero-gs quit   --host ADDR          quit the app running on the PC
//   moonzero-gs forget --host ADDR          forget the PC's certificate
//   moonzero-gs stream --host ADDR --app ID [--size WxH] [--fps N]
//                      [--bitrate KBPS] [--fit fill|whole] [--sound 1|0]
//                      [--pc-sound 1|0] [--mode keyboard|mouse] [--keys-fd N]
//
// It answers in lines on stdout that start with "mz ", which the app
// reads; everything else it prints is a log line. It runs as the app's
// child, and the app sends it SIGTERM when the user leaves.
//
// Copyright (C) 2026 Tri Nguyen
// SPDX-License-Identifier: GPL-3.0-or-later
#include "gamestream.hpp"
#include "stream.hpp"
#include "util.hpp"

#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <string>
#include <sys/stat.h>

using namespace mz;

namespace {

int usage() {
    fprintf(stderr,
            "usage: moonzero-gs info|pair|apps|quit|forget|stream --host ADDR [options]\n"
            "  pair:   --pin NNNN\n"
            "  stream: --app ID [--size 640x360] [--fps 30] [--bitrate KBPS]\n"
            "          [--fit fill|whole] [--sound 1|0] [--pc-sound 1|0]\n"
            "          [--mode keyboard|mouse] [--keys-fd N]\n");
    return 2;
}

bool parse_size(const std::string &s, int &w, int &h) {
    if (sscanf(s.c_str(), "%dx%d", &w, &h) != 2) return false;
    return w >= 64 && h >= 64 && w <= 3840 && h <= 2160;
}

bool digits(const std::string &s) {
    if (s.empty()) return false;
    for (char c : s)
        if (c < '0' || c > '9') return false;
    return true;
}

int cmd_info(Host &host) {
    std::string err;
    auto si = host.info_http(err);
    if (!si) {
        say("online", "0");
        say("error", one_line(err));
        return 1;
    }
    say("online", "1");
    say("host", one_line(si->hostname, 64));
    int running = si->current_game;
    std::string paired = "0";
    auto me = Identity::load(false, err);
    if (me && host.load_pin()) {
        bool rejected = false;
        auto sec = host.info_https(*me, err, rejected);
        if (sec) {
            paired = sec->paired ? "1" : "0";
            running = sec->current_game;
        } else if (!rejected) {
            paired = "?"; // the PC was there a moment ago: keep what the app knew
        }
    }
    say("paired", paired);
    say("running", std::to_string(running));
    return 0;
}

int cmd_pair(Host &host, const std::string &pin) {
    if (pin.size() != 4 || !digits(pin)) {
        say("error", "The PIN must be 4 digits");
        return 2;
    }
    std::string err;
    auto si = host.info_http(err);
    if (!si) {
        say("error", one_line(err));
        return 1;
    }
    say("host", one_line(si->hostname, 64));
    auto me = Identity::load(false, err);
    if (!me) {
        say("stage", "Making this device's key");
        me = Identity::load(true, err);
        if (!me) {
            say("error", one_line(err));
            return 1;
        }
    }
    if (!host.pair(*me, *si, pin, err)) {
        say("error", one_line(err));
        return 1;
    }
    say("paired", "1");
    return 0;
}

int cmd_apps(Host &host) {
    std::string err;
    auto me = Identity::load(false, err);
    if (!me || !host.load_pin()) {
        say("unpaired");
        say("error", "Pair with this PC first");
        return 1;
    }
    bool rejected = false;
    auto si = host.info_https(*me, err, rejected);
    if (!si) {
        if (rejected) say("unpaired");
        say("error", one_line(err));
        return 1;
    }
    say("host", one_line(si->hostname, 64));
    if (!si->paired) {
        say("unpaired");
        say("error", "This PC no longer knows this device. Pair again");
        return 1;
    }
    auto apps = host.apps(*me, err, rejected);
    if (!apps) {
        if (rejected) say("unpaired");
        say("error", one_line(err));
        return 1;
    }
    for (const auto &a : *apps) say("app", std::to_string(a.id) + "\t" + a.title);
    say("running", std::to_string(si->current_game));
    say("done");
    return 0;
}

int cmd_quit(Host &host) {
    std::string err;
    auto me = Identity::load(false, err);
    if (!me || !host.load_pin()) {
        say("error", "Pair with this PC first");
        return 1;
    }
    bool rejected = false;
    if (!host.info_https(*me, err, rejected)) {
        if (rejected) say("unpaired");
        say("error", one_line(err));
        return 1;
    }
    if (!host.quit_app(*me, err)) {
        say("error", one_line(err));
        return 1;
    }
    say("quit");
    return 0;
}

} // namespace

int main(int argc, char **argv) {
    // Everything this helper writes is the user's alone: keys and pins.
    umask(077);
    signal(SIGPIPE, SIG_IGN);
    setvbuf(stdout, nullptr, _IOLBF, 0);
    LiSetLoggingCallback(moonlight_log);
    if (argc < 2) return usage();
    std::string cmd = argv[1];
    std::map<std::string, std::string> opt;
    for (int i = 2; i < argc; i++) {
        std::string a = argv[i];
        if (a.rfind("--", 0) != 0 || i + 1 >= argc) return usage();
        opt[a.substr(2)] = argv[++i];
    }
    auto addr = parse_address(opt["host"]);
    if (!addr) {
        say("error", "That isn't an address: use the PC's IP address or name");
        return 2;
    }
    Host host(*addr);

    if (cmd == "info") return cmd_info(host);
    if (cmd == "pair") return cmd_pair(host, opt["pin"]);
    if (cmd == "apps") return cmd_apps(host);
    if (cmd == "quit") return cmd_quit(host);
    if (cmd == "forget") {
        host.forget_pin();
        say("forgot");
        return 0;
    }
    if (cmd == "stream") {
        StreamOptions o;
        o.addr = *addr;
        if (!digits(opt["app"])) return usage();
        o.app_id = atoi(opt["app"].c_str());
        if (opt.count("size") && !parse_size(opt["size"], o.width, o.height)) return usage();
        if (opt.count("fps")) o.fps = atoi(opt["fps"].c_str());
        if (o.fps < 10 || o.fps > 120) o.fps = 30;
        if (opt.count("bitrate")) o.bitrate = atoi(opt["bitrate"].c_str());
        o.fit = opt["fit"] == "whole" ? Fit::Whole : Fit::Fill;
        o.sound = opt.count("sound") ? opt["sound"] != "0" : true;
        o.pc_sound = opt["pc-sound"] == "1";
        o.mode = opt["mode"] == "mouse" ? Input::Mode::Mouse : Input::Mode::Keyboard;
        o.keys_fd = opt.count("keys-fd") ? atoi(opt["keys-fd"].c_str()) : -1;
        if (opt.count("fb-file")) {
            o.fb_file = opt["fb-file"];
            if (opt.count("fb-size") && !parse_size(opt["fb-size"], o.fb_w, o.fb_h)) return usage();
        }
        return run_stream(o);
    }
    return usage();
}
