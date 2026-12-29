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
//                      [--air off|slow|normal|fast] [--hdmi 1|0] [--hw 1|0]
//                      [--zoom-at pointer|last]
//                      [--screens 2] [--first-screen left|right]
//                      [--sound-out auto|builtin|hdmi|usb|bluetooth]
//                      [--keys-fd N]
//   moonzero-gs find [--ms N]               the GameStream PCs on this network:
//                                          mz found ADDRESS NAME, then mz done N
//   moonzero-gs sound                       in a terminal: the sound outputs,
//                                          and which one each setting picks
//   moonzero-gs gyro [--seconds N]         in a terminal: is there a gyro, and
//                                          which way the air mouse goes
//   moonzero-gs hdmi [--seconds N] [--fit fill|whole]
//                                          in a terminal: colour bars on a TV,
//                                          as a stream would show them
//   moonzero-gs decode-test [--hdmi 1] [--loops N]
//                                          in a terminal: how fast 1080p
//                                          decodes, in hardware and software
//
// It answers in lines on stdout that start with "mz ", which the app
// reads; everything else it prints is a log line. It runs as the app's
// child, and the app sends it SIGTERM when the user leaves.
//
// Copyright (C) 2026 Tri Nguyen
// SPDX-License-Identifier: GPL-3.0-or-later
#include "finder.hpp"
#include "gamestream.hpp"
#include "gyro.hpp"
#include "hdmi.hpp"
#include "mdns.hpp"
#include "sinks.hpp"
#include "testclip.hpp"
#include "v4l2dec.hpp"

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavutil/log.h>
}
#include "stream.hpp"
#include "util.hpp"

#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <algorithm>
#include <cstring>
#include <vector>
#include <map>
#include <mutex>
#include <arpa/inet.h>
#include <netdb.h>
#include <set>
#include <thread>
#include <memory>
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
            "          [--zoom-at pointer|last]\n"
            "          [--screens 2] [--first-screen left|right]\n"
            "          [--stats 1|0] [--watch-only 1|0]\n"
            "          [--hdmi 1|0] [--hw 1|0] [--keys-fd N]\n"
            "          [--sound-out auto|builtin|hdmi|usb|bluetooth]\n"
            "  any:    [--also ADDR,ADDR] [--id PC-ID]  the PC's other addresses\n"
            "       moonzero-gs find [--ms N]\n"
            "       moonzero-gs sound\n"
            "       moonzero-gs gyro [--seconds 20]\n"
            "       moonzero-gs hdmi [--seconds 15] [--fit fill|whole]\n"
            "       moonzero-gs decode-test [--hdmi 1] [--loops 5]\n");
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
    if (!si->uniqueid.empty()) say("id", one_line(si->uniqueid, 64));
    say("via", host.address().host);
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
    // For a phone to open the PC's web page by: its address as reached.
    if (!host.peer().empty()) say("ip", host.peer());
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

