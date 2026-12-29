// A test of moonzero-gs's USB keyboards, mice and gamepads, and of where
// the picture goes on a TV, on a PC: devices described by hand are fed
// Linux input events, and what would go to the PC is checked.
//
//   tests/run-devices-test.sh
//
// Copyright (C) 2026 Tri Nguyen
// SPDX-License-Identifier: GPL-3.0-or-later
#include "../src/gs/devices.hpp"
#include "../src/gs/zoom.hpp"
#include "../src/gs/hdmi.hpp"
#include "../src/gs/hdminote.hpp"

#include <Limelight.h>

#include <algorithm>
#include <cstdio>
#include <string>
#include <utility>
#include <vector>

static std::vector<std::string> sent;

extern "C" {
int LiSendKeyboardEvent(short code, char action, char mods) {
    char b[64];
    snprintf(b, sizeof b, "%s %02X m%d", action == KEY_ACTION_DOWN ? "down" : "up", code & 0xff, mods);
    sent.push_back(b);
    return 0;
}
int LiSendUtf8TextEvent(const char *text, unsigned int len) {
    sent.push_back("text " + std::string(text, len));
    return 0;
}
int LiSendMouseMoveEvent(short dx, short dy) {
    sent.push_back("move " + std::to_string(dx) + " " + std::to_string(dy));
    return 0;
}
int LiSendMousePositionEvent(short x, short y, short, short) {
    sent.push_back("at " + std::to_string(x) + " " + std::to_string(y));
    return 0;
}
int LiSendMouseButtonEvent(char action, int button) {
    sent.push_back(std::string(action == BUTTON_ACTION_PRESS ? "press " : "release ") + std::to_string(button));
    return 0;
}
int LiSendScrollEvent(signed char clicks) {
    sent.push_back("scroll " + std::to_string(clicks));
    return 0;
}
int LiSendHighResScrollEvent(short amount) {
    sent.push_back("wheel " + std::to_string(amount));
    return 0;
}
int LiSendHighResHScrollEvent(short amount) {
    sent.push_back("hwheel " + std::to_string(amount));
    return 0;
}
int LiSendControllerArrivalEvent(uint8_t n, uint16_t mask, uint8_t type, uint32_t, uint16_t caps) {
    char b[64];
    snprintf(b, sizeof b, "arrive %d mask%X type%d caps%d", n, mask, type, caps);
    sent.push_back(b);
    return 0;
}
int LiSendMultiControllerEvent(uint8_t n, uint16_t mask, int buttons, unsigned char lt, unsigned char rt, short lx,
                               short ly, short rx, short ry) {
    char b[128];
    snprintf(b, sizeof b, "pad %d mask%X b%X lt%d rt%d l%d,%d r%d,%d", n, mask, buttons, lt, rt, lx, ly, rx, ry);
    sent.push_back(b);
    return 0;
}
}

static int failures = 0;
static void expect(const char *what, std::vector<std::string> want) {
    if (sent != want) {
        failures++;
        printf("FAIL %s\n  got:", what);
        for (auto &s : sent) printf(" [%s]", s.c_str());
        printf("\n  want:");
        for (auto &s : want) printf(" [%s]", s.c_str());
        printf("\n");
    } else {
        printf("ok   %s\n", what);
    }
    sent.clear();
}
static void check(const char *what, bool ok) {
    if (!ok) failures++;
    printf("%s %s\n", ok ? "ok  " : "FAIL", what);
}

using mz::DeviceInfo;
using mz::Devices;
using mz::Shortcut;

static input_event ev(uint16_t type, uint16_t code, int value) {
    input_event e{};
    e.type = type;
    e.code = code;
    e.value = value;
    return e;
}

// A report: the events, then SYN_REPORT.
static void report(Devices &d, int id, std::vector<input_event> es) {
    for (auto &e : es) d.feed(id, e);
    d.feed(id, ev(EV_SYN, SYN_REPORT, 0));
}

static DeviceInfo keyboard() {
    DeviceInfo d;
    d.name = "USB keyboard";
    d.bus = 3;
    for (int k = 1; k < 128; k++) d.keys.set(static_cast<size_t>(k));
    return d;
}

