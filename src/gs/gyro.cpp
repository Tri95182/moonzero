// moonzero-gs: the air mouse (gyro.hpp).
//
// Copyright (C) 2026 Tri Nguyen
// SPDX-License-Identifier: GPL-3.0-or-later
#include "gyro.hpp"

#include "util.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <dirent.h>
#include <fcntl.h>
#include <unistd.h>
#include <vector>

namespace mz {

namespace {

const char *const kAxes = "xyz";

bool read_number(int fd, double &out) {
    char buf[40];
    ssize_t n = pread(fd, buf, sizeof buf - 1, 0); // at 0: a fresh sample
    if (n <= 0) return false;
    buf[n] = 0;
    char *end = nullptr;
    out = strtod(buf, &end);
    return end != buf;
}

bool read_number(const std::string &path, double &out) {
    int fd = ::open(path.c_str(), O_RDONLY | O_CLOEXEC);
    if (fd < 0) return false;
    bool ok = read_number(fd, out);
    ::close(fd);
    return ok;
}

// in_<kind>_<axis>_<what>, else in_<kind>_<what> for all three.
double axis_value(const std::string &dir, const char *kind, char axis, const char *what, double dflt) {
    double v;
    std::string base = dir + "/in_" + kind + "_";
    if (read_number(base + axis + "_" + what, v)) return v;
    if (read_number(base + what, v)) return v;
    return dflt;
}

bool has_raw(const std::string &dir, const char *kind) {
    for (int i = 0; i < 3; i++) {
        std::string p = dir + "/in_" + kind + "_" + kAxes[i] + "_raw";
        if (access(p.c_str(), R_OK) != 0) return false;
    }
    return true;
}

double dot(const double a[3], const double b[3]) { return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]; }

double soft_deadzone(double v, double dz) {
    double m = std::fabs(v) - dz;
    return m <= 0 ? 0 : std::copysign(m, v);
}

} // namespace

// ---- Gyro

bool Gyro::open(const std::string &root_in) {
    close();
    std::string root = root_in;
    if (root.empty()) {
        const char *env = getenv("MOONZERO_IIO");
        root = env && *env ? env : "/sys/bus/iio/devices";
    }
    std::vector<std::string> found;
    if (DIR *d = opendir(root.c_str())) {
        while (dirent *e = readdir(d)) {
            if (e->d_name[0] == '.') continue;
            std::string dir = root + "/" + e->d_name;
            if (has_raw(dir, "anglvel") && has_raw(dir, "accel")) found.push_back(dir);
        }
        closedir(d);
    }
    // A BMI270 first; then in name order, as the numbers can change.
    auto name_of = [](const std::string &dir) {
        auto n = read_file(dir + "/name");
        std::string s = n ? one_line(*n, 40) : std::string();
        while (!s.empty() && s.back() == ' ') s.pop_back();
        return s;
    };
    std::sort(found.begin(), found.end(), [&](const std::string &a, const std::string &b) {
        bool ab = name_of(a).rfind("bmi", 0) == 0, bb = name_of(b).rfind("bmi", 0) == 0;
        return ab != bb ? ab : a < b;
    });
    for (const auto &dir : found) {
        for (int i = 0; i < 3; i++) {
            std::string t = dir + "/in_anglvel_" + kAxes[i] + "_raw";
            std::string a = dir + "/in_accel_" + kAxes[i] + "_raw";
            turn_[i] = ::open(t.c_str(), O_RDONLY | O_CLOEXEC);
            accel_[i] = ::open(a.c_str(), O_RDONLY | O_CLOEXEC);
            turn_scale_[i] = axis_value(dir, "anglvel", kAxes[i], "scale", 1);
            turn_offset_[i] = axis_value(dir, "anglvel", kAxes[i], "offset", 0);
            accel_scale_[i] = axis_value(dir, "accel", kAxes[i], "scale", 1);
            accel_offset_[i] = axis_value(dir, "accel", kAxes[i], "offset", 0);
        }
        double w[3], a[3];
        bool fds_ok = std::all_of(turn_, turn_ + 3, [](int fd) { return fd >= 0; }) &&
                      std::all_of(accel_, accel_ + 3, [](int fd) { return fd >= 0; });
        if (fds_ok && read_turn(w) && read_accel(a)) {
            name_ = name_of(dir);
            dir_ = dir;
            return true;
        }
        close();
    }
    return false;
}