// For a terminal on the CardputerZero, with no stream running: decodes the
// built-in second of 1080p, in hardware and then in software, and says how
// fast each went. With --hdmi 1 the hardware's pictures go to a TV, as a
// stream's would.
int cmd_decode_test(bool on_tv, int loops) {
    auto clip = test_clip();
    if (clip.empty()) {
        printf("The test clip is missing from this build.\n");
        return 1;
    }
    const int W = kTestClipWidth, H = kTestClipHeight;
    printf("A %dx%d clip of %zu frames.\n", W, H, clip.size());
    bool hw_ok = false;
    double hw_fps = 0;
    {
        Hdmi tv;
        bool tv_on = false;
        if (on_tv) {
            std::string err;
            tv_on = tv.open(true, err);
            if (tv_on) printf("TV: %dx%d at %d Hz.\n", tv.width(), tv.height(), tv.refresh());
            else printf("TV: %s.\n", err.c_str());
        }
        auto hw = std::make_shared<HwDecoder>();
        std::string err;
        if (!hw->open(W, H, err)) {
            printf("Hardware: %s.\n", err.c_str());
        } else {
            printf("Hardware: %s, %d times over.\n", hw->device().c_str(), loops);
            int frames = 0, shared = 0, copied = 0, failed = 0;
            double latency = 0;
            int64_t t0 = now_us();
            for (int l = 0; l < loops; l++)
                for (const auto &f : clip) {
                    bool ok = hw->decode(f.first, f.second, 100, [&](const HwFrame &p) {
                        frames++;
                        latency += p.latency_ms;
                        if (!tv_on) return true;
                        std::weak_ptr<HwDecoder> dec = hw;
                        uint64_t key = p.key;
                        if (tv.put_shared(p.dmabuf, key, p.width, p.height, p.pitch, p.rows, [dec, key] {
                                if (auto d = dec.lock()) d->release(key);
                            })) {
                            shared++;
                            return false;
                        }
                        tv.put(p.data, p.linesize, p.width, p.height);
                        copied++;
                        return true;
                    });
                    if (!ok) failed++;
                }
            double s = static_cast<double>(now_us() - t0) / 1e6;
            int total = loops * static_cast<int>(clip.size());
            hw_fps = s > 0 ? frames / s : 0;
            hw_ok = frames > total / 2;
            printf("  %d of %d frames out, %.1f a second, %.1f ms from in to out%s\n", frames, total, hw_fps,
                   frames ? latency / frames : 0.0, failed ? " (with errors)" : "");
            if (tv_on) printf("  on the TV: %d shown as they were, %d copied\n", shared, copied);
        }
        tv.close(); // the decoder's pictures go back before it does
    }
    // The same frames in software, once: it's slow at this size.
    double sw_fps = 0;
    if (const AVCodec *codec = avcodec_find_decoder(AV_CODEC_ID_H264)) {
        av_log_set_level(AV_LOG_QUIET);
        AVCodecContext *ctx = avcodec_alloc_context3(codec);
        ctx->flags |= AV_CODEC_FLAG_LOW_DELAY;
        ctx->flags2 |= AV_CODEC_FLAG2_FAST;
        ctx->thread_type = FF_THREAD_SLICE;
        ctx->thread_count = 3;
        AVPacket *pkt = av_packet_alloc();
        AVFrame *frame = av_frame_alloc();
        int frames = 0;
        int64_t t0 = now_us();
        if (avcodec_open2(ctx, codec, nullptr) == 0) {
            std::vector<uint8_t> buf;
            for (const auto &f : clip) {
                buf.assign(f.first, f.first + f.second);
                buf.resize(f.second + AV_INPUT_BUFFER_PADDING_SIZE, 0);
                pkt->data = buf.data();
                pkt->size = static_cast<int>(f.second);
                if (avcodec_send_packet(ctx, pkt) < 0) continue;
                while (avcodec_receive_frame(ctx, frame) == 0) {
                    frames++;
                    av_frame_unref(frame);
                }
            }
        }
        double s = static_cast<double>(now_us() - t0) / 1e6;
        sw_fps = s > 0 ? frames / s : 0;
        printf("Software: %d of %zu frames, %.1f a second.\n", frames, clip.size(), sw_fps);
        av_frame_free(&frame);
        av_packet_free(&pkt);
        avcodec_free_context(&ctx);
    }
    if (hw_ok)
        printf(hw_fps >= kTestClipFps ? "1920 x 1080 at 30 fps: the hardware keeps up.\n"
                                      : "1920 x 1080 at 30 fps: the hardware falls behind here.\n");
    else
        printf("No hardware decoding here: streams decode in software.\n");
    return hw_ok ? 0 : 1;
}

int air_speed(const std::string &s) {
    if (s == "off") return 0;
    if (s == "slow") return 1;
    if (s == "fast") return 3;
    return 2;
}

} // namespace

