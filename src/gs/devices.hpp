// moonzero-gs: USB and Bluetooth keyboards, mice and gamepads plugged into
// the CardputerZero, read straight from Linux's input devices while the
// stream runs and sent to the PC as Moonlight's keyboard, mouse and
// controller events.
//
// The gh0st-app rules: the device's own keyboard comes from the app as raw
// keys and is never opened here, and nothing is grabbed. Only devices on
// USB or Bluetooth count. On Gh0st OS an app sees them only with the
// keyboard permission (X-Gh0st-Permissions=keyboard), which Gh0st asks the
// user for; without it this finds none, and the stream works as before.
//
// A gamepad: up to four, as Xbox-style controllers, with rumble where the
// pad has it. Start+Select+LB+RB held ends the stream, as in Moonlight's
// other clients.
//
// Copyright (C) 2026 Tri Nguyen
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "input.hpp"

#include <linux/input.h>

#include <array>
#include <bitset>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <string>
#include <vector>

struct pollfd;

namespace mz {

// What a device is, from its event bits: filled from the device by
// Devices, or by hand in a test.
struct DeviceInfo {
    std::string name;
    uint16_t bus = 0, vendor = 0, product = 0;
    std::string driver; // the kernel's, as "xpad"
    std::bitset<KEY_CNT> keys;
    std::bitset<REL_CNT> rels;
    struct Axis {
        bool on = false;
        int min = 0, max = 0;
    };
    std::array<Axis, ABS_CNT> abs{};
    bool rumble = false;
    bool accelerometer = false; // a pad's motion sensors, a device of their own

    bool keyboard() const;
    bool mouse() const;
    bool gamepad() const;
};

// One gamepad, as Moonlight's controller events want it.
class Pad {
public:
    explicit Pad(const DeviceInfo &d);

    // One event. A change shows in changed() at the SYN_REPORT.
    void event(const input_event &e);
    bool take_changed();

    int buttons() const { return buttons_; }
    uint8_t lt() const { return lt_; }
    uint8_t rt() const { return rt_; }
    short lx() const { return lx_; }
    short ly() const { return ly_; }
    short rx() const { return rx_; }
    short ry() const { return ry_; }

    // For the arrival event: Xbox, PlayStation, Nintendo or unknown.
    uint8_t type() const { return type_; }
    uint32_t supported() const;
    uint16_t capabilities() const;
    // Start+Select+LB+RB, all held.
    bool quit_combo() const;

private:
    void button(int flag, bool down);
    int flag_for(uint16_t code) const;

    DeviceInfo::Axis ax_[ABS_CNT];
    int rs_x_ = -1, rs_y_ = -1, lt_axis_ = -1, rt_axis_ = -1;
    bool xbox_letters_ = false; // 0x133 is X (left), not Y (top)
    bool joystick_ = false;     // numbered buttons, no names
    uint8_t type_ = 0;
    bool rumble_ = false;
    int buttons_ = 0;
    int hat_x_ = 0, hat_y_ = 0;
    uint8_t lt_ = 0, rt_ = 0;
    short lx_ = 0, ly_ = 0, rx_ = 0, ry_ = 0;
    bool changed_ = false;
};

class Devices {
public:
    struct Hooks {
        std::function<void(Shortcut)> shortcut;
        // A mouse's middle or side button went down: Gh0st's shell taps Esc
        // for it too, which the app must not take as "end the stream".
        std::function<void()> mouse_back;
        // How many of each there are now.
        std::function<void(int keyboards, int mice, int pads)> changed;
        // Keys for the zoomed part, while it is being moved: true if this
        // one is, and then its release comes too. Neither reaches the PC.
        // Shift does, as well, and its release always comes here.
        std::function<bool(uint16_t code)> pan_press;
        std::function<void(uint16_t code)> pan_release;
    };

    explicit Devices(Hooks hooks);
    ~Devices();
    Devices(const Devices &) = delete;
    Devices &operator=(const Devices &) = delete;

    // Watches /dev/input and opens what's there. Call once the stream runs:
    // a pad's arrival goes to the PC at once.
    void start();
    // Adds the fds to wait on; handle() then reads those that are ready.
    void add_fds(std::vector<pollfd> &p) const;
    void handle(const std::vector<pollfd> &p);
    // When to call tick(), on the monotonic clock in ms, or -1.
    int64_t next_wake() const;
    void tick(int64_t now);

    // Moonlight's rumble, from its own thread: applied in apply_rumble(),
    // on the loop's, which wake() is asked to wake.
    void rumble(uint16_t pad, uint16_t low, uint16_t high);
    void apply_rumble();
    void set_wake(std::function<void()> wake) { wake_ = std::move(wake); }

    // Keys and buttons up on the PC, pads at rest and gone.
    void release_all();

    int keyboards() const;
    int mice() const;
    int pads() const;

    // For tests: a device described by hand, fed by hand. Returns its id.
    int add_fake(const DeviceInfo &d);
    void feed(int id, const input_event &e);
    void remove_fake(int id);

private:
    struct Dev {
        int id = 0;
        int fd = -1;
        std::string path;
        uint64_t rdev = 0;
        DeviceInfo info;
        std::unique_ptr<Pad> pad;
        int pad_no = -1; // Moonlight's controller number
        int ff_id = -1;  // the rumble effect, once uploaded
        int dx = 0, dy = 0, wheel = 0, hwheel = 0;
        std::set<int> buttons; // mouse buttons down on the PC
        bool quit_down = false;
        bool dropped = false; // SYN_DROPPED: skip to the next report
    };

    void scan();
    bool probe(int fd, const std::string &path, DeviceInfo &d) const;
    Dev &add(Dev d);
    void remove(int id);
    void on_event(Dev &d, const input_event &e);
    void key(Dev &d, uint16_t code, int value);
    void mouse_button(Dev &d, uint16_t code, int value);
    void flush_mouse(Dev &d);
    void send_pad(Dev &d);
    void pad_gone(Dev &d);
    uint8_t modifiers() const;
    void report();

    Hooks hooks_;
    std::function<void()> wake_;
    std::vector<std::unique_ptr<Dev>> devs_;
    int next_id_ = 1;
    int inotify_ = -1;
    int64_t rescan_at_ = -1;
    // Nodes that aren't ours to read (not USB, nothing we use), by path
    // and device number, so a rescan skips them.
    std::map<std::string, uint64_t> skipped_;
    bool told_denied_ = false;
    // USB keyboards' keys down on the PC: code -> its virtual key, and
    // the device holding it.
    struct Held {
        uint16_t vk;
        int dev;
    };
    std::map<uint16_t, Held> held_;
    std::set<uint16_t> shortcut_keys_;
    std::map<uint16_t, int> pan_keys_; // held for the zoomed part, by device
    uint16_t pad_mask_ = 0;
    // Rumble asked for by Moonlight, per pad: low, high, and whether new.
    std::mutex rumble_mu_;
    struct Rumble {
        uint16_t low = 0, high = 0;
        bool pending = false;
    };
    std::array<Rumble, 16> rumble_{};
    int last_counts_[3] = {-1, -1, -1};
};

} // namespace mz