void Gyro::close() {
    for (int i = 0; i < 3; i++) {
        if (turn_[i] >= 0) ::close(turn_[i]);
        if (accel_[i] >= 0) ::close(accel_[i]);
        turn_[i] = accel_[i] = -1;
    }
    name_.clear();
    dir_.clear();
}

bool Gyro::read3(const int fd[3], const double scale[3], const double offset[3], double out[3]) const {
    for (int i = 0; i < 3; i++) {
        double raw;
        if (fd[i] < 0 || !read_number(fd[i], raw)) return false;
        out[i] = (raw + offset[i]) * scale[i];
    }
    return true;
}

bool Gyro::read_turn(double w[3]) const { return read3(turn_, turn_scale_, turn_offset_, w); }

bool Gyro::read_accel(double a[3]) const { return read3(accel_, accel_scale_, accel_offset_, a); }

// ---- AirMath

void AirMath::set_speed(int speed) {
    // Pixels a radian: at normal speed a slow quarter turn crosses about
    // 2400 pixels; quick swings go further (step()).
    gain_ = speed <= 1 ? 900 : speed >= 3 ? 2500 : 1500;
}

void AirMath::restart() {
    have_up_ = false;
    win_n_ = 0;
    settle_ = 0.1; // the chip may wake from sleep with a sample or two of 0
    vx_ = vy_ = rem_x_ = rem_y_ = 0;
}

void AirMath::gravity(const double a[3]) {
    double n = std::sqrt(dot(a, a));
    if (n < 1e-6) return; // waking up
    double u[3] = {a[0] / n, a[1] / n, a[2] / n};
    if (!have_up_) {
        std::copy(u, u + 3, up_);
        have_up_ = true;
        return;
    }
    // Slowly: a swing shakes the accelerometer, and gravity doesn't change.
    for (int i = 0; i < 3; i++) up_[i] += 0.3 * (u[i] - up_[i]);
    double m = std::sqrt(dot(up_, up_));
    if (m > 1e-6)
        for (double &v : up_) v /= m;
}

void AirMath::learn_bias(const double w[3]) {
    std::copy(w, w + 3, win_[win_n_]);
    if (++win_n_ < kWindow) return;
    win_n_ = 0;
    double mean[3] = {0, 0, 0};
    for (auto &s : win_)
        for (int i = 0; i < 3; i++) mean[i] += s[i] / kWindow;
    double spread = 0;
    for (auto &s : win_)
        for (int i = 0; i < 3; i++) spread = std::max(spread, std::fabs(s[i] - mean[i]));
    // Still: half a second of samples within 1 degree a second of their
    // mean. That mean is the bias, if it's near the one we know.
    if (spread > 0.018) return;
    // A gyro's bias is well under 6 degrees a second: more is a turn.
    for (double m : mean)
        if (std::fabs(m) > 0.1) return;
    if (!calibrated_) {
        std::copy(mean, mean + 3, bias_);
        calibrated_ = true;
        return;
    }
    double drift = 0;
    for (int i = 0; i < 3; i++) drift = std::max(drift, std::fabs(mean[i] - bias_[i]));
    // A slow, steady turn, not a bias. Within this, a wrong guess stays
    // inside the dead zone below.
    if (drift > 0.03) return;
    for (int i = 0; i < 3; i++) bias_[i] += 0.5 * (mean[i] - bias_[i]);
}

void AirMath::rates(const double w_in[3], double &left, double &up) const {
    double w[3] = {w_in[0] - bias_[0], w_in[1] - bias_[1], w_in[2] - bias_[2]};
    // Left: a turn about up, counter-clockwise seen from above.
    left = dot(w, up_);
    // Up: a turn about the right edge, made level. Held on its side, the
    // edge points up; then take it as it is.
    double k = dot(kRight, up_);
    double r[3] = {kRight[0] - k * up_[0], kRight[1] - k * up_[1], kRight[2] - k * up_[2]};
    double n = std::sqrt(dot(r, r));
    if (n < 0.35) {
        std::copy(kRight, kRight + 3, r);
        n = 1;
    }
    up = dot(w, r) / n;
}