// The GameStream PCs on this device's networks: multicast DNS and a knock
// on port 47989 of every address around, side by side, then /serverinfo
// from each, at once. "mz found ADDRESS NAME" for each PC, once even if it
// answers on two addresses, then "mz done N". --knock and --port replace
// the addresses and port knocked on, for tests.
static int cmd_find(int ms, const std::string &knock, uint16_t port) {
    std::vector<mz::mdns::Service> announced;
    std::thread asker([&] { announced = mz::mdns::browse("_nvstream._tcp.local", ms); });
    std::vector<std::string> hosts;
    if (knock.empty()) {
        hosts = mz::local_sweep_hosts();
    } else {
        size_t at = 0;
        while (at <= knock.size()) {
            size_t comma = knock.find(',', at);
            if (comma == std::string::npos) comma = knock.size();
            if (comma > at) hosts.push_back(knock.substr(at, comma - at));
            at = comma + 1;
        }
    }
    std::vector<std::string> open = mz::sweep(hosts, port, ms);
    asker.join();

    // Announced PCs first: their own port, and they win a tie for a PC
    // that answers on two addresses.
    std::vector<std::pair<std::string, uint16_t>> candidates;
    for (const auto &s : announced) candidates.emplace_back(s.address, s.port);
    for (const auto &h : open)
        if (std::find(candidates.begin(), candidates.end(), std::make_pair(h, port)) == candidates.end())
            candidates.emplace_back(h, port);
    std::vector<std::optional<ServerInfo>> infos(candidates.size());
    std::vector<std::thread> askers;
    for (size_t i = 0; i < candidates.size(); i++)
        askers.emplace_back([&, i] {
            Address a;
            a.host = candidates[i].first;
            a.port = candidates[i].second;
            Host h(a);
            std::string err;
            infos[i] = h.info_http(err);
        });
    for (auto &t : askers) t.join();
    std::set<std::string> ids;
    int n = 0;
    for (size_t i = 0; i < candidates.size(); i++) {
        if (!infos[i]) continue;
        if (!infos[i]->uniqueid.empty() && !ids.insert(infos[i]->uniqueid).second) continue;
        const auto &[ip, p] = candidates[i];
        std::string addr = ip.find(':') != std::string::npos ? "[" + ip + "]" : ip;
        if (p != 47989) addr += ":" + std::to_string(p);
        std::string name = one_line(infos[i]->hostname, 64);
        say("found", addr + " " + (name.empty() ? addr : name));
        n++;
    }
    say("done", std::to_string(n));
    return 0;
}

// A name that DNS can't find may still answer multicast DNS: NAME.local,
// or a bare NAME as NAME.local, as Windows, macOS and Avahi answer.
static void find_by_mdns(Address &a) {
    in6_addr any;
    if (inet_pton(AF_INET, a.host.c_str(), &any) == 1 || inet_pton(AF_INET6, a.host.c_str(), &any) == 1) return;
    addrinfo hints{};
    hints.ai_socktype = SOCK_STREAM;
    addrinfo *res = nullptr;
    if (getaddrinfo(a.host.c_str(), nullptr, &hints, &res) == 0) {
        freeaddrinfo(res);
        return;
    }
    std::string name = a.host, low;
    for (char c : name) low.push_back(static_cast<char>(tolower(static_cast<unsigned char>(c))));
    bool local = low.size() > 6 && low.compare(low.size() - 6, 6, ".local") == 0;
    if (!local) {
        if (name.find('.') != std::string::npos) return;
        name += ".local";
    }
    std::string ip;
    if (mz::mdns::resolve(name, ip, 1500)) a.connect = ip;
}

// A PC with more than one address (--also, commas between): the best one
// that answers now and, by --id, is that PC and not another at the same
// address on some other network. The certificate, kept by the first
// address, settles it. None answers: the first, to fail as it would.
static Address choose_address(const Address &first, const std::string &also, const std::string &id) {
    std::vector<Address> all{first};
    for (size_t at = 0; at < also.size();) {
        size_t comma = std::min(also.find(',', at), also.size());
        if (auto a = parse_address(also.substr(at, comma - at))) all.push_back(*a);
        at = comma + 1;
    }
    std::string pin = first.host + ":" + std::to_string(first.port);
    std::vector<std::pair<std::string, uint16_t>> numbers;
    for (auto &a : all) {
        a.pin = pin;
        numbers.emplace_back(a.host, a.port);
    }
    auto is_it = [&](const Address &a) {
        std::string err;
        auto si = Host(a).info_http(err);
        return si && (id.empty() || si->uniqueid == id);
    };
    for (size_t i : mz::reachable(numbers, 2500))
        if (is_it(all[i])) return all[i];
    for (auto &a : all) {
        if (mz::address_rank(a.host) != 3) continue;
        find_by_mdns(a);
        if (is_it(a)) return a;
    }
    return first;
}

