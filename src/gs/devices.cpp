// moonzero-gs: USB and Bluetooth keyboards, mice and gamepads (devices.hpp).
//
// Copyright (C) 2026 Tri Nguyen
// SPDX-License-Identifier: GPL-3.0-or-later
#include "devices.hpp"

#include "util.hpp"
#include "zoom.hpp"

#include <Limelight.h>

#include <algorithm>
#include <cerrno>
#include <climits>
#include <cmath>
#include <cstring>
#include <dirent.h>
#include <fcntl.h>
#include <poll.h>
#include <sys/inotify.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <unistd.h>

namespace mz {

namespace {

// Only devices on these buses are plugged in: the CardputerZero's own
// keyboard is on I2C, the shell's typing device is virtual.
constexpr uint16_t kBusUsb = 0x03, kBusBluetooth = 0x05;
constexpr uint16_t kMicrosoft = 0x045e, kSony = 0x054c;
constexpr int kMaxPads = 4; // what GeForce Experience took; Sunshine takes more

template <size_t N> void bits_of(int fd, unsigned type, std::bitset<N> &out) {
    uint8_t buf[(N + 7) / 8] = {};
    if (ioctl(fd, EVIOCGBIT(type, sizeof buf), buf) < 0) return;
    for (size_t i = 0; i < N; i++)
        if (buf[i / 8] & (1u << (i % 8))) out.set(i);
}

uint8_t modifier_of(uint16_t code) {
    switch (code) {
    case KEY_LEFTSHIFT:
    case KEY_RIGHTSHIFT: return MODIFIER_SHIFT;
    case KEY_LEFTCTRL:
    case KEY_RIGHTCTRL: return MODIFIER_CTRL;
    case KEY_LEFTALT:
    case KEY_RIGHTALT: return MODIFIER_ALT;
    case KEY_LEFTMETA:
    case KEY_RIGHTMETA: return MODIFIER_META;
    default: return 0;
    }
}

void send_key(uint16_t vk, bool down, uint8_t mods) {
    LiSendKeyboardEvent(static_cast<short>(0x8000 | vk), down ? KEY_ACTION_DOWN : KEY_ACTION_UP,
                        static_cast<char>(mods));
}

int mouse_button_of(uint16_t code) {
    switch (code) {
    case BTN_LEFT: return BUTTON_LEFT;
    case BTN_RIGHT: return BUTTON_RIGHT;
    case BTN_MIDDLE: return BUTTON_MIDDLE;
    case BTN_SIDE:
    case BTN_BACK: return BUTTON_X1;
    case BTN_EXTRA:
    case BTN_FORWARD: return BUTTON_X2;
    default: return 0;
    }
}

bool pad_code(uint16_t code) {
    return (code >= BTN_JOYSTICK && code < 0x140) || (code >= BTN_DPAD_UP && code <= BTN_DPAD_RIGHT) ||
           (code >= BTN_TRIGGER_HAPPY1 && code <= BTN_TRIGGER_HAPPY4);
}

short stick(int v, const DeviceInfo::Axis &a, bool invert) {
    double half = (static_cast<double>(a.max) - a.min) / 2;
    if (half <= 0) return 0;
    double t = (v - (static_cast<double>(a.min) + a.max) / 2) / half;
    t = std::clamp(invert ? -t : t, -1.0, 1.0);
    return static_cast<short>(std::lround(t * 32767));
}

uint8_t trigger(int v, const DeviceInfo::Axis &a) {
    if (a.max <= a.min) return 0;
    double t = (static_cast<double>(v) - a.min) / (static_cast<double>(a.max) - a.min);
    return static_cast<uint8_t>(std::lround(std::clamp(t, 0.0, 1.0) * 255));
}

std::string driver_of(const std::string &path) {
    // /dev/input/event3 -> /sys/class/input/event3/device/device/driver
    std::string node = path.substr(path.rfind('/') + 1);
    std::string link = "/sys/class/input/" + node + "/device/device/driver";
    char buf[256];
    ssize_t n = readlink(link.c_str(), buf, sizeof buf - 1);
    if (n <= 0) return "";
    buf[n] = 0;
    const char *slash = strrchr(buf, '/');
    return slash ? slash + 1 : buf;
}

} // namespace

// ---- What a device is

bool DeviceInfo::keyboard() const {
    return keys[KEY_A] && keys[KEY_Z] && keys[KEY_SPACE] && keys[KEY_ENTER];
}

bool DeviceInfo::mouse() const { return rels[REL_X] && rels[REL_Y] && keys[BTN_LEFT]; }

bool DeviceInfo::gamepad() const {
    return !accelerometer && abs[ABS_X].on && abs[ABS_Y].on && (keys[BTN_SOUTH] || keys[BTN_TRIGGER]);
}

// ---- Pad

Pad::Pad(const DeviceInfo &d) {
    std::copy(d.abs.begin(), d.abs.end(), ax_);
    joystick_ = !d.keys[BTN_SOUTH] && d.keys[BTN_TRIGGER];
    // Linux names the top and left buttons BTN_NORTH (0x133) and BTN_WEST
    // (0x134), and most drivers follow that. xpad, and Xbox pads over
    // Bluetooth, which number the buttons A B C X Y Z, put X on 0x133.
    xbox_letters_ = d.driver == "xpad" || d.vendor == kMicrosoft || (d.keys[BTN_C] && d.keys[BTN_Z]);
    auto on = [&](int a) { return d.abs[static_cast<size_t>(a)].on; };
    if (on(ABS_RX) && on(ABS_RY)) {
        // xpad, PlayStation and Nintendo pads: the triggers on Z and RZ.
        rs_x_ = ABS_RX;
        rs_y_ = ABS_RY;
        lt_axis_ = on(ABS_Z) ? ABS_Z : on(ABS_BRAKE) ? ABS_BRAKE : -1;
        rt_axis_ = on(ABS_RZ) ? ABS_RZ : on(ABS_GAS) ? ABS_GAS : -1;
    } else if (on(ABS_Z) && on(ABS_RZ)) {
        // HID pads, Xbox ones over Bluetooth among them: the right stick on
        // Z and RZ, the triggers as brake and gas.
        rs_x_ = ABS_Z;
        rs_y_ = ABS_RZ;
        lt_axis_ = on(ABS_BRAKE) ? ABS_BRAKE : -1;
        rt_axis_ = on(ABS_GAS) ? ABS_GAS : -1;
    } else {
        lt_axis_ = on(ABS_BRAKE) ? ABS_BRAKE : -1;
        rt_axis_ = on(ABS_GAS) ? ABS_GAS : -1;
    }
    // Nintendo's pads stay "unknown": their buttons are sent by place, as
    // an Xbox pad's, and the PC must not swap them again.
    type_ = d.vendor == kMicrosoft ? LI_CTYPE_XBOX : d.vendor == kSony ? LI_CTYPE_PS : LI_CTYPE_UNKNOWN;
    rumble_ = d.rumble;
}

int Pad::flag_for(uint16_t code) const {
    if (joystick_ && code >= BTN_TRIGGER && code <= BTN_BASE6) {
        // Numbered buttons, laid out as most DirectInput pads are.
        static const int numbered[] = {X_FLAG, A_FLAG,    B_FLAG,    Y_FLAG,      LB_FLAG,     RB_FLAG,
                                       0,      0,         BACK_FLAG, PLAY_FLAG,   LS_CLK_FLAG, RS_CLK_FLAG};
        return numbered[code - BTN_TRIGGER];
    }
    switch (code) {
    case BTN_SOUTH: return A_FLAG;
    case BTN_EAST: return B_FLAG;
    case BTN_NORTH: return xbox_letters_ ? X_FLAG : Y_FLAG;
    case BTN_WEST: return xbox_letters_ ? Y_FLAG : X_FLAG;
    case BTN_TL: return LB_FLAG;
    case BTN_TR: return RB_FLAG;
    case BTN_SELECT: return BACK_FLAG;
    case BTN_START: return PLAY_FLAG;
    case BTN_MODE: return SPECIAL_FLAG;
    case BTN_THUMBL: return LS_CLK_FLAG;
    case BTN_THUMBR: return RS_CLK_FLAG;
    case BTN_DPAD_UP: return UP_FLAG;
    case BTN_DPAD_DOWN: return DOWN_FLAG;
    case BTN_DPAD_LEFT: return LEFT_FLAG;
    case BTN_DPAD_RIGHT: return RIGHT_FLAG;
    // xpad's d-pad as buttons, on wireless pads.
    case BTN_TRIGGER_HAPPY1: return LEFT_FLAG;
    case BTN_TRIGGER_HAPPY2: return RIGHT_FLAG;
    case BTN_TRIGGER_HAPPY3: return UP_FLAG;
    case BTN_TRIGGER_HAPPY4: return DOWN_FLAG;
    default: return 0;
    }
}

void Pad::button(int flag, bool down) {
    int was = buttons_;
    buttons_ = down ? (buttons_ | flag) : (buttons_ & ~flag);
    if (buttons_ != was) changed_ = true;
}

void Pad::event(const input_event &e) {
    if (e.type == EV_KEY) {
        bool down = e.value != 0;
        // Triggers that are only buttons: all or nothing.
        if (e.code == BTN_TL2 || (joystick_ && e.code == BTN_BASE)) {
            if (lt_axis_ < 0 && lt_ != (down ? 255 : 0)) {
                lt_ = down ? 255 : 0;
                changed_ = true;
            }
            return;
        }
        if (e.code == BTN_TR2 || (joystick_ && e.code == BTN_BASE2)) {
            if (rt_axis_ < 0 && rt_ != (down ? 255 : 0)) {
                rt_ = down ? 255 : 0;
                changed_ = true;
            }
            return;
        }
        if (int f = flag_for(e.code)) button(f, down);
        return;
    }
    if (e.type != EV_ABS || e.code >= ABS_CNT) return;
    const auto &a = ax_[e.code];
    auto set = [&](auto &field, auto value) {
        if (field != value) {
            field = value;
            changed_ = true;
        }
    };
    int code = e.code;
    if (code == ABS_X) set(lx_, stick(e.value, a, false));
    else if (code == ABS_Y) set(ly_, stick(e.value, a, true)); // Linux's down is the PC's up
    else if (code == rs_x_) set(rx_, stick(e.value, a, false));
    else if (code == rs_y_) set(ry_, stick(e.value, a, true));
    else if (code == lt_axis_) set(lt_, trigger(e.value, a));
    else if (code == rt_axis_) set(rt_, trigger(e.value, a));
    else if (code == ABS_HAT0X || code == ABS_HAT0Y) {
        int v = e.value < 0 ? -1 : e.value > 0 ? 1 : 0;
        (code == ABS_HAT0X ? hat_x_ : hat_y_) = v;
        int hat = (hat_x_ < 0 ? LEFT_FLAG : 0) | (hat_x_ > 0 ? RIGHT_FLAG : 0) | (hat_y_ < 0 ? UP_FLAG : 0) |
                  (hat_y_ > 0 ? DOWN_FLAG : 0);
        int dpad = UP_FLAG | DOWN_FLAG | LEFT_FLAG | RIGHT_FLAG;
        set(buttons_, (buttons_ & ~dpad) | hat);
    }
}

bool Pad::take_changed() {
    bool c = changed_;
    changed_ = false;
    return c;
}

uint32_t Pad::supported() const {
    return A_FLAG | B_FLAG | X_FLAG | Y_FLAG | UP_FLAG | DOWN_FLAG | LEFT_FLAG | RIGHT_FLAG | LB_FLAG | RB_FLAG |
           PLAY_FLAG | BACK_FLAG | LS_CLK_FLAG | RS_CLK_FLAG | SPECIAL_FLAG;
}

uint16_t Pad::capabilities() const {
    return static_cast<uint16_t>((lt_axis_ >= 0 && rt_axis_ >= 0 ? LI_CCAP_ANALOG_TRIGGERS : 0) |
                                 (rumble_ ? LI_CCAP_RUMBLE : 0));
}

bool Pad::quit_combo() const {
    int all = PLAY_FLAG | BACK_FLAG | LB_FLAG | RB_FLAG;
    return (buttons_ & all) == all;
}

// ---- Devices

Devices::Devices(Hooks hooks) : hooks_(std::move(hooks)) {}

Devices::~Devices() {
    for (auto &d : devs_) {
        if (d->ff_id >= 0 && d->fd >= 0) ioctl(d->fd, EVIOCRMFF, d->ff_id);
        if (d->fd >= 0) close(d->fd);
    }
    if (inotify_ >= 0) close(inotify_);
}

void Devices::start() {
    inotify_ = inotify_init1(IN_NONBLOCK | IN_CLOEXEC);
    if (inotify_ >= 0 && inotify_add_watch(inotify_, "/dev/input", IN_CREATE | IN_DELETE | IN_ATTRIB | IN_MOVED_TO) < 0) {
        close(inotify_);
        inotify_ = -1;
    }
    scan();
    // Without inotify, look again every 2 s for a device plugged in.
    if (inotify_ < 0) rescan_at_ = now_ms() + 2000;
}

bool Devices::probe(int fd, const std::string &path, DeviceInfo &d) const {
    input_id id{};
    if (ioctl(fd, EVIOCGID, &id) < 0) return false;
    if (id.bustype != kBusUsb && id.bustype != kBusBluetooth) return false;
    char name[128] = {};
    ioctl(fd, EVIOCGNAME(sizeof name - 1), name);
    d.name = name;
    d.bus = id.bustype;
    d.vendor = id.vendor;
    d.product = id.product;
    std::bitset<EV_CNT> types;
    bits_of(fd, 0, types);
    if (types[EV_KEY]) bits_of(fd, EV_KEY, d.keys);
    if (types[EV_REL]) bits_of(fd, EV_REL, d.rels);
    if (types[EV_ABS]) {
        std::bitset<ABS_CNT> abs;
        bits_of(fd, EV_ABS, abs);
        for (size_t i = 0; i < ABS_CNT; i++) {
            input_absinfo ai{};
            if (abs[i] && ioctl(fd, EVIOCGABS(i), &ai) == 0) d.abs[i] = {true, ai.minimum, ai.maximum};
        }
    }
    if (types[EV_FF]) {
        std::bitset<FF_CNT> ff;
        bits_of(fd, EV_FF, ff);
        d.rumble = ff[FF_RUMBLE];
    }
    uint8_t props[(INPUT_PROP_CNT + 7) / 8] = {};
    if (ioctl(fd, EVIOCGPROP(sizeof props), props) >= 0)
        d.accelerometer = props[INPUT_PROP_ACCELEROMETER / 8] & (1u << (INPUT_PROP_ACCELEROMETER % 8));
    d.driver = driver_of(path);
    return d.keyboard() || d.mouse() || d.gamepad();
}

void Devices::scan() {
    std::set<std::string> seen;
    // Plugged-in devices come and go under any number: a scan of the
    // folder is how to find them. The device's own keyboard is on I2C and
    // never matches (probe()).
    DIR *dir = opendir("/dev/input");
    if (dir) {
        while (dirent *e = readdir(dir)) {
            if (strncmp(e->d_name, "event", 5) != 0) continue;
            std::string path = std::string("/dev/input/") + e->d_name;
            struct stat st {};
            if (stat(path.c_str(), &st) != 0 || !S_ISCHR(st.st_mode)) continue;
            seen.insert(path);
            uint64_t rdev = st.st_rdev;
            auto known = std::find_if(devs_.begin(), devs_.end(), [&](const auto &d) { return d->path == path; });
            if (known != devs_.end()) {
                if ((*known)->rdev == rdev) continue;
                remove((*known)->id); // another device under the same name
            }
            auto sk = skipped_.find(path);
            if (sk != skipped_.end() && sk->second == rdev) continue;
            // Read-write for rumble; read-only will do for the rest.
            int fd = open(path.c_str(), O_RDWR | O_NONBLOCK | O_CLOEXEC);
            if (fd < 0 && (errno == EACCES || errno == EPERM)) fd = open(path.c_str(), O_RDONLY | O_NONBLOCK | O_CLOEXEC);
            if (fd < 0) {
                // Udev may not have opened it to us yet: an attribute
                // change brings another try.
                if ((errno == EACCES || errno == EPERM) && !told_denied_) {
                    logf("can't read %s: %s (is the user in the input group?)", path.c_str(), strerror(errno));
                    told_denied_ = true;
                }
                continue;
            }
            DeviceInfo info;
            if (!probe(fd, path, info)) {
                close(fd);
                skipped_[path] = rdev;
                continue;
            }
            Dev d;
            d.fd = fd;
            d.path = path;
            d.rdev = rdev;
            d.info = std::move(info);
            add(std::move(d));
        }
        closedir(dir);
    }
    std::vector<int> gone;
    for (const auto &d : devs_)
        if (d->fd >= 0 && !seen.count(d->path)) gone.push_back(d->id);
    for (int id : gone) remove(id);
    for (auto it = skipped_.begin(); it != skipped_.end();)
        it = seen.count(it->first) ? std::next(it) : skipped_.erase(it);
    report();
}

Devices::Dev &Devices::add(Dev d) {
    d.id = next_id_++;
    const DeviceInfo &i = d.info;
    if (i.gamepad()) {
        int n = 0;
        while (n < kMaxPads && (pad_mask_ & (1u << n))) n++;
        if (n < kMaxPads) {
            d.pad = std::make_unique<Pad>(i);
            d.pad_no = n;
            pad_mask_ = static_cast<uint16_t>(pad_mask_ | (1u << n));
            LiSendControllerArrivalEvent(static_cast<uint8_t>(n), pad_mask_, d.pad->type(), d.pad->supported(),
                                         d.pad->capabilities());
        }
    }
    logf("%s %04x:%04x \"%s\"%s%s%s%s", i.bus == kBusBluetooth ? "bluetooth" : "usb", i.vendor, i.product,
         i.name.c_str(), i.keyboard() ? " keyboard" : "", i.mouse() ? " mouse" : "",
         d.pad ? " gamepad" : "", d.pad && i.rumble ? " (rumble)" : "");
    devs_.push_back(std::make_unique<Dev>(std::move(d)));
    return *devs_.back();
}

static bool is_shift(uint16_t code) { return code == KEY_LEFTSHIFT || code == KEY_RIGHTSHIFT; }

void Devices::remove(int id) {
    auto it = std::find_if(devs_.begin(), devs_.end(), [&](const auto &d) { return d->id == id; });
    if (it == devs_.end()) return;
    Dev &d = **it;
    // Nothing it held stays held on the PC.
    for (auto h = held_.begin(); h != held_.end();) {
        if (h->second.dev == id) {
            uint16_t vk = h->second.vk;
            if (is_shift(h->first) && hooks_.pan_release) hooks_.pan_release(h->first);
            h = held_.erase(h);
            send_key(vk, false, modifiers());
        } else {
            ++h;
        }
    }
    for (auto k = pan_keys_.begin(); k != pan_keys_.end();) {
        if (k->second != id) {
            ++k;
            continue;
        }
        if (hooks_.pan_release) hooks_.pan_release(k->first);
        k = pan_keys_.erase(k);
    }
    for (int b : d.buttons) LiSendMouseButtonEvent(BUTTON_ACTION_RELEASE, b);
    pad_gone(d);
    if (d.fd >= 0) {
        if (d.ff_id >= 0) ioctl(d.fd, EVIOCRMFF, d.ff_id);
        close(d.fd);
    }
    logf("gone: \"%s\"", d.info.name.c_str());
    devs_.erase(it);
    report();
}

void Devices::pad_gone(Dev &d) {
    if (d.pad_no < 0) return;
    pad_mask_ = static_cast<uint16_t>(pad_mask_ & ~(1u << d.pad_no));
    // An empty event with the pad's bit cleared: unplugged, for the PC.
    LiSendMultiControllerEvent(static_cast<uint8_t>(d.pad_no), pad_mask_, 0, 0, 0, 0, 0, 0, 0);
    d.pad_no = -1;
    d.pad.reset();
}

void Devices::add_fds(std::vector<pollfd> &p) const {
    if (inotify_ >= 0) p.push_back({inotify_, POLLIN, 0});
    for (const auto &d : devs_)
        if (d->fd >= 0) p.push_back({d->fd, POLLIN, 0});
}

void Devices::handle(const std::vector<pollfd> &p) {
    std::vector<int> gone;
    for (const auto &pf : p) {
        if (!pf.revents) continue;
        if (pf.fd == inotify_ && inotify_ >= 0) {
            char buf[4096];
            while (read(inotify_, buf, sizeof buf) > 0) {
            }
            // Let udev finish with the node (its group, its links) first.
            rescan_at_ = now_ms() + 300;
            continue;
        }
        auto it = std::find_if(devs_.begin(), devs_.end(), [&](const auto &d) { return d->fd == pf.fd; });
        if (it == devs_.end()) continue;
        Dev &d = **it;
        if (pf.revents & (POLLERR | POLLHUP | POLLNVAL)) {
            gone.push_back(d.id);
            continue;
        }
        input_event ev[64];
        for (;;) {
            ssize_t n = read(d.fd, ev, sizeof ev);
            if (n < 0) {
                if (errno == EINTR) continue;
                if (errno != EAGAIN) gone.push_back(d.id); // unplugged: ENODEV
                break;
            }
            if (n == 0) break;
            for (size_t i = 0; i < static_cast<size_t>(n) / sizeof(input_event); i++) on_event(d, ev[i]);
            if (static_cast<size_t>(n) < sizeof ev) break;
        }
    }
    for (int id : gone) remove(id);
}

int64_t Devices::next_wake() const { return rescan_at_; }

void Devices::tick(int64_t now) {
    if (rescan_at_ < 0 || now < rescan_at_) return;
    rescan_at_ = inotify_ < 0 ? now + 2000 : -1;
    scan();
}

void Devices::on_event(Dev &d, const input_event &e) {
    if (e.type == EV_SYN) {
        if (e.code == SYN_DROPPED) {
            // The kernel's buffer ran over: what came was cut short.
            d.dropped = true;
        } else if (e.code == SYN_REPORT) {
            if (d.dropped) {
                d.dropped = false;
                d.dx = d.dy = d.wheel = d.hwheel = 0;
                return;
            }
            flush_mouse(d);
            if (d.pad && d.pad->take_changed()) send_pad(d);
        }
        return;
    }
    if (d.dropped) return;
    switch (e.type) {
    case EV_KEY:
        if (d.pad && pad_code(e.code)) {
            d.pad->event(e);
        } else if (e.code >= BTN_MOUSE && e.code < BTN_JOYSTICK) {
            if (d.info.mouse()) mouse_button(d, e.code, e.value);
        } else if (e.code < BTN_MISC && d.info.keyboard()) {
            key(d, e.code, e.value);
        }
        break;
    case EV_REL:
        if (!d.info.mouse()) break;
        switch (e.code) {
        case REL_X: d.dx += e.value; break;
        case REL_Y: d.dy += e.value; break;
        // A wheel with fine steps sends both: the fine one counts.
        case REL_WHEEL_HI_RES: d.wheel += e.value; break;
        case REL_WHEEL:
            if (!d.info.rels[REL_WHEEL_HI_RES]) d.wheel += e.value * 120;
            break;
        case REL_HWHEEL_HI_RES: d.hwheel += e.value; break;
        case REL_HWHEEL:
            if (!d.info.rels[REL_HWHEEL_HI_RES]) d.hwheel += e.value * 120;
            break;
        default: break;
        }
        break;
    case EV_ABS:
        if (d.pad) d.pad->event(e);
        break;
    default: break;
    }
}

uint8_t Devices::modifiers() const {
    uint8_t m = 0;
    for (const auto &h : held_) m |= modifier_of(h.first);
    return m;
}

void Devices::key(Dev &d, uint16_t code, int value) {
    if (value == 1) {
        Shortcut s = shortcut_for(code, modifiers());
        if (s != Shortcut::None) {
            shortcut_keys_.insert(code);
            if (hooks_.shortcut) hooks_.shortcut(s);
            return;
        }
        shortcut_keys_.erase(code);
        if (held_.count(code) || pan_keys_.count(code)) return; // another keyboard holds it already
        if (hooks_.pan_press && hooks_.pan_press(code)) {
            pan_keys_[code] = d.id;
            return;
        }
        uint16_t vk = Input::vk_for_code(code);
        if (!vk) return;
        held_[code] = Held{vk, d.id};
        send_key(vk, true, modifiers());
    } else if (value == 2) {
        // A held key repeats on the PC as it would there.
        auto it = held_.find(code);
        if (it != held_.end() && it->second.dev == d.id) send_key(it->second.vk, true, modifiers());
    } else if (value == 0) {
        if (shortcut_keys_.erase(code)) return;
        auto pan = pan_keys_.find(code);
        if (pan != pan_keys_.end() && pan->second == d.id) {
            pan_keys_.erase(pan);
            if (hooks_.pan_release) hooks_.pan_release(code);
            return;
        }
        auto it = held_.find(code);
        if (it == held_.end() || it->second.dev != d.id) return;
        uint16_t vk = it->second.vk;
        held_.erase(it);
        send_key(vk, false, modifiers());
        if (is_shift(code) && hooks_.pan_release) hooks_.pan_release(code);
    }
}

void Devices::mouse_button(Dev &d, uint16_t code, int value) {
    int b = mouse_button_of(code);
    if (!b || value == 2) return;
    if (value) {
        // Gh0st's shell reads the mouse too, and taps Esc for these.
        if (code != BTN_LEFT && code != BTN_RIGHT && hooks_.mouse_back) hooks_.mouse_back();
        Zoom::end_pan(); // a click lands where it can be seen
        if (d.buttons.insert(b).second) LiSendMouseButtonEvent(BUTTON_ACTION_PRESS, b);
    } else if (d.buttons.erase(b)) {
        LiSendMouseButtonEvent(BUTTON_ACTION_RELEASE, b);
    }
}

void Devices::flush_mouse(Dev &d) {
    while (d.dx || d.dy) {
        int mx = std::clamp(d.dx, -32767, 32767), my = std::clamp(d.dy, -32767, 32767);
        Zoom::move_pointer(mx, my);
        d.dx -= mx;
        d.dy -= my;
    }
    if (d.wheel) LiSendHighResScrollEvent(static_cast<short>(std::clamp(d.wheel, -32767, 32767)));
    if (d.hwheel) LiSendHighResHScrollEvent(static_cast<short>(std::clamp(d.hwheel, -32767, 32767)));
    d.wheel = d.hwheel = 0;
}

void Devices::send_pad(Dev &d) {
    if (d.pad_no < 0) return;
    const Pad &p = *d.pad;
    LiSendMultiControllerEvent(static_cast<uint8_t>(d.pad_no), pad_mask_, p.buttons(), p.lt(), p.rt(), p.lx(),
                               p.ly(), p.rx(), p.ry());
    bool quit = p.quit_combo();
    if (quit && !d.quit_down && hooks_.shortcut) hooks_.shortcut(Shortcut::Quit);
    d.quit_down = quit;
}

void Devices::rumble(uint16_t pad, uint16_t low, uint16_t high) {
    if (pad >= rumble_.size()) return;
    {
        std::lock_guard<std::mutex> lk(rumble_mu_);
        rumble_[pad] = {low, high, true};
    }
    if (wake_) wake_();
}

void Devices::apply_rumble() {
    std::array<Rumble, 16> todo;
    {
        std::lock_guard<std::mutex> lk(rumble_mu_);
        todo = rumble_;
        for (auto &r : rumble_) r.pending = false;
    }
    for (size_t n = 0; n < todo.size(); n++) {
        if (!todo[n].pending) continue;
        for (auto &dp : devs_) {
            Dev &d = *dp;
            if (d.pad_no != static_cast<int>(n) || d.fd < 0 || !d.info.rumble) continue;
            input_event play{};
            play.type = EV_FF;
            if (todo[n].low == 0 && todo[n].high == 0) {
                if (d.ff_id < 0) break;
                play.code = static_cast<uint16_t>(d.ff_id);
                play.value = 0;
            } else {
                ff_effect eff{};
                eff.type = FF_RUMBLE;
                eff.id = static_cast<int16_t>(d.ff_id);
                eff.u.rumble.strong_magnitude = todo[n].low;
                eff.u.rumble.weak_magnitude = todo[n].high;
                // As long as the PC doesn't say otherwise: it sends 0 to stop.
                eff.replay.length = USHRT_MAX;
                if (ioctl(d.fd, EVIOCSFF, &eff) < 0) {
                    if (d.ff_id < 0) break;
                    eff.id = -1; // the old effect went: upload anew
                    if (ioctl(d.fd, EVIOCSFF, &eff) < 0) break;
                }
                d.ff_id = eff.id;
                play.code = static_cast<uint16_t>(d.ff_id);
                play.value = 1;
            }
            ssize_t w = write(d.fd, &play, sizeof play);
            (void)w; // opened read-only: no rumble, nothing else lost
            break;
        }
    }
}

void Devices::release_all() {
    uint8_t mods = 0;
    for (const auto &h : held_) send_key(h.second.vk, false, mods);
    held_.clear();
    shortcut_keys_.clear();
    pan_keys_.clear();
    for (auto &d : devs_) {
        for (int b : d->buttons) LiSendMouseButtonEvent(BUTTON_ACTION_RELEASE, b);
        d->buttons.clear();
        if (d->fd >= 0 && d->ff_id >= 0) {
            input_event stop{};
            stop.type = EV_FF;
            stop.code = static_cast<uint16_t>(d->ff_id);
            ssize_t w = write(d->fd, &stop, sizeof stop);
            (void)w;
        }
        pad_gone(*d);
    }
}

int Devices::keyboards() const {
    return static_cast<int>(std::count_if(devs_.begin(), devs_.end(), [](const auto &d) { return d->info.keyboard(); }));
}

int Devices::mice() const {
    return static_cast<int>(std::count_if(devs_.begin(), devs_.end(), [](const auto &d) { return d->info.mouse(); }));
}

int Devices::pads() const {
    return static_cast<int>(std::count_if(devs_.begin(), devs_.end(), [](const auto &d) { return d->pad_no >= 0; }));
}

void Devices::report() {
    int c[3] = {keyboards(), mice(), pads()};
    if (std::equal(c, c + 3, last_counts_)) return;
    std::copy(c, c + 3, last_counts_);
    if (hooks_.changed) hooks_.changed(c[0], c[1], c[2]);
}

int Devices::add_fake(const DeviceInfo &info) {
    Dev d;
    d.path = "fake";
    d.info = info;
    int id = add(std::move(d)).id;
    report();
    return id;
}

void Devices::feed(int id, const input_event &e) {
    for (auto &d : devs_)
        if (d->id == id) return on_event(*d, e);
}

void Devices::remove_fake(int id) { remove(id); }

} // namespace mz
