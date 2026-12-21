// A test of moonzero-gs's air mouse, on a PC: finds a pretend BMI270 in a
// folder laid out as Linux's IIO files are, and checks which way the
// pointer goes as the device turns, held flat, upright and tilted.
//
//   tests/run-gyro-test.sh
//
// Copyright (C) 2026 Tri Nguyen
// SPDX-License-Identifier: GPL-3.0-or-later
#include "../src/gs/gyro.hpp"

#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <mutex>
#include <string>
#include <sys/stat.h>
#include <thread>

static int failures = 0;
static void check(const char *what, bool ok, const std::string &got = "") {
    if (ok) {
        printf("ok   %s\n", what);
    } else {
        failures++;
        printf("FAIL %s %s\n", what, got.c_str());
    }
}

static void put(const std::string &path, const std::string &text) {
    std::ofstream(path, std::ios::trunc) << text << "\n";
}

// A device folder with these files.
static void device(const std::string &dir, const std::string &name, bool gyro, bool accel) {
    mkdir(dir.c_str(), 0755);
    put(dir + "/name", name);
    for (const char *a : {"x", "y", "z"}) {
        if (gyro) put(dir + "/in_anglvel_" + a + "_raw", "0");
        if (accel) put(dir + "/in_accel_" + a + "_raw", "0");
    }
    if (gyro) put(dir + "/in_anglvel_scale", "0.001065");
    if (accel) put(dir + "/in_accel_scale", "0.002394");
}

// Raw values for a turn rate in rad/s and an acceleration in m/s^2.
static void set_turn(const std::string &dir, double x, double y, double z) {
    const double s = 0.001065;
    put(dir + "/in_anglvel_x_raw", std::to_string(std::lround(x / s)));
    put(dir + "/in_anglvel_y_raw", std::to_string(std::lround(y / s)));
    put(dir + "/in_anglvel_z_raw", std::to_string(std::lround(z / s)));
}
static void set_accel(const std::string &dir, double x, double y, double z) {
    const double s = 0.002394;
    put(dir + "/in_accel_x_raw", std::to_string(std::lround(x / s)));
    put(dir + "/in_accel_y_raw", std::to_string(std::lround(y / s)));
    put(dir + "/in_accel_z_raw", std::to_string(std::lround(z / s)));
}

// Feeds `seconds` of one turn rate at 83 samples a second.
struct Moved {
    int dx = 0, dy = 0;
};
static Moved feed(mz::AirMath &m, const double w[3], double seconds, bool frozen = false) {
    Moved mv;
    for (double t = 0; t < seconds; t += 0.012) m.step(w, 0.012, frozen, mv.dx, mv.dy);
    return mv;
}

static std::string str(const Moved &m) {
    return "(" + std::to_string(m.dx) + ", " + std::to_string(m.dy) + ")";
}

// Starts AirMath held with `up` as the up direction (in the sensor's axes),
// still for a second so it learns the bias.
static mz::AirMath held(const double up[3], const double bias[3], int speed = 2) {
    mz::AirMath m;
    m.set_speed(speed);
    m.restart();
    double g[3] = {up[0] * 9.81, up[1] * 9.81, up[2] * 9.81};
    for (int i = 0; i < 10; i++) m.gravity(g);
    feed(m, bias, 1.2);
    return m;
}

// A turn: `rate` rad/s about `axis` (sensor axes), on top of the bias,
// after a moment still (the last turn's glide, which smoothing leaves, is
// not this one's).
static Moved turn(mz::AirMath &m, const double bias[3], const double axis[3], double rate, double seconds) {
    feed(m, bias, 0.2);
    double w[3] = {bias[0] + axis[0] * rate, bias[1] + axis[1] * rate, bias[2] + axis[2] * rate};
    return feed(m, w, seconds);
}