// The sound server's outputs, and what each Sound out setting picks, on
// the panel and on HDMI.
static int cmd_sound() {
    std::vector<mz::Sink> sinks;
    std::string def, err;
    if (!mz::list_sinks(sinks, def, err)) {
        printf("No sound outputs: %s.\n", err.c_str());
        return 1;
    }
    printf("Sound outputs (* is the system's default):\n");
    for (const auto &s : sinks)
        printf(" %c %-9s %s\n             %s\n", s.name == def ? '*' : ' ', mz::kind_name(s.kind),
               s.description.c_str(), s.name.c_str());
    const struct {
        const char *name;
        mz::SoundOut out;
        bool hdmi;
    } rows[] = {{"Auto, here", mz::SoundOut::Auto, false},  {"Auto, on HDMI", mz::SoundOut::Auto, true},
                {"Built-in", mz::SoundOut::Builtin, false}, {"HDMI", mz::SoundOut::Hdmi, false},
                {"USB", mz::SoundOut::Usb, false},          {"Bluetooth", mz::SoundOut::Bluetooth, false}};
    printf("Sound out:\n");
    for (const auto &r : rows) {
        mz::SinkPick p = mz::pick_sink(sinks, def, r.out, r.hdmi);
        printf("  %-14s %s%s%s\n", r.name, p.sink.empty() ? "the default" : p.sink.c_str(),
               p.note.empty() ? "" : " - ", p.note.c_str());
    }
    return 0;
}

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
    if (cmd == "sound") return cmd_sound();
    if (cmd == "find")
        return cmd_find(opt.count("ms") ? std::clamp(atoi(opt["ms"].c_str()), 300, 10000) : 1500, opt["knock"],
                        opt.count("port") ? static_cast<uint16_t>(std::clamp(atoi(opt["port"].c_str()), 1, 65535))
                                          : static_cast<uint16_t>(47989));
    if (cmd == "decode-test")
        return cmd_decode_test(opt["hdmi"] == "1", opt.count("loops") ? std::clamp(atoi(opt["loops"].c_str()), 1, 100) : 5);
    auto addr = parse_address(opt["host"]);
    if (!addr) {
        say("error", "That isn't an address: use the PC's IP address or name");
        return 2;
    }
    if (cmd != "forget" && !opt["also"].empty()) *addr = choose_address(*addr, opt["also"], opt["id"]);
    if (addr->connect.empty()) find_by_mdns(*addr);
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
        o.sound_out = parse_sound_out(opt["sound-out"]);
        o.mode = opt["mode"] == "mouse" ? Input::Mode::Mouse
                 : opt["mode"] == "air" ? Input::Mode::Air
                                        : Input::Mode::Keyboard;
        o.air = air_speed(opt["air"]);
        o.zoom_at_pointer = opt["zoom-at"] != "last";
        if (opt.count("screens")) o.screens = atoi(opt["screens"].c_str());
        o.first_screen_right = opt["first-screen"] == "right";
        o.stats = opt["stats"] == "1";
        o.watch_only = opt["watch-only"] == "1";
        o.hdmi = opt["hdmi"] == "1";
        o.hw = opt["hw"] != "0";
        o.keys_fd = opt.count("keys-fd") ? atoi(opt["keys-fd"].c_str()) : -1;
        if (opt.count("fb-file")) {
            o.fb_file = opt["fb-file"];
            if (opt.count("fb-size") && !parse_size(opt["fb-size"], o.fb_w, o.fb_h)) return usage();
        }
        return run_stream(o);
    }
    return usage();
}
