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
//                      [--pc-sound 1|0] [--mode keyboard|mouse|air]
//                      [--air off|slow|normal|fast] [--hdmi 1|0] [--keys-fd N]
//   moonzero-gs gyro [--seconds N]         in a terminal: is there a gyro, and
//                                          which way the air mouse goes
//   moonzero-gs hdmi [--seconds N] [--fit fill|whole]
//                                          in a terminal: colour bars on a TV,
//                                          as a stream would show them
//
// It answers in lines on stdout that start with "mz ", which the app
// reads; everything else it prints is a log line. It runs as the app's
// child, and the app sends it SIGTERM when the user leaves.
//
// Copyright (C) 2026 Tri Nguyen
// SPDX-License-Identifier: GPL-3.0-or-later
#include "gamestream.hpp"
#include "gyro.hpp"
#include "hdmi.hpp"
#include "stream.hpp"
#include "util.hpp"

#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>
#include <map>
#include <poll.h>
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
            "          [--mode keyboard|mouse|air] [--air off|slow|normal|fast]\n"
            "          [--hdmi 1|0] [--keys-fd N]\n"
            "       moonzero-gs gyro [--seconds 20]\n"
            "       moonzero-gs hdmi [--seconds 15] [--fit fill|whole]\n");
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

// For a terminal on the CardputerZero: finds the gyro and shows where the
// air mouse would move the pointer as the device turns.
int cmd_gyro(int seconds) {
    Gyro g;
    if (!g.open()) {
        printf("No gyro under /sys/bus/iio/devices. The CardputerZero Lite has none.\n");
        return 1;
    }
    printf("Gyro: %s (%s)\n", g.name().c_str(), g.dir().c_str());
    printf("Hold it still for a moment, then turn it left, right, up and down.\n");
    printf("Ctrl+C stops.\n");
    AirMath m;
    m.set_speed(2);
    m.restart();
    int64_t start = now_ms(), last = start, next_line = start + 100;
    int ticks = 0, sx = 0, sy = 0;
    while (now_ms() - start < static_cast<int64_t>(seconds) * 1000) {
        double w[3], a[3];
        if (ticks++ % 8 == 0 && g.read_accel(a)) m.gravity(a);
        if (!g.read_turn(w)) {
            printf("The gyro stopped answering.\n");
            return 1;
        }
        int64_t now = now_ms();
        m.step(w, static_cast<double>(now - last) / 1000, false, sx, sy);
        last = now;
        if (now >= next_line) {
            const double *u = m.up();
            printf("pointer %+5d %+5d %-5s %-4s  turn x %+.2f y %+.2f z %+.2f  up x %+.2f y %+.2f z %+.2f%s\n",
                   sx, sy, sx < -2 ? "left" : sx > 2 ? "right" : "", sy < -2 ? "up" : sy > 2 ? "down" : "",
                   w[0], w[1], w[2], u[0], u[1], u[2], m.calibrated() ? "" : "  (hold still)");
            sx = sy = 0;
            next_line += 100;
        }
        poll(nullptr, 0, 12);
    }
    return 0;
}

// For a terminal on the CardputerZero, with no stream running: colour
// bars and a moving square on the TV, through the stream's own path, and
// what the display did with them.
int cmd_hdmi(int seconds, bool fill) {
    Hdmi h;
    std::string err;
    if (!h.open(fill, err)) {
        printf("%s.\n", err.c_str());
        return 1;
    }
    printf("TV: %dx%d at %d Hz, the video on the %s layer.\n", h.width(), h.height(), h.refresh(),
           h.on_primary() ? "main" : "top");
    printf("Colour bars for %d s. Ctrl+C stops.\n", seconds);
    const int W = 640, H = 360;
    std::vector<uint8_t> y(W * H), u(W * H / 4), v(W * H / 4);
    // White, yellow, cyan, green, magenta, red, blue, black, in YUV.
    static const uint8_t bars[8][3] = {{235, 128, 128}, {210, 16, 146}, {170, 166, 16}, {145, 54, 34},
                                       {106, 202, 222}, {81, 90, 240},  {41, 240, 110}, {16, 128, 128}};
    int64_t start = now_ms(), next_line = start + 1000;
    int sent = 0, w0 = h.width();
    while (now_ms() - start < static_cast<int64_t>(seconds) * 1000) {
        int bx = (sent * 6) % (W - 64);
        for (int r = 0; r < H; r++)
            for (int c = 0; c < W; c++) {
                bool square = r >= 148 && r < 212 && c >= bx && c < bx + 64;
                const uint8_t *b = square ? bars[0] : bars[c * 8 / W];
                y[static_cast<size_t>(r * W + c)] = b[0];
                if (!(r & 1) && !(c & 1)) {
                    u[static_cast<size_t>((r / 2) * (W / 2) + c / 2)] = b[1];
                    v[static_cast<size_t>((r / 2) * (W / 2) + c / 2)] = b[2];
                }
            }
        const uint8_t *planes[3] = {y.data(), u.data(), v.data()};
        const int lines[3] = {W, W / 2, W / 2};
        h.put(planes, lines, W, H);
        sent++;
        if (now_ms() >= next_line) {
            if (h.width() != w0) {
                printf("TV: now %dx%d at %d Hz.\n", h.width(), h.height(), h.refresh());
                w0 = h.width();
            }
            int e = h.error();
            printf("frames sent %d, shown %d%s%s\n", sent, h.shown(), e ? ", refused: " : "", e ? strerror(e) : "");
            next_line += 1000;
        }
        poll(nullptr, 0, 33);
    }
    bool ok = h.shown() > 0;
    printf(ok ? "The TV showed the bars.\n" : "The TV showed nothing: the display refused every frame.\n");
    return ok ? 0 : 1;
}

int air_speed(const std::string &s) {
    if (s == "off") return 0;
    if (s == "slow") return 1;
    if (s == "fast") return 3;
    return 2;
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
    if (cmd == "gyro") return cmd_gyro(opt.count("seconds") ? std::max(1, atoi(opt["seconds"].c_str())) : 20);
    if (cmd == "hdmi")
        return cmd_hdmi(opt.count("seconds") ? std::max(1, atoi(opt["seconds"].c_str())) : 15, opt["fit"] != "whole");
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
        o.mode = opt["mode"] == "mouse" ? Input::Mode::Mouse
                 : opt["mode"] == "air" ? Input::Mode::Air
                                        : Input::Mode::Keyboard;
        o.air = air_speed(opt["air"]);
        o.hdmi = opt["hdmi"] == "1";
        o.keys_fd = opt.count("keys-fd") ? atoi(opt["keys-fd"].c_str()) : -1;
        if (opt.count("fb-file")) {
            o.fb_file = opt["fb-file"];
            if (opt.count("fb-size") && !parse_size(opt["fb-size"], o.fb_w, o.fb_h)) return usage();
        }
        return run_stream(o);
    }
    return usage();
}
