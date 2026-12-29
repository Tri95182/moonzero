// Copyright (C) 2026 Tri Nguyen
// SPDX-License-Identifier: GPL-3.0-or-later
#include "stream.hpp"

#include "audio.hpp"
#include "devices.hpp"
#include "gamestream.hpp"
#include "gyro.hpp"
#include "hdmi.hpp"
#include "hdminote.hpp"
#include "http.hpp"
#include "screens.hpp"
#include "switchwatch.hpp"
#include "zoom.hpp"

#include <Limelight.h>

#include <algorithm>
#include <atomic>
#include <cstdarg>
#include <cstdio>
#include <cerrno>
#include <csignal>
#include <cstring>
#include <fcntl.h>
#include <poll.h>
#include <pthread.h>
#include <thread>
#include <unistd.h>
#include <vector>

namespace mz {

namespace {

std::atomic<bool> g_stop{false};
std::atomic<bool> g_connecting{false};
std::atomic<bool> g_terminated{false};
std::atomic<int> g_term_code{0};
std::atomic<int> g_failed_stage{STAGE_NONE};
std::atomic<int> g_failed_code{0};
std::atomic<int> g_poor{-1}; // -1 unchanged, 0 good, 1 poor
int g_wake[2] = {-1, -1};
std::atomic<Devices *> g_devices{nullptr};
std::atomic<bool> g_hdmi_changed{false};

void wake() {
    char c = 1;
    ssize_t r = write(g_wake[1], &c, 1);
    (void)r;
}

void cl_stage_starting(int stage) { say("stage", LiGetStageName(stage)); }
void cl_stage_failed(int stage, int code) {
    g_failed_stage = stage;
    g_failed_code = code;
}
void cl_terminated(int code) {
    g_term_code = code;
    g_terminated = true;
    wake();
}
void cl_status(int status) {
    g_poor = status == CONN_STATUS_POOR ? 1 : 0;
    wake();
}
void cl_rumble(unsigned short pad, unsigned short low, unsigned short high) {
    if (Devices *d = g_devices.load()) d->rumble(pad, low, high);
}

// A short label for why the TV can't be used, in the label font's letters.
const char *hdmi_label(const std::string &err) {
    if (err.find("No TV") != std::string::npos) return "NO TV ON HDMI";
    if (err.find("in use") != std::string::npos) return "HDMI IN USE";
    if (err.find("no HDMI") != std::string::npos) return "NO HDMI PORT";
    return "HDMI FAILED";
}

// SIGTERM, from the app when the page closes or from the OS: stop the
// stream and exit, well inside the OS's 3 seconds.
void signal_thread(sigset_t set) {
    int sig = 0;
    sigwait(&set, &sig);
    g_stop = true;
    http_cancel_all();
    if (g_connecting) LiInterruptConnection();
    wake();
    // If tearing down hangs, leave before the OS has to kill us: one
    // wait of 2.5 s, then out.
    poll(nullptr, 0, 2500);
    _exit(0);
}

std::string stage_error(int stage, int code) {
    std::string name = LiGetStageName(stage);
    switch (stage) {
    case STAGE_NAME_RESOLUTION: return "Can't find the PC on the network";
    case STAGE_RTSP_HANDSHAKE:
        return "The PC didn't start the stream (error " + std::to_string(code) +
               "). Check that its firewall allows TCP port 48010, and that Sunshine's LAN "
               "encryption mode isn't Mandatory";
    case STAGE_CONTROL_STREAM_START:
    case STAGE_VIDEO_STREAM_START:
    case STAGE_AUDIO_STREAM_START:
    case STAGE_INPUT_STREAM_START:
        return "The stream couldn't start (" + name + "). Check that the PC's firewall allows "
               "UDP ports 47998 to 48000";
    default: return "The stream couldn't start (" + name + ", error " + std::to_string(code) + ")";
    }
}

std::string end_reason(int code) {
    switch (code) {
    case ML_ERROR_GRACEFUL_TERMINATION: return "The app closed on the PC";
    case ML_ERROR_NO_VIDEO_TRAFFIC:
        return "No video arrived. Check that the PC's firewall allows UDP port 47998";
    case ML_ERROR_NO_VIDEO_FRAME: return "The connection is too weak. Try a lower bitrate";
    case ML_ERROR_UNEXPECTED_EARLY_TERMINATION: return "The PC stopped the stream at once. Is its screen on?";
    case ML_ERROR_PROTECTED_CONTENT: return "The PC is showing protected content";
    default: return "Lost the connection to the PC (error " + std::to_string(code) + ")";
    }
}

// Reads the app's lines: "d CODE CHAR", "r CODE CHAR", "u CODE", "x",
// "mode" (keyboard, mouse, air mouse), "zoom in" and "zoom out" (a
// step), "pan" (move the part in view), "hdmi" (the panel or the TV),
// "show 0|1" (src/app/stream.rs has the list).
class Commands {
public:
    explicit Commands(int fd) : fd_(fd) {}
    // Returns false at end of file.
    template <typename F> bool read(F &&on_line) {
        char buf[1024];
        for (;;) {
            ssize_t n = ::read(fd_, buf, sizeof buf);
            if (n > 0) {
                pending_.append(buf, static_cast<size_t>(n));
                size_t nl;
                while ((nl = pending_.find('\n')) != std::string::npos) {
                    std::string line = pending_.substr(0, nl);
                    pending_.erase(0, nl + 1);
                    on_line(line);
                }
                if (pending_.size() > 4096) pending_.clear();
                continue;
            }
            if (n == 0) return false;
            if (errno == EINTR) continue;
            return true; // EAGAIN: all read
        }
    }

private:
    int fd_;
    std::string pending_;
};

} // namespace

int auto_bitrate(int width, int height, int fps) {
    long px = static_cast<long>(width) * height;
    int base = px <= 320L * 180   ? 600
               : px <= 640L * 360 ? 1000
               : px <= 854L * 480 ? 1500
               : px <= 1280L * 720 ? 5000
               : px <= 1600L * 900 ? 7500
                                   : 10000;
    return static_cast<int>(base * (fps / 30.0));
}

int run_stream(const StreamOptions &o) {
    // Signals go to one thread, before Moonlight starts any of its own.
    sigset_t set;
    sigemptyset(&set);
    sigaddset(&set, SIGTERM);
    sigaddset(&set, SIGINT);
    pthread_sigmask(SIG_BLOCK, &set, nullptr);
    if (pipe2(g_wake, O_CLOEXEC | O_NONBLOCK) != 0) return 1;
    std::thread(signal_thread, set).detach();

    std::string err;
    auto me = Identity::load(false, err);
    Host host(o.addr);
    if (!me || !host.load_pin()) {
        say("unpaired");
        say("error", "Pair with this PC first");
        return 1;
    }
    say("stage", "Asking the PC");
    bool rejected = false;
    auto si = host.info_https(*me, err, rejected);
    if (!si) {
        if (g_stop) return 0;
        if (rejected) say("unpaired");
        say("error", one_line(err));
        return 1;
    }
    if (si->current_game != 0 && si->current_game != o.app_id) {
        say("busy", std::to_string(si->current_game));
        say("error", "Another app is running on the PC. Quit it first");
        return 1;
    }

    // Before the video, which sends it frames: it goes after.
    Hdmi hdmi;
    hdmi.set_on_change([] {
        g_hdmi_changed = true;
        wake();
    });
    Screen screen;
    bool screen_ok = o.fb_file.empty() ? screen.open(err) : screen.open_file(o.fb_file, o.fb_w, o.fb_h, err);
    if (!screen_ok) {
        say("error", one_line(err));
        return 1;
    }
    Zoom zoom(o.width, o.height, screen.width(), screen.height(), o.zoom_at_pointer);
    Video video(screen, o.fit, o.hw);
    video.set_zoom(&zoom);
    Video::use(&video);

    STREAM_CONFIGURATION cfg;
    LiInitializeStreamConfiguration(&cfg);
    cfg.width = o.width;
    cfg.height = o.height;
    cfg.fps = o.fps;
    cfg.bitrate = o.bitrate > 0 ? o.bitrate : auto_bitrate(o.width, o.height, o.fps);
    cfg.packetSize = 1392;
    cfg.streamingRemotely = STREAM_CFG_AUTO;
    cfg.audioConfiguration = AUDIO_CONFIGURATION_STEREO;
    cfg.supportedVideoFormats = VIDEO_FORMAT_H264;
    cfg.colorSpace = COLORSPACE_REC_601;
    cfg.colorRange = COLOR_RANGE_LIMITED;
    // The Cortex-A53 here has no AES instructions: decrypting video and
    // sound in software would cost more than decoding them. Input is
    // always encrypted.
    cfg.encryptionFlags = ENCFLG_NONE;

    say("stage", si->current_game ? "Resuming the app" : "Starting the app");
    std::string rtsp;
    if (!host.launch(*me, *si, o.app_id, o.pc_sound, cfg, rtsp, err)) {
        if (g_stop) return 0;
        say("error", one_line(err));
        return 1;
    }

    SERVER_INFORMATION srv;
    LiInitializeServerInformation(&srv);
    srv.address = o.addr.dial().c_str();
    srv.serverInfoAppVersion = si->app_version.c_str();
    srv.serverInfoGfeVersion = si->gfe_version.empty() ? nullptr : si->gfe_version.c_str();
    srv.rtspSessionUrl = rtsp.empty() ? nullptr : rtsp.c_str();
    srv.serverCodecModeSupport = si->codec_support;

    CONNECTION_LISTENER_CALLBACKS cl;
    LiInitializeConnectionCallbacks(&cl);
    cl.stageStarting = cl_stage_starting;
    cl.stageFailed = cl_stage_failed;
    cl.connectionTerminated = cl_terminated;
    cl.connectionStatusUpdate = cl_status;
    cl.rumble = cl_rumble;
    DECODER_RENDERER_CALLBACKS dr = Video::callbacks();
    AUDIO_RENDERER_CALLBACKS ar = audio::callbacks(o.sound, o.sound_out);

    g_connecting = true;
    int r = LiStartConnection(&srv, &cfg, &cl, &dr, &ar, nullptr, 0, nullptr, 0);
    g_connecting = false;
    if (g_stop) {
        if (r == 0) LiStopConnection();
        Video::use(nullptr);
        say("end", "stopped");
        return 0;
    }
    if (r != 0) {
        Video::use(nullptr);
        int stage = g_failed_stage.load();
        say("error", one_line(stage_error(stage == STAGE_NONE ? STAGE_MAX : stage, g_failed_code)));
        return 1;
    }
    logf("streaming %dx%d at %d fps, %d kbps", cfg.width, cfg.height, cfg.fps, cfg.bitrate);
    say("ready");

    // The air mouse, if this CardputerZero has a gyro. It moves the
    // pointer only in its mode, while the stream is on the screen.
    AirMouse air;
    bool has_air = o.air > 0 && air.open(o.air, [](int dx, int dy) {
        Zoom::move_pointer(dx, dy);
    });
    if (o.air > 0 && !has_air) logf("no gyro: no air mouse");
    Zoom::use(&zoom);
    Input::set_watch_only(o.watch_only);
    Input input(o.mode, has_air, [&air](bool hold) { air.set_frozen(hold); });
    Commands cmds(o.keys_fd);
    if (o.keys_fd >= 0) fcntl(o.keys_fd, F_SETFL, fcntl(o.keys_fd, F_GETFL) | O_NONBLOCK);
    bool shown = !o.fb_file.empty();
    if (shown) video.set_shown(true); // a test has no app to say so
    auto sync_air = [&] { air.set_active(shown && input.mode() == Input::Mode::Air); };
    sync_air();
    int64_t label_until = 0;
    bool poor = false, was_pan = false;
    bool shown_once = false;
    auto show_label = [&](const std::string &text, int ms) {
        video.set_label(text);
        label_until = ms > 0 ? now_ms() + ms : 0;
    };
    // The TV through HDMI, or the panel. The app hears "mz hdmi 1|0".
    auto set_hdmi = [&](bool on) {
        if (on == video.on_hdmi()) return;
        if (on) {
            std::string why;
            if (!hdmi.open(o.fit == Fit::Fill, why)) {
                logf("hdmi: %s", why.c_str());
                show_label(hdmi_label(why), 2500);
                say("hdmi-failed", one_line(why));
                return;
            }
            zoom.off(); // the TV shows it all
            video.set_hdmi(&hdmi);
        } else {
            video.set_hdmi(nullptr);
            hdmi.close();
        }
        audio::set_on_hdmi(on); // Auto's sound follows the picture
        say("hdmi", on ? "1" : "0");
    };
    // The PC's screens. A change is through with the next key frame, which
    // starts the new screen's picture (switchwatch.hpp); with no picture,
    // back to the one before.
    Screens screens(o.screens, o.first_screen_right);
    SwitchWatch watch;
    bool going_back = false;
    int switch_units = 0;
    auto switching = [&](int dir, const std::string &label = "") {
        zoom.leave(dir);
        watch.start(now_ms(), video.units(), video.key_frames(), video.frames());
        switch_units = video.units();
        going_back = !label.empty();
        show_label(going_back ? label : screens.label(), going_back ? 3000 : 1500);
    };
    zoom.set_on_cross([] { wake(); });
    // The stream's numbers, as stats() last took them.
    bool show_stats = o.stats;
    std::vector<std::string> numbers{"MEASURING"};
    auto stats_lines = [&] { video.set_overlay(show_stats ? numbers : std::vector<std::string>{}); };
    stats_lines();
    bool quit = false;
    auto shortcut = [&](Shortcut s) {
        switch (s) {
        case Shortcut::Mode:
            Zoom::end_pan();
            input.toggle();
            sync_air();
            if (!poor) show_label(input.label(), 1200);
            break;
        case Shortcut::Hdmi: set_hdmi(!video.on_hdmi()); break;
        case Shortcut::ZoomIn:
        case Shortcut::ZoomOut:
            if (video.on_hdmi()) {
                show_label("NO ZOOM ON HDMI", 1500);
                break;
            }
            // At either end the label says where it stands.
            if (s == Shortcut::ZoomIn) zoom.closer();
            else zoom.back();
            input.pan_while_fn(); // Fn still held from Fn+T or Fn+G
            show_label(zoom.label(), 1200);
            break;
        case Shortcut::Pan:
            if (input.fn_held()) { // Fn+V: until Fn comes up
                if (!input.pan_while_fn()) show_label("ZOOM IN FIRST", 1500);
                break;
            }
            input.release_all();
            if (!zoom.toggle_pan()) show_label("ZOOM IN FIRST", 1500);
            break;
        case Shortcut::Screen:
            Zoom::end_pan();
            if (watch.waiting()) break; // one at a time
            if (screens.next()) switching(0);
            else show_label("ONLY ONE SCREEN", 1500);
            break;
        case Shortcut::Edges:
            if (screens.count() < 2) {
                show_label("ONLY ONE SCREEN", 1500);
                break;
            }
            zoom.set_edges(!zoom.edges());
            show_label(zoom.edges() ? "FOLLOW MOUSE ON" : "FOLLOW MOUSE OFF", 1500);
            break;
        case Shortcut::Stats:
            show_stats = !show_stats;
            stats_lines();
            break;
        case Shortcut::Quit: quit = true; break;
        case Shortcut::None: break;
        }
    };
    // Keyboards, mice and gamepads plugged in, read here (devices.hpp).
    Devices devices(Devices::Hooks{
        shortcut,
        [] { say("mouse-back"); },
        [](int keyboards, int mice, int pads) {
            say("input", std::to_string(keyboards) + " " + std::to_string(mice) + " " + std::to_string(pads));
        },
        [&input](uint16_t code) { return input.pan_press(code, now_ms()); },
        [&input](uint16_t code) { input.release(code, now_ms()); },
    });
    devices.set_wake(wake);
    g_devices = &devices;
    if (!o.watch_only) devices.start();
    if (o.hdmi) set_hdmi(true);

    std::string end = "stopped";
    bool ok = true;
    // Once a second: the stream's frames a second against those asked for,
    // and the decoder with its speed, for the panel's HDMI note and, every
    // ten, the log.
    auto decoder_line = [&](double ms) {
        std::string s = video.hardware() ? "HARDWARE DECODE" : "SOFTWARE DECODE";
        if (ms > 0) s += "  " + std::to_string(static_cast<int>(ms + 0.5)) + " MS";
        return s;
    };
    video.set_stats(stream_line(o.width, o.height, -1, o.fps), decoder_line(0));
    int64_t stats_t = now_ms(), stats_at = stats_t + 1000;
    int stats_frames = video.frames(), stats_n = 0, stats_units = video.units(), stats_lost = video.lost();
    uint32_t stats_bytes = 0;
    auto stats = [&] {
        int64_t t = now_ms();
        int64_t took = std::max<int64_t>(1, t - stats_t);
        int fps = measured_fps(video.frames() - stats_frames, t - stats_t, o.fps);
        stats_frames = video.frames();
        stats_t = t;
        double ms = video.take_latency_ms();
        RTP_VIDEO_STATS rtp;
        LiGetRTPVideoStats(&rtp);
        uint32_t rtt = 0, var = 0;
        bool has_rtt = LiGetEstimatedRttInfo(&rtt, &var);
        int units = video.units() - stats_units, lost = video.lost() - stats_lost;
        stats_units += units;
        stats_lost += lost;
        double mbps = static_cast<double>(rtp.byteCountReceived - stats_bytes) * 8 / 1000 / static_cast<double>(took);
        stats_bytes = rtp.byteCountReceived;
        numbers = stats_text(fps, o.fps, mbps, has_rtt ? static_cast<int>(rtt) : -1, lost, units, video.take_host_ms(), ms);
        stats_lines();
        // The TV's note has the first line and the decoder already.
        video.set_stats(stream_line(o.width, o.height, fps, o.fps), show_stats ? numbers[1] : decoder_line(ms));
        if (++stats_n % 10 == 0)
            logf("%s decoding, %d of %d fps, %.1f ms a frame; %s, %s", video.hardware() ? "hardware" : "software",
                 fps, o.fps, ms, numbers[0].c_str(), numbers[1].c_str());
    };
    say("decoder", video.hardware() ? "hardware" : "software");

    std::vector<pollfd> p;
    while (!g_stop && !quit) {
        p.clear();
        p.push_back({g_wake[0], POLLIN, 0});
        if (o.keys_fd >= 0) p.push_back({o.keys_fd, POLLIN, 0});
        int n = static_cast<int>(p.size());
        devices.add_fds(p);
        // Sleep until a key, the label's end, the pointer's next step, or
        // a look for devices plugged in.
        int64_t wake_at = label_until > 0 ? label_until : -1;
        for (int64_t t : {input.next_tick(), devices.next_wake(), stats_at})
            if (t >= 0 && (wake_at < 0 || t < wake_at)) wake_at = t;
        if (watch.on()) wake_at = wake_at < 0 ? now_ms() + 30 : std::min(wake_at, now_ms() + 30);
        int timeout = wake_at < 0 ? -1 : static_cast<int>(std::max<int64_t>(0, wake_at - now_ms()));
        int pr = poll(p.data(), static_cast<nfds_t>(p.size()), timeout);
        if (pr < 0 && errno != EINTR) break;
        if (pr > 0) devices.handle(p);
        devices.tick(now_ms());
        devices.apply_rumble();
        if (g_hdmi_changed.exchange(false)) video.redraw(); // the panel's note
        switch (watch.step(now_ms(), video.units(), video.key_frames(), video.frames())) {
        case SwitchWatch::Say::Arrived: zoom.arrive(); break;
        case SwitchWatch::Say::Restart: video.restart_decoder(); break;
        case SwitchWatch::Say::Failed: {
            zoom.arrive();
            std::string which = screens.label();
            logf("%s: no picture in %d ms: %d frames came", which.c_str(), SwitchWatch::kFailMs,
                 video.units() - switch_units);
            if (going_back) {
                show_label("NO PICTURE", 3000);
                break;
            }
            screens.give_up();
            switching(0, "NO PICTURE FROM " + which);
            break;
        }
        case SwitchWatch::Say::Nothing: break;
        }
        int cross = zoom.take_cross();
        if (cross && !watch.waiting() && screens.beside(cross)) switching(cross);
        if (now_ms() >= stats_at) {
            stats();
            stats_at = now_ms() + 1000;
        }
        if (p[0].revents) {
            char drain[64];
            while (read(g_wake[0], drain, sizeof drain) > 0) {
            }
        }
        if (g_terminated) {
            int code = g_term_code;
            end = end_reason(code);
            ok = code == ML_ERROR_GRACEFUL_TERMINATION;
            break;
        }
        int pq = g_poor.exchange(-1);
        if (pq == 1 && !poor) {
            poor = true;
            show_label("WEAK CONNECTION", 0);
        } else if (pq == 0 && poor) {
            poor = false;
            show_label(was_pan ? "MOVE VIEW" : "", 0);
        }
        if (n > 1 && p[1].revents) {
            bool open = cmds.read([&](const std::string &line) {
                unsigned code = 0, ch = 0;
                if (line.size() > 2 && line[1] == ' ' && (line[0] == 'd' || line[0] == 'r' || line[0] == 'u')) {
                    if (sscanf(line.c_str() + 2, "%u %u", &code, &ch) < 1 || code > 0xffff) return;
                    uint16_t c = static_cast<uint16_t>(code);
                    if (line[0] == 'd') shortcut(input.press(c, ch, now_ms()));
                    else if (line[0] == 'r') input.repeat(c, ch);
                    else input.release(c, now_ms());
                } else if (line == "x") {
                    input.release_all();
                } else if (line == "mode") {
                    shortcut(Shortcut::Mode);
                } else if (line == "zoom in") {
                    shortcut(Shortcut::ZoomIn);
                } else if (line == "zoom out") {
                    shortcut(Shortcut::ZoomOut);
                } else if (line == "pan") {
                    shortcut(Shortcut::Pan);
                } else if (line == "hdmi") {
                    shortcut(Shortcut::Hdmi);
                } else if (line == "show 1") {
                    video.set_shown(true);
                    shown = true;
                    sync_air();
                    if (!shown_once && !poor) show_label(o.watch_only ? "WATCH ONLY" : input.label(), 1500);
                    shown_once = true;
                } else if (line == "show 0") {
                    video.set_shown(false);
                    shown = false;
                    sync_air();
                }
            });
            if (!open) break; // the app has gone
        }
        // The sound thread's word that a wanted output isn't there.
        std::string sound_note = audio::take_note();
        if (!sound_note.empty() && !poor) show_label(sound_note, 3000);
        // Moving the part without Fn held, the label stays: the keys differ.
        bool pan = Zoom::panning() && !input.fn_held();
        const char *standing = pan ? "MOVE VIEW" : poor ? "WEAK CONNECTION" : "";
        // As it ends, a label for a moment, such as the mode's, stays its time.
        if (pan != was_pan && (pan || label_until == 0)) show_label(standing, 0);
        was_pan = pan;
        if (label_until > 0 && now_ms() >= label_until) show_label(standing, 0);
        int64_t t = input.next_tick();
        if (t >= 0 && now_ms() >= t) input.tick(now_ms());
    }
    // Nothing stays held on the PC after we leave, nor moves.
    air.set_active(false);
    input.release_all();
    devices.release_all();
    g_devices = nullptr;
    Zoom::use(nullptr);
    video.set_shown(false);
    // The TV gives the decoder's pictures back before the decoder goes.
    video.set_hdmi(nullptr);
    hdmi.close();
    LiStopConnection();
    Video::use(nullptr);
    logf("decoded %d frames", video.frames());
    say(ok ? "end" : "error", one_line(end));
    return ok ? 0 : 1;
}

} // namespace mz
