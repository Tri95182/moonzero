// moonzero-gs: the air mouse. Turning the CardputerZero moves the PC's
// pointer, read from its BMI270 gyro (the standard model has one; the Lite
// has none).
//
// Linux shows the sensor as IIO files under /sys/bus/iio/devices, which
// any user may read: in_anglvel_{x,y,z}_raw times in_anglvel_scale is the
// turn rate in rad/s, and in_accel_* the acceleration, which at rest
// points up. Reading a file asks the chip for a fresh sample.
//
// The pointer follows turns about the up that gravity shows, so left is
// left however the device is tilted, and tilts about its right edge for up
// and down.
//
// Copyright (C) 2026 Tri Nguyen
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <functional>
#include <mutex>
#include <string>
#include <thread>

namespace mz {

// The gyro and accelerometer, through IIO's files.
class Gyro {
public:
    Gyro() = default;
    Gyro(const Gyro &) = delete;
    Gyro &operator=(const Gyro &) = delete;
    ~Gyro() { close(); }

    // Finds a device with a gyro and an accelerometer under root, or under
    // $MOONZERO_IIO, else /sys/bus/iio/devices. A BMI270 comes first.
    bool open(const std::string &root = "");
    void close();
    bool is_open() const { return turn_[0] >= 0; }
    const std::string &name() const { return name_; }
    const std::string &dir() const { return dir_; }

    // The turn rate about the sensor's x, y and z, in rad/s.
    bool read_turn(double w[3]) const;
    // The acceleration along them; at rest it points up.
    bool read_accel(double a[3]) const;

private:
    bool read3(const int fd[3], const double scale[3], const double offset[3], double out[3]) const;

    int turn_[3] = {-1, -1, -1};
    int accel_[3] = {-1, -1, -1};
    double turn_scale_[3] = {1, 1, 1}, turn_offset_[3] = {0, 0, 0};
    double accel_scale_[3] = {1, 1, 1}, accel_offset_[3] = {0, 0, 0};
    std::string name_, dir_;
};

// Turns gyro samples into pointer moves. No threads or files: the tests
// feed it.
class AirMath {
public:
    // 1 slow, 2 normal, 3 fast.
    void set_speed(int speed);
    // A new start: lets the sensor settle and forgets the last motion. The
    // gyro's bias, once found, is kept.
    void restart();
    // An accelerometer sample, in any unit.
    void gravity(const double a[3]);
    // A gyro sample, dt seconds after the last one, in rad/s: adds the
    // pointer's move to dx and dy. Frozen: the pointer stays put.
    void step(const double w[3], double dt, bool frozen, int &dx, int &dy);

    // The turn left (+) and the tilt up (+), in rad/s, with the bias
    // taken off: what step() moves the pointer by.
    void rates(const double w[3], double &left, double &up) const;
    const double *up() const { return up_; }
    const double *bias() const { return bias_; }
    bool calibrated() const { return calibrated_; }

    // The sensor's axes on the CardputerZero: x points to the keyboard's
    // edge, y to the right edge, z out of the screen.
    static constexpr double kRight[3] = {0, 1, 0};

private:
    void learn_bias(const double w[3]);

    double gain_ = 1500; // pixels a radian, for slow turns
    double up_[3] = {0, 0, 1};
    bool have_up_ = false;
    double bias_[3] = {0, 0, 0};
    bool calibrated_ = false;
    // The bias is learned while the device is still: from windows of
    // samples that hardly vary.
    static constexpr int kWindow = 40;
    double win_[kWindow][3] = {};
    int win_n_ = 0;
    double settle_ = 0; // seconds of samples still to skip
    double vx_ = 0, vy_ = 0; // smoothed pointer speed, pixels a second
    double rem_x_ = 0, rem_y_ = 0; // pixel fractions not yet sent
};

// Reads the gyro on its own thread while the air mouse is on, and sends
// the pointer's moves to the PC (moonlight-common-c takes them from any
// thread).
class AirMouse {
public:
    using Send = std::function<void(int dx, int dy)>;

    AirMouse() = default;
    AirMouse(const AirMouse &) = delete;
    AirMouse &operator=(const AirMouse &) = delete;
    ~AirMouse();

    // Opens the gyro and starts the thread, resting. False when this
    // CardputerZero has no gyro.
    bool open(int speed, Send send);
    bool available() const { return thread_.joinable(); }
    // On: the pointer follows the device. Off: the gyro rests; returns
    // once the thread has sent its last move.
    void set_active(bool on);
    // Held still, while the device is moved back, as a mouse is lifted.
    void set_frozen(bool frozen) { frozen_ = frozen; }

private:
    void run();

    Gyro gyro_;
    AirMath math_;
    Send send_;
    std::thread thread_;
    std::mutex mu_;
    std::condition_variable cv_;
    bool active_ = false;
    bool busy_ = false; // the thread is reading and sending
    bool quit_ = false;
    std::atomic<bool> frozen_{false};
};

} // namespace mz