static DeviceInfo mouse(bool hires) {
    DeviceInfo d;
    d.name = "USB mouse";
    d.bus = 3;
    for (int b : {BTN_LEFT, BTN_RIGHT, BTN_MIDDLE, BTN_SIDE, BTN_EXTRA}) d.keys.set(static_cast<size_t>(b));
    for (int r : {REL_X, REL_Y, REL_WHEEL, REL_HWHEEL}) d.rels.set(static_cast<size_t>(r));
    if (hires) {
        d.rels.set(REL_WHEEL_HI_RES);
        d.rels.set(REL_HWHEEL_HI_RES);
    }
    return d;
}

static void pad_buttons(DeviceInfo &d) {
    for (int b = BTN_SOUTH; b <= BTN_THUMBR; b++) d.keys.set(static_cast<size_t>(b));
}

// An Xbox 360 pad on xpad: sticks -32768..32767, triggers 0..255.
static DeviceInfo xbox() {
    DeviceInfo d;
    d.name = "Microsoft X-Box 360 pad";
    d.bus = 3;
    d.vendor = 0x045e;
    d.driver = "xpad";
    pad_buttons(d);
    for (int a : {ABS_X, ABS_Y, ABS_RX, ABS_RY}) d.abs[static_cast<size_t>(a)] = {true, -32768, 32767};
    for (int a : {ABS_Z, ABS_RZ}) d.abs[static_cast<size_t>(a)] = {true, 0, 255};
    for (int a : {ABS_HAT0X, ABS_HAT0Y}) d.abs[static_cast<size_t>(a)] = {true, -1, 1};
    d.rumble = true;
    return d;
}

// A DualShock 4 on hid-playstation: sticks 0..255, triggers 0..255.
static DeviceInfo dualshock() {
    DeviceInfo d;
    d.name = "Sony Interactive Entertainment Wireless Controller";
    d.bus = 5;
    d.vendor = 0x054c;
    d.driver = "playstation";
    pad_buttons(d);
    d.keys.reset(BTN_C);
    d.keys.reset(BTN_Z);
    for (int a : {ABS_X, ABS_Y, ABS_RX, ABS_RY, ABS_Z, ABS_RZ}) d.abs[static_cast<size_t>(a)] = {true, 0, 255};
    for (int a : {ABS_HAT0X, ABS_HAT0Y}) d.abs[static_cast<size_t>(a)] = {true, -1, 1};
    return d;
}