int main() {
    const std::string root = std::string(getenv("TMPDIR") ? getenv("TMPDIR") : "/tmp") + "/moonzero-gyro-test";
    std::string rm = "rm -rf '" + root + "'";
    if (system(rm.c_str()) != 0) return 1;
    mkdir(root.c_str(), 0755);

    // ---- Finding the sensor
    {
        mz::Gyro g;
        check("no devices: no gyro", !g.open(root));
    }
    device(root + "/iio:device0", "m5ioe1", false, false);
    device(root + "/iio:device1", "accelonly", false, true);
    device(root + "/iio:device2", "zz6axis", true, true);
    device(root + "/iio:device3", "bmi270", true, true);
    {
        mz::Gyro g;
        bool ok = g.open(root);
        check("finds the BMI270 before another 6-axis sensor", ok && g.name() == "bmi270", g.name());
        set_turn(root + "/iio:device3", 0.5, -0.25, 1.0);
        set_accel(root + "/iio:device3", 0, 0, 9.81);
        double w[3] = {}, a[3] = {};
        g.read_turn(w);
        g.read_accel(a);
        check("reads the turn rate in rad/s",
              std::fabs(w[0] - 0.5) < 0.002 && std::fabs(w[1] + 0.25) < 0.002 && std::fabs(w[2] - 1.0) < 0.002,
              std::to_string(w[0]) + " " + std::to_string(w[1]) + " " + std::to_string(w[2]));
        check("reads the acceleration", std::fabs(a[2] - 9.81) < 0.01, std::to_string(a[2]));
        set_turn(root + "/iio:device3", -0.1, 0, 0);
        g.read_turn(w);
        check("each read is a fresh sample", std::fabs(w[0] + 0.1) < 0.002, std::to_string(w[0]));
    }

    const double bias[3] = {0.012, -0.007, 0.009}; // a real gyro's zero is a little off
    const double Y[3] = {0, 1, 0}, Z[3] = {0, 0, 1};

    // ---- Flat on the hand, screen up: up is the sensor's z.
    {
        auto m = held(Z, bias);
        check("learns the gyro's bias while still", m.calibrated() && std::fabs(m.bias()[0] - bias[0]) < 0.002);
        Moved still = feed(m, bias, 2);
        check("still: the pointer stays", still.dx == 0 && still.dy == 0, str(still));
        Moved left = turn(m, bias, Z, 0.6, 0.4);
        check("flat, turned left: left", left.dx < -100 && std::abs(left.dy) < 5, str(left));
        Moved right = turn(m, bias, Z, -0.6, 0.4);
        check("flat, turned right: right", right.dx > 100 && std::abs(right.dy) < 5, str(right));
        // Tipping the far (top) edge up turns it about the right edge, +y.
        Moved up = turn(m, bias, Y, 0.6, 0.4);
        check("flat, top edge raised: up", up.dy < -100 && std::abs(up.dx) < 5, str(up));
        Moved down = turn(m, bias, Y, -0.6, 0.4);
        check("flat, top edge lowered: down", down.dy > 100 && std::abs(down.dx) < 5, str(down));
        Moved tremor = turn(m, bias, Z, 0.02, 1);
        // Within a pixel: a fraction left from the last move may still show.
        check("a hand's tremor: the pointer stays", std::abs(tremor.dx) <= 1 && std::abs(tremor.dy) <= 1,
              str(tremor));
        double w[3] = {bias[0], bias[1], bias[2] + 0.6};
        Moved frozen = feed(m, w, 0.4, true);
        check("held with D: the pointer stays", frozen.dx == 0 && frozen.dy == 0, str(frozen));
        // Quick swings go further than twice a slow turn's distance.
        Moved slow = turn(m, bias, Z, 0.3, 0.8);
        Moved quick = turn(m, bias, Z, 1.2, 0.2);
        check("a quick swing goes further", quick.dx < slow.dx, str(slow) + " " + str(quick));
    }

    // ---- Upright, screen facing you: the keyboard edge (+x) points down.
    {
        const double up_axis[3] = {-1, 0, 0};
        auto m = held(up_axis, bias);
        Moved left = turn(m, bias, up_axis, 0.6, 0.4);
        check("upright, turned left: left", left.dx < -100 && std::abs(left.dy) < 5, str(left));
        Moved up = turn(m, bias, Y, 0.6, 0.4);
        check("upright, back tipped to point higher: up", up.dy < -100 && std::abs(up.dx) < 5, str(up));
        // Turning about the screen's normal (z) is a roll here, not a turn.
        Moved roll = turn(m, bias, Z, 0.6, 0.4);
        check("upright, rolled: no sideways move", std::abs(roll.dx) < 5, str(roll));
    }

    // ---- Tilted halfway, as it's held to type: a turn about the true
    // up still moves the pointer fully sideways.
    {
        const double r = std::sqrt(0.5);
        const double up_axis[3] = {-r, 0, r};
        auto flat = held(Z, bias);
        auto tilted = held(up_axis, bias);
        Moved a = turn(flat, bias, Z, 0.6, 0.4);
        Moved b = turn(tilted, bias, up_axis, 0.6, 0.4);
        check("tilted, turned left: as far as flat", std::abs(a.dx - b.dx) <= 2 && std::abs(b.dy) < 5,
              str(a) + " " + str(b));
    }

    // ---- Speeds
    {
        auto slow = held(Z, bias, 1), fast = held(Z, bias, 3);
        Moved s = turn(slow, bias, Z, 0.6, 0.4), f = turn(fast, bias, Z, 0.6, 0.4);
        check("fast goes further than slow", f.dx < s.dx * 2, str(s) + " " + str(f));
    }

    // ---- The thread: moves while on, rests while off.
    {
        std::mutex mu;
        int sum_x = 0, calls = 0;
        std::string dev = root + "/iio:device3";
        set_accel(dev, 0, 0, 9.81);
        set_turn(dev, 0, 0, 0);
        setenv("MOONZERO_IIO", root.c_str(), 1);
        {
            mz::AirMouse air;
            bool ok = air.open(2, [&](int dx, int) {
                std::lock_guard<std::mutex> lk(mu);
                sum_x += dx;
                calls++;
            });
            check("the air mouse opens the gyro", ok && air.available());
            set_turn(dev, 0, 0, 0.8);
            std::this_thread::sleep_for(std::chrono::milliseconds(200));
            {
                std::lock_guard<std::mutex> lk(mu);
                check("off: nothing moves", calls == 0, std::to_string(calls));
            }
            air.set_active(true);
            std::this_thread::sleep_for(std::chrono::milliseconds(500));
            air.set_active(false);
            int moved;
            {
                std::lock_guard<std::mutex> lk(mu);
                moved = sum_x;
                check("on, turning left: moves left", sum_x < -100, std::to_string(sum_x));
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(200));
            {
                std::lock_guard<std::mutex> lk(mu);
                check("off again: stops", sum_x == moved, std::to_string(sum_x - moved));
            }
            auto t0 = std::chrono::steady_clock::now();
            air.set_active(true); // and closing it while on
            std::this_thread::sleep_for(std::chrono::milliseconds(30));
            (void)t0;
        }
        check("closes while on", true);
        unsetenv("MOONZERO_IIO");
    }

    if (system(rm.c_str()) != 0) return 1;
    if (failures) {
        printf("%d failed\n", failures);
        return 1;
    }
    printf("all passed\n");
    return 0;
}