void AirMath::step(const double w[3], double dt, bool frozen, int &dx, int &dy) {
    dt = std::clamp(dt, 0.001, 0.05);
    if (settle_ > 0) {
        settle_ -= dt;
        return;
    }
    learn_bias(w);
    if (frozen) {
        vx_ = vy_ = rem_x_ = rem_y_ = 0;
        return;
    }
    double left, up;
    rates(w, left, up);
    // A hand never holds quite still: under about 1.7 degrees a second the
    // pointer stays.
    left = soft_deadzone(left, 0.03);
    up = soft_deadzone(up, 0.03);
    // Quick swings go further, for big moves; slow turns stay precise.
    double mag = std::sqrt(left * left + up * up);
    double gain = gain_ * (1 + 0.5 * std::min(mag, 2.0));
    double tx = -left * gain, ty = -up * gain;
    // A little smoothing against the sensor's noise.
    vx_ += 0.5 * (tx - vx_);
    vy_ += 0.5 * (ty - vy_);
    if (tx == 0 && std::fabs(vx_) < 1) vx_ = 0; // the glide is over
    if (ty == 0 && std::fabs(vy_) < 1) vy_ = 0;
    rem_x_ += vx_ * dt;
    rem_y_ += vy_ * dt;
    int mx = static_cast<int>(std::clamp(std::trunc(rem_x_), -2000.0, 2000.0));
    int my = static_cast<int>(std::clamp(std::trunc(rem_y_), -2000.0, 2000.0));
    rem_x_ -= mx;
    rem_y_ -= my;
    dx += mx;
    dy += my;
}

// ---- AirMouse

AirMouse::~AirMouse() {
    {
        std::lock_guard<std::mutex> lk(mu_);
        quit_ = true;
    }
    cv_.notify_all();
    if (thread_.joinable()) thread_.join();
}

bool AirMouse::open(int speed, Send send) {
    if (thread_.joinable() || !gyro_.open()) return false;
    math_.set_speed(speed);
    send_ = std::move(send);
    logf("air mouse: %s (%s)", gyro_.name().c_str(), gyro_.dir().c_str());
    thread_ = std::thread([this] { run(); });
    return true;
}

void AirMouse::set_active(bool on) {
    if (!available()) return;
    std::unique_lock<std::mutex> lk(mu_);
    if (active_ == on) return;
    active_ = on;
    cv_.notify_all();
    // Off: nothing more goes to the PC after this, as the stream may end.
    if (!on) cv_.wait(lk, [&] { return !busy_; });
}

void AirMouse::run() {
    using clock = std::chrono::steady_clock;
    // About 83 samples a second: smooth, and a light load on the I2C bus
    // that the keyboard shares.
    constexpr auto kPeriod = std::chrono::milliseconds(12);
    std::unique_lock<std::mutex> lk(mu_);
    while (!quit_) {
        cv_.wait(lk, [&] { return active_ || quit_; });
        if (quit_) break;
        busy_ = true;
        lk.unlock();
        math_.restart();
        auto last = clock::now(), next = last;
        int ticks = 0, failures = 0;
        lk.lock();
        while (active_ && !quit_) {
            lk.unlock();
            double w[3], a[3];
            if (ticks++ % 8 == 0 && gyro_.read_accel(a)) math_.gravity(a);
            auto now = clock::now();
            if (gyro_.read_turn(w)) {
                failures = 0;
                double dt = std::chrono::duration<double>(now - last).count();
                int dx = 0, dy = 0;
                math_.step(w, dt, frozen_, dx, dy);
                if ((dx || dy) && send_) send_(dx, dy);
            } else if (++failures == 50) {
                logf("air mouse: the gyro stopped answering");
            }
            last = now;
            next += kPeriod;
            if (next < now) next = now + kPeriod; // fell behind: don't catch up
            lk.lock();
            cv_.wait_until(lk, next, [&] { return !active_ || quit_; });
        }
        busy_ = false;
        cv_.notify_all();
    }
}

} // namespace mz