int main() {
    Shortcut last = Shortcut::None;
    int backs = 0;
    std::vector<std::string> counts;
    Devices devs(Devices::Hooks{
        [&](Shortcut s) { last = s; },
        [&] { backs++; },
        [&](int k, int m, int p) { counts.push_back(std::to_string(k) + std::to_string(m) + std::to_string(p)); },
    });

    // ---- What a device is
    {
        DeviceInfo motion; // a pad's motion sensors: axes, no buttons
        motion.abs[ABS_X] = motion.abs[ABS_Y] = motion.abs[ABS_Z] = {true, -32768, 32767};
        motion.accelerometer = true;
        DeviceInfo touchpad; // a pad's touchpad: a left button, no motion
        touchpad.keys.set(BTN_LEFT);
        touchpad.keys.set(BTN_TOUCH);
        touchpad.abs[ABS_X] = touchpad.abs[ABS_Y] = {true, 0, 1920};
        check("a keyboard is a keyboard", keyboard().keyboard() && !keyboard().mouse() && !keyboard().gamepad());
        check("a mouse is a mouse", mouse(false).mouse() && !mouse(false).keyboard());
        check("a pad is a pad", xbox().gamepad() && !xbox().keyboard() && !xbox().mouse());
        check("a pad's motion sensors are nothing", !motion.gamepad() && !motion.mouse());
        check("a pad's touchpad is nothing", !touchpad.gamepad() && !touchpad.mouse());
    }

    // ---- A keyboard moving the zoomed part
    {
        mz::Zoom z(1920, 1080, 320, 170);
        mz::Zoom::use(&z);
        mz::Input in(mz::Input::Mode::Keyboard);
        Devices pd(Devices::Hooks{
            [&](Shortcut s) { if (s == Shortcut::Pan) z.toggle_pan(); }, nullptr, nullptr,
            [&](uint16_t c) { return in.pan_press(c, 0); }, [&](uint16_t c) { in.release(c, 0); }});
        int k = pd.add_fake(keyboard());
        z.closer();
        report(pd, k, {ev(EV_KEY, KEY_LEFTCTRL, 1)});
        report(pd, k, {ev(EV_KEY, KEY_LEFTALT, 1)});
        report(pd, k, {ev(EV_KEY, KEY_V, 1)});
        report(pd, k, {ev(EV_KEY, KEY_V, 0)});
        report(pd, k, {ev(EV_KEY, KEY_LEFTALT, 0)});
        report(pd, k, {ev(EV_KEY, KEY_LEFTCTRL, 0)});
        sent.clear();
        mz::Rect a, b, c;
        z.view(1920, 1080, a);
        report(pd, k, {ev(EV_KEY, KEY_RIGHT, 1)});
        in.tick(100);
        report(pd, k, {ev(EV_KEY, KEY_RIGHT, 0)});
        z.view(1920, 1080, b);
        check("Ctrl+Alt+V, then its Right moves the zoomed part", b.x > a.x && b.y == a.y);
        in.tick(200);
        z.view(1920, 1080, c);
        check("until it is let go", c.x == b.x);
        report(pd, k, {ev(EV_KEY, KEY_ENTER, 1)});
        report(pd, k, {ev(EV_KEY, KEY_ENTER, 0)});
        check("Enter ends that", !mz::Zoom::panning());
        expect("and none of it reached the PC", {});
        report(pd, k, {ev(EV_KEY, KEY_RIGHT, 1)});
        report(pd, k, {ev(EV_KEY, KEY_RIGHT, 0)});
        expect("then Right is the PC's", {"down 27 m0", "up 27 m0"});
        z.toggle_pan();
        report(pd, k, {ev(EV_KEY, KEY_LEFTSHIFT, 1)});
        report(pd, k, {ev(EV_KEY, KEY_A, 1)});
        report(pd, k, {ev(EV_KEY, KEY_A, 0)});
        report(pd, k, {ev(EV_KEY, KEY_LEFTSHIFT, 0)});
        expect("Shift held while panning, then A: Shift+A", {"down A0 m1", "down 41 m1", "up 41 m1", "up A0 m0"});
        z.toggle_pan();
        report(pd, k, {ev(EV_KEY, KEY_LEFT, 1)});
        pd.remove_fake(k);
        check("a keyboard unplugged with Left held stops it", in.next_tick() < 0);
        mz::Zoom::use(nullptr);
    }

    // ---- Keyboard
    int kb = devs.add_fake(keyboard());
    sent.clear();
    report(devs, kb, {ev(EV_KEY, KEY_A, 1)});
    report(devs, kb, {ev(EV_KEY, KEY_A, 2)});
    report(devs, kb, {ev(EV_KEY, KEY_A, 0)});
    expect("A pressed, repeated, let go", {"down 41 m0", "down 41 m0", "up 41 m0"});
    report(devs, kb, {ev(EV_KEY, KEY_LEFTSHIFT, 1)});
    report(devs, kb, {ev(EV_KEY, KEY_F5, 1)});
    report(devs, kb, {ev(EV_KEY, KEY_F5, 0)});
    report(devs, kb, {ev(EV_KEY, KEY_LEFTSHIFT, 0)});
    expect("Shift+F5", {"down A0 m1", "down 74 m1", "up 74 m1", "up A0 m0"});
    report(devs, kb, {ev(EV_KEY, KEY_LEFTCTRL, 1)});
    report(devs, kb, {ev(EV_KEY, KEY_RIGHTALT, 1)});
    report(devs, kb, {ev(EV_KEY, KEY_N, 1)});
    check("Ctrl+Alt+N on a USB keyboard is HDMI", last == Shortcut::Hdmi);
    report(devs, kb, {ev(EV_KEY, KEY_N, 0)});
    report(devs, kb, {ev(EV_KEY, KEY_M, 1)});
    check("Ctrl+Alt+M on a USB keyboard is the mode", last == Shortcut::Mode);
    report(devs, kb, {ev(EV_KEY, KEY_M, 0)});
    report(devs, kb, {ev(EV_KEY, KEY_EQUAL, 1)});
    check("Ctrl+Alt+= on a USB keyboard zooms in", last == Shortcut::ZoomIn);
    report(devs, kb, {ev(EV_KEY, KEY_EQUAL, 0)});
    report(devs, kb, {ev(EV_KEY, KEY_MINUS, 1)});
    check("Ctrl+Alt+- on a USB keyboard zooms out", last == Shortcut::ZoomOut);
    report(devs, kb, {ev(EV_KEY, KEY_MINUS, 0)});
    report(devs, kb, {ev(EV_KEY, KEY_LEFTSHIFT, 1)});
    report(devs, kb, {ev(EV_KEY, KEY_Q, 1)});
    check("Ctrl+Alt+Shift+Q on a USB keyboard ends the stream", last == Shortcut::Quit);
    report(devs, kb, {ev(EV_KEY, KEY_Q, 0)});
    report(devs, kb, {ev(EV_KEY, KEY_LEFTSHIFT, 0)});
    report(devs, kb, {ev(EV_KEY, KEY_RIGHTALT, 0)});
    report(devs, kb, {ev(EV_KEY, KEY_LEFTCTRL, 0)});
    expect("the shortcuts' letters stay off the PC",
           {"down A2 m2", "down A5 m6", "down A0 m7", "up A0 m6", "up A5 m2", "up A2 m0"});
    report(devs, kb, {ev(EV_KEY, KEY_W, 1)});
    devs.remove_fake(kb);
    expect("a keyboard unplugged with W held lets go of W", {"down 57 m0", "up 57 m0"});

    // ---- Mouse
    int ms = devs.add_fake(mouse(true));
    sent.clear();
    report(devs, ms, {ev(EV_REL, REL_X, 5), ev(EV_REL, REL_Y, -3), ev(EV_REL, REL_X, 2)});
    expect("a move, summed over a report", {"move 7 -3"});
    report(devs, ms, {ev(EV_REL, REL_WHEEL, 1), ev(EV_REL, REL_WHEEL_HI_RES, 120)});
    report(devs, ms, {ev(EV_REL, REL_WHEEL_HI_RES, 30)});
    report(devs, ms, {ev(EV_REL, REL_HWHEEL, -1), ev(EV_REL, REL_HWHEEL_HI_RES, -120)});
    expect("a fine wheel: its fine steps alone", {"wheel 120", "wheel 30", "hwheel -120"});
    report(devs, ms, {ev(EV_KEY, BTN_LEFT, 1)});
    report(devs, ms, {ev(EV_KEY, BTN_LEFT, 0)});
    check("the left button isn't a back button", backs == 0);
    report(devs, ms, {ev(EV_KEY, BTN_MIDDLE, 1)});
    report(devs, ms, {ev(EV_KEY, BTN_SIDE, 1)});
    check("the middle and side buttons tell the app", backs == 2);
    expect("buttons", {"press 1", "release 1", "press 2", "press 4"});
    devs.remove_fake(ms);
    expect("a mouse unplugged lets go of its buttons", {"release 2", "release 4"});
    int plain = devs.add_fake(mouse(false));
    sent.clear();
    report(devs, plain, {ev(EV_REL, REL_WHEEL, -2)});
    expect("a plain wheel: 120 a notch", {"wheel -240"});
    // The kernel's buffer ran over: the rest of that report is dropped.
    devs.feed(plain, ev(EV_REL, REL_X, 50));
    devs.feed(plain, ev(EV_SYN, SYN_DROPPED, 0));
    devs.feed(plain, ev(EV_REL, REL_X, 9));
    devs.feed(plain, ev(EV_SYN, SYN_REPORT, 0));
    report(devs, plain, {ev(EV_REL, REL_X, 1)});
    expect("after SYN_DROPPED, the next whole report", {"move 1 0"});
    devs.remove_fake(plain);
    sent.clear();

    // ---- Xbox pad on xpad
    int x = devs.add_fake(xbox());
    expect("an Xbox pad arrives as pad 0, analog triggers and rumble", {"arrive 0 mask1 type1 caps3"});
    report(devs, x, {ev(EV_KEY, BTN_SOUTH, 1)});
    report(devs, x, {ev(EV_KEY, BTN_SOUTH, 0), ev(EV_KEY, 0x133, 1)});
    expect("xpad: A, then X on 0x133", {"pad 0 mask1 b1000 lt0 rt0 l0,0 r0,0", "pad 0 mask1 b4000 lt0 rt0 l0,0 r0,0"});
    report(devs, x, {ev(EV_KEY, 0x133, 0), ev(EV_ABS, ABS_Y, -32768), ev(EV_ABS, ABS_RX, 32767), ev(EV_ABS, ABS_Z, 255)});
    expect("sticks with up as positive, a trigger", {"pad 0 mask1 b0 lt255 rt0 l0,32767 r32767,0"});
    report(devs, x, {ev(EV_ABS, ABS_Y, 0), ev(EV_ABS, ABS_RX, 0), ev(EV_ABS, ABS_Z, 0), ev(EV_ABS, ABS_HAT0Y, -1),
                     ev(EV_ABS, ABS_HAT0X, 1)});
    expect("the d-pad from the hat", {"pad 0 mask1 b9 lt0 rt0 l0,0 r0,0"});
    report(devs, x, {ev(EV_ABS, ABS_HAT0Y, 0), ev(EV_ABS, ABS_HAT0X, 0)});
    report(devs, x, {ev(EV_ABS, ABS_HAT0X, 0)});
    expect("no change, nothing sent", {"pad 0 mask1 b0 lt0 rt0 l0,0 r0,0"});
    last = Shortcut::None;
    report(devs, x, {ev(EV_KEY, BTN_START, 1), ev(EV_KEY, BTN_SELECT, 1), ev(EV_KEY, BTN_TL, 1)});
    check("Start+Select+LB isn't enough", last == Shortcut::None);
    report(devs, x, {ev(EV_KEY, BTN_TR, 1)});
    check("Start+Select+LB+RB ends the stream", last == Shortcut::Quit);
    report(devs, x, {ev(EV_KEY, BTN_START, 0), ev(EV_KEY, BTN_SELECT, 0), ev(EV_KEY, BTN_TL, 0), ev(EV_KEY, BTN_TR, 0)});
    sent.clear();

    // ---- DualShock 4: 0x133 is the top button (Y), sticks 0..255.
    int ds = devs.add_fake(dualshock());
    expect("a DualShock arrives as pad 1, PlayStation", {"arrive 1 mask3 type2 caps1"});
    report(devs, ds, {ev(EV_KEY, 0x133, 1), ev(EV_KEY, 0x134, 1), ev(EV_ABS, ABS_X, 0), ev(EV_ABS, ABS_RY, 255)});
    expect("DualShock: triangle Y, square X, stick ends",
           {"pad 1 mask3 bC000 lt0 rt0 l-32767,0 r0,-32767"});
    devs.remove_fake(x);
    expect("the Xbox pad unplugged: pad 0 leaves the mask", {"pad 0 mask2 b0 lt0 rt0 l0,0 r0,0"});
    int x2 = devs.add_fake(xbox());
    expect("the next pad takes the free number", {"arrive 0 mask3 type1 caps3"});
    devs.remove_fake(x2);
    devs.remove_fake(ds);
    sent.clear();

    // ---- An Xbox pad over Bluetooth: buttons A B C X Y Z, the right
    // stick on Z and RZ, triggers as brake and gas.
    {
        DeviceInfo d;
        d.bus = 5;
        d.vendor = 0x045e;
        pad_buttons(d);
        for (int a : {ABS_X, ABS_Y, ABS_Z, ABS_RZ}) d.abs[static_cast<size_t>(a)] = {true, 0, 65535};
        for (int a : {ABS_BRAKE, ABS_GAS}) d.abs[static_cast<size_t>(a)] = {true, 0, 1023};
        int bt = devs.add_fake(d);
        sent.clear();
        report(devs, bt, {ev(EV_ABS, ABS_Z, 65535), ev(EV_ABS, ABS_GAS, 1023), ev(EV_KEY, 0x133, 1)});
        expect("Xbox over Bluetooth: right stick on Z, gas as RT, X on 0x133",
               {"pad 0 mask1 b4000 lt0 rt255 l0,0 r32767,0"});
        devs.remove_fake(bt);
        sent.clear();
    }

    // ---- A plain USB joystick-style pad: numbered buttons.
    {
        DeviceInfo d;
        d.bus = 3;
        for (int b = BTN_TRIGGER; b <= BTN_BASE6; b++) d.keys.set(static_cast<size_t>(b));
        for (int a : {ABS_X, ABS_Y}) d.abs[static_cast<size_t>(a)] = {true, 0, 255};
        int j = devs.add_fake(d);
        sent.clear();
        report(devs, j, {ev(EV_ABS, ABS_X, 128), ev(EV_ABS, ABS_Y, 128), ev(EV_KEY, BTN_THUMB, 1), ev(EV_KEY, BTN_BASE, 1)});
        expect("numbered buttons: 2 is A, 7 is the left trigger", {"pad 0 mask1 b1000 lt255 rt0 l128,-128 r0,0"});
        devs.remove_fake(j);
        sent.clear();
    }

    // ---- Rumble asks wake the loop; with no pad there, nothing happens.
    {
        int woke = 0;
        devs.set_wake([&] { woke++; });
        devs.rumble(0, 30000, 10000);
        devs.rumble(99, 1, 1); // no such pad
        devs.apply_rumble();
        check("rumble wakes the loop once, and is safe with no pad", woke == 1);
    }
    check("counts went up and down", counts.size() > 4 && counts.back() == "000");

    // ---- Where the picture goes on a TV
    {
        auto p = mz::Hdmi::place(640, 360, 1920, 1080, false);
        check("16:9 on a 16:9 TV fills it", p.dx == 0 && p.dy == 0 && p.dw == 1920 && p.dh == 1080 && p.sw == 640);
        p = mz::Hdmi::place(640, 480, 1920, 1080, false);
        check("4:3, whole: bars left and right", p.dx == 240 && p.dw == 1440 && p.dh == 1080);
        p = mz::Hdmi::place(640, 480, 1920, 1080, true);
        check("4:3, fill: the middle rows, the whole TV",
              p.sx == 0 && p.sw == 640 && p.sy == 60 && p.sh == 360 && p.dw == 1920 && p.dh == 1080);
        p = mz::Hdmi::place(854, 480, 1280, 720, true);
        check("854x480 on 720p: about all of it", p.sw >= 852 && p.sh == 480 && p.dw == 1280);
    }

    // ---- Which TV mode, within the display hardware's budget
    {
        using H = mz::Hdmi;
        // The 0.3.0 layout on a 1920x1200 monitor: the video over a black
        // layer cost more than vc4 allows, so it refused every frame.
        uint64_t old_layout = H::video_load(1920, 1200, 60) + 1920ull * 1200 * 60 / 4;
        check("video over black at 1920x1200@60 was over vc4's budget", old_layout > H::kLoadLimit);
        check("the video alone at 1920x1200@60 fits", H::video_load(1920, 1200, 60) < H::kLoadLimit);
        auto mode = [](int w, int h, int hz, bool preferred, bool interlaced = false) {
            drmModeModeInfo m{};
            m.hdisplay = static_cast<uint16_t>(w);
            m.vdisplay = static_cast<uint16_t>(h);
            m.vrefresh = static_cast<uint32_t>(hz);
            m.type = preferred ? DRM_MODE_TYPE_PREFERRED : 0;
            m.flags = interlaced ? DRM_MODE_FLAG_INTERLACE : 0;
            return m;
        };
        drmModeModeInfo monitor[] = {mode(1280, 720, 60, false), mode(1920, 1200, 60, true), mode(1920, 1080, 120, false),
                                     mode(2560, 1440, 60, false), mode(1920, 1080, 60, false),
                                     mode(1920, 1080, 60, false, true)};
        auto m = H::modes_to_try(monitor, 6);
        check("modes: the monitor's own first, then smaller; none too costly, wide or interlaced",
              m.size() == 3 && m[0].vdisplay == 1200 && m[1].vdisplay == 1080 && m[1].vrefresh == 60 &&
                  m[2].hdisplay == 1280);
        drmModeModeInfo tv4k[] = {mode(3840, 2160, 60, true), mode(1920, 1080, 60, false), mode(1280, 720, 60, false)};
        m = H::modes_to_try(tv4k, 3);
        check("a 4K TV: 1080p first", m.size() == 2 && m[0].hdisplay == 1920 && m[0].vdisplay == 1080);
    }

    {
        // The panel's note while on HDMI.
        check("stream line before a second's measured", mz::stream_line(1920, 1080, -1, 30) == "PC 1920X1080 30 FPS");
        auto n1 = mz::stats_text(29, 30, 3.84, 58, 1, 200, 5.2, 11.6);
        check("the numbers", n1.size() == 3 && n1[0] == "29/30 FPS  3.8 MBPS" && n1[1] == "NET 58 MS  LOST 1%" &&
                                 n1[2] == "PC 5 MS  DECODE 12 MS");
        auto n2 = mz::stats_text(0, 60, 0, -1, 0, 0, 0, 0);
        check("the numbers, none known", n2[1] == "NET -  LOST 0%" && n2[2] == "DECODE 0 MS");
        check("stream line with frames", mz::stream_line(1280, 720, 58, 60) == "PC 1280X720 58/60 FPS");
        check("30 frames in a second is 30", mz::measured_fps(30, 1000, 30) == 30);
        check("a second measured short isn't 31 of 30", mz::measured_fps(31, 1000, 30) == 30);
        check("a late tick counts the time it took", mz::measured_fps(36, 1200, 60) == 30);
        check("nothing in a second is 0", mz::measured_fps(0, 1000, 30) == 0 && mz::measured_fps(5, 0, 30) == 0);
        mz::HdmiNote n;
        n.stream = mz::stream_line(1920, 1080, 29, 30);
        n.tv = "TV 1920X1200 60HZ - NO PICTURE: ERR 28";
        n.tv_bad = true;
        n.decoder = "HARDWARE DECODE  8 MS";
        n.label = "AIR MOUSE";
        // Drawn into a screen with a border of guard pixels: nothing may
        // land outside it, on the panel or a much smaller screen.
        for (auto [w, h] : {std::pair{320, 170}, std::pair{120, 60}}) {
            const int g = 4, W = w + 2 * g, H = h + 2 * g;
            std::vector<uint16_t> px(static_cast<size_t>(W) * H, 0xABCD), inner(static_cast<size_t>(w) * h);
            mz::draw_hdmi_note(inner.data(), w, h, n);
            for (int y = 0; y < h; y++)
                std::copy_n(&inner[static_cast<size_t>(y) * w], w, &px[static_cast<size_t>(y + g) * W + g]);
            bool guard = true;
            for (int y = 0; y < H; y++)
                for (int x = 0; x < W; x++)
                    if ((x < g || y < g || x >= W - g || y >= H - g) && px[static_cast<size_t>(y) * W + x] != 0xABCD)
                        guard = false;
            check("the note stays on the screen", guard);
        }
        // On the panel every line shows, below the strip at the top.
        std::vector<uint16_t> px(320 * 170);
        mz::draw_hdmi_note(px.data(), 320, 170, n);
        uint16_t bg = px[0];
        int first = -1, last = -1, rows = 0;
        for (int y = 0; y < 170; y++) {
            bool any = false;
            for (int x = 0; x < 320; x++) any |= px[static_cast<size_t>(y) * 320 + x] != bg;
            if (any) {
                if (first < 0) first = y;
                last = y;
                rows++;
            }
        }
        check("the note sits below the top strip and above the bottom", first >= 22 && last < 170);
        check("all six lines are drawn", rows >= 21 + 14 + 7 + 7 + 14 + 7);
    }

    printf(failures ? "%d failed\n" : "all passed\n", failures);
    return failures ? 1 : 0;
}
