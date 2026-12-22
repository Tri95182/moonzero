// moonzero-gs: H.264 decoding on the VideoCore's own decoder (v4l2dec.hpp).
//
// Copyright (C) 2026 Tri Nguyen
// SPDX-License-Identifier: GPL-3.0-or-later
#include "v4l2dec.hpp"

#include "util.hpp"

#include <linux/videodev2.h>

#include <algorithm>
#include <cerrno>
#include <cstring>
#include <fcntl.h>
#include <poll.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <unistd.h>

namespace mz {

namespace {

constexpr uint32_t kOut = V4L2_BUF_TYPE_VIDEO_OUTPUT_MPLANE, kCap = V4L2_BUF_TYPE_VIDEO_CAPTURE_MPLANE;
constexpr unsigned kOutBufs = 4;
// Pictures: the decoder's, the display's three (ready, on its way, on
// screen), and one to spare. At 1080p each is 3 MB of the video memory
// that the panel and HDMI share.
constexpr unsigned kCapBufs = 6;
constexpr size_t kSeqWindow = 64;

int xioctl(int fd, unsigned long req, void *arg) {
    int r;
    do r = ioctl(fd, req, arg);
    while (r < 0 && errno == EINTR);
    return r;
}

bool decodes_h264(int fd) {
    v4l2_fmtdesc d{};
    d.type = kOut;
    for (d.index = 0; xioctl(fd, VIDIOC_ENUM_FMT, &d) == 0; d.index++)
        if (d.pixelformat == V4L2_PIX_FMT_H264) return true;
    return false;
}

} // namespace

HwDecoder::~HwDecoder() {
    if (fd_ < 0) return;
    uint32_t t = kOut;
    xioctl(fd_, VIDIOC_STREAMOFF, &t);
    free_capture();
    for (auto &b : outq_)
        if (b.map) munmap(b.map, b.length);
    v4l2_requestbuffers rb{};
    rb.type = kOut;
    rb.memory = V4L2_MEMORY_MMAP;
    xioctl(fd_, VIDIOC_REQBUFS, &rb);
    ::close(fd_);
}

bool HwDecoder::open(int w, int h, std::string &err) {
    // The decoder is the memory-to-memory device that takes H.264: by its
    // abilities, as the node's number can change.
    for (int i = 0; i < 64 && fd_ < 0; i++) {
        std::string path = "/dev/video" + std::to_string(i);
        int fd = ::open(path.c_str(), O_RDWR | O_NONBLOCK | O_CLOEXEC);
        if (fd < 0) continue;
        v4l2_capability cap{};
        bool ok = xioctl(fd, VIDIOC_QUERYCAP, &cap) == 0;
        uint32_t caps = (cap.capabilities & V4L2_CAP_DEVICE_CAPS) ? cap.device_caps : cap.capabilities;
        if (ok && (caps & V4L2_CAP_VIDEO_M2M_MPLANE) && (caps & V4L2_CAP_STREAMING) && decodes_h264(fd)) {
            fd_ = fd;
            device_ = std::string(reinterpret_cast<const char *>(cap.driver)) + " " + path;
        } else {
            ::close(fd);
        }
    }
    if (fd_ < 0) {
        err = "no hardware H.264 decoder";
        return false;
    }
    v4l2_format f{};
    f.type = kOut;
    f.fmt.pix_mp.pixelformat = V4L2_PIX_FMT_H264;
    f.fmt.pix_mp.width = static_cast<uint32_t>(w);
    f.fmt.pix_mp.height = static_cast<uint32_t>(h);
    f.fmt.pix_mp.num_planes = 1;
    // Room for a key frame at a high bitrate: 1 MB, 2 MB at 1080p.
    f.fmt.pix_mp.plane_fmt[0].sizeimage = static_cast<uint32_t>(std::max(1 << 20, w * h));
    if (xioctl(fd_, VIDIOC_S_FMT, &f) < 0) {
        err = std::string("the decoder refused H.264 at this size: ") + strerror(errno);
        return false;
    }
    v4l2_event_subscription sub{};
    sub.type = V4L2_EVENT_SOURCE_CHANGE;
    if (xioctl(fd_, VIDIOC_SUBSCRIBE_EVENT, &sub) < 0) {
        err = std::string("the decoder won't say its picture size: ") + strerror(errno);
        return false;
    }
    v4l2_requestbuffers rb{};
    rb.count = kOutBufs;
    rb.type = kOut;
    rb.memory = V4L2_MEMORY_MMAP;
    if (xioctl(fd_, VIDIOC_REQBUFS, &rb) < 0 || rb.count == 0) {
        err = std::string("no input buffers: ") + strerror(errno);
        return false;
    }
    outq_.assign(rb.count, Buf{});
    for (unsigned i = 0; i < rb.count; i++) {
        v4l2_plane pl[1]{};
        v4l2_buffer b{};
        b.type = kOut;
        b.memory = V4L2_MEMORY_MMAP;
        b.index = i;
        b.m.planes = pl;
        b.length = 1;
        if (xioctl(fd_, VIDIOC_QUERYBUF, &b) < 0) {
            err = std::string("input buffer: ") + strerror(errno);
            return false;
        }
        void *m = mmap(nullptr, pl[0].length, PROT_READ | PROT_WRITE, MAP_SHARED, fd_, pl[0].m.mem_offset);
        if (m == MAP_FAILED) {
            err = std::string("input buffer map: ") + strerror(errno);
            return false;
        }
        outq_[i].map = static_cast<uint8_t *>(m);
        outq_[i].length = pl[0].length;
    }
    uint32_t t = kOut;
    if (xioctl(fd_, VIDIOC_STREAMON, &t) < 0) {
        err = std::string("the decoder won't start: ") + strerror(errno);
        return false;
    }
    sent_us_.assign(kSeqWindow, 0);
    width_ = w;
    height_ = h;
    logf("hw decoder: %s, %d input buffers of %zu bytes", device_.c_str(), static_cast<int>(outq_.size()),
         outq_.empty() ? size_t(0) : outq_[0].length);
    // Pictures now, at the size given above, which bcm2835-codec copies to
    // CAPTURE. It sends SOURCE_CHANGE only when the stream's size differs
    // from that, so waiting for the event when it matches waits forever:
    // the decoder keeps every input buffer and has nowhere to put a
    // picture (0.4.0 on a CardputerZero). A size that differs still sends
    // the event, and setup_capture runs again.
    if (!setup_capture(err)) return false;
    return true;
}

void HwDecoder::free_capture() {
    if (fd_ < 0 || capq_.empty()) return;
    uint32_t t = kCap;
    xioctl(fd_, VIDIOC_STREAMOFF, &t);
    for (auto &b : capq_) {
        if (b.map) munmap(b.map, b.length);
        if (b.dmabuf >= 0) ::close(b.dmabuf); // the display keeps its own reference
    }
    capq_.clear();
    // Buffers the display still shows stay alive until it lets go.
    v4l2_requestbuffers rb{};
    rb.type = kCap;
    rb.memory = V4L2_MEMORY_MMAP;
    xioctl(fd_, VIDIOC_REQBUFS, &rb);
    cap_on_ = false;
    std::lock_guard<std::mutex> lk(released_mu_);
    released_.clear();
}

bool HwDecoder::setup_capture(std::string &err) {
    free_capture();
    v4l2_format f{};
    f.type = kCap;
    if (xioctl(fd_, VIDIOC_G_FMT, &f) < 0) {
        err = std::string("picture format: ") + strerror(errno);
        return false;
    }
    if (f.fmt.pix_mp.pixelformat != V4L2_PIX_FMT_YUV420) {
        // Ask for the visible height, not the 16s-aligned one: before the
        // first SOURCE_CHANGE, bcm2835-codec takes the height asked for as
        // what shows, and aligns the buffer's rows itself.
        v4l2_selection shown{};
        shown.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
        shown.target = V4L2_SEL_TGT_COMPOSE;
        if (xioctl(fd_, VIDIOC_G_SELECTION, &shown) == 0 && shown.r.height > 0)
            f.fmt.pix_mp.height = shown.r.height;
        f.fmt.pix_mp.pixelformat = V4L2_PIX_FMT_YUV420;
        f.fmt.pix_mp.num_planes = 1;
        if (xioctl(fd_, VIDIOC_S_FMT, &f) < 0 || f.fmt.pix_mp.pixelformat != V4L2_PIX_FMT_YUV420) {
            err = "the decoder won't give I420 pictures";
            return false;
        }
    }
    pitch_ = static_cast<int>(f.fmt.pix_mp.plane_fmt[0].bytesperline);
    rows_ = static_cast<int>(f.fmt.pix_mp.height);
    width_ = static_cast<int>(f.fmt.pix_mp.width);
    height_ = rows_;
    // What shows: rows past it are the 16s' padding.
    v4l2_selection sel{};
    sel.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
    sel.target = V4L2_SEL_TGT_COMPOSE;
    if (xioctl(fd_, VIDIOC_G_SELECTION, &sel) == 0 && sel.r.width > 0 && sel.r.height > 0) {
        width_ = static_cast<int>(sel.r.width);
        height_ = static_cast<int>(sel.r.height);
    }
    width_ &= ~1;
    height_ &= ~1;
    size_t need = static_cast<size_t>(pitch_) * static_cast<size_t>(rows_) * 3 / 2;
    if (pitch_ < width_ || rows_ < height_ || (pitch_ & 1) || (rows_ & 1) || f.fmt.pix_mp.plane_fmt[0].sizeimage < need) {
        err = "an unexpected picture layout (" + std::to_string(width_) + "x" + std::to_string(height_) + ", pitch " +
              std::to_string(pitch_) + ", " + std::to_string(rows_) + " rows)";
        return false;
    }
    v4l2_requestbuffers rb{};
    rb.count = kCapBufs;
    rb.type = kCap;
    rb.memory = V4L2_MEMORY_MMAP;
    if (xioctl(fd_, VIDIOC_REQBUFS, &rb) < 0 || rb.count == 0) {
        err = std::string("no picture buffers: ") + strerror(errno);
        return false;
    }
    capq_.assign(rb.count, Buf{});
    generation_++;
    int shared = 0;
    for (unsigned i = 0; i < rb.count; i++) {
        v4l2_plane pl[1]{};
        v4l2_buffer b{};
        b.type = kCap;
        b.memory = V4L2_MEMORY_MMAP;
        b.index = i;
        b.m.planes = pl;
        b.length = 1;
        if (xioctl(fd_, VIDIOC_QUERYBUF, &b) < 0) {
            err = std::string("picture buffer: ") + strerror(errno);
            return false;
        }
        void *m = mmap(nullptr, pl[0].length, PROT_READ, MAP_SHARED, fd_, pl[0].m.mem_offset);
        if (m == MAP_FAILED) {
            err = std::string("picture buffer map: ") + strerror(errno);
            return false;
        }
        capq_[i].map = static_cast<uint8_t *>(m);
        capq_[i].length = pl[0].length;
        v4l2_exportbuffer eb{};
        eb.type = kCap;
        eb.index = i;
        eb.plane = 0;
        eb.flags = O_RDONLY | O_CLOEXEC;
        if (xioctl(fd_, VIDIOC_EXPBUF, &eb) == 0) {
            capq_[i].dmabuf = eb.fd;
            shared++;
        }
    }
    for (unsigned i = 0; i < rb.count; i++)
        if (!queue_capture(static_cast<int>(i))) {
            err = std::string("picture buffer queue: ") + strerror(errno);
            return false;
        }
    uint32_t t = kCap;
    if (xioctl(fd_, VIDIOC_STREAMON, &t) < 0) {
        err = std::string("pictures won't start: ") + strerror(errno);
        return false;
    }
    cap_on_ = true;
    logf("hw decoder: %dx%d pictures (pitch %d, %d rows), %u buffers, %d shareable", width_, height_, pitch_, rows_,
         rb.count, shared);
    return true;
}

bool HwDecoder::queue_capture(int i) {
    v4l2_plane pl[1]{};
    v4l2_buffer b{};
    b.type = kCap;
    b.memory = V4L2_MEMORY_MMAP;
    b.index = static_cast<uint32_t>(i);
    b.m.planes = pl;
    b.length = 1;
    if (xioctl(fd_, VIDIOC_QBUF, &b) < 0) return false;
    capq_[static_cast<size_t>(i)].queued = true;
    return true;
}

void HwDecoder::release(uint64_t key) {
    std::lock_guard<std::mutex> lk(released_mu_);
    released_.push_back(key);
}

void HwDecoder::requeue_released() {
    std::vector<uint64_t> keys;
    {
        std::lock_guard<std::mutex> lk(released_mu_);
        keys.swap(released_);
    }
    for (uint64_t k : keys) {
        // A buffer of an earlier set went with that set.
        if ((k >> 16) != generation_ || !cap_on_) continue;
        size_t i = static_cast<size_t>(k & 0xffff);
        if (i < capq_.size() && !capq_[i].queued) queue_capture(static_cast<int>(i));
    }
}

bool HwDecoder::take_pictures(const Got &got, uint32_t want, bool &got_want) {
    for (;;) {
        v4l2_plane pl[1]{};
        v4l2_buffer b{};
        b.type = kCap;
        b.memory = V4L2_MEMORY_MMAP;
        b.m.planes = pl;
        b.length = 1;
        if (xioctl(fd_, VIDIOC_DQBUF, &b) < 0) {
            // EPIPE: the last picture before a size change; the event
            // follows.
            return errno == EAGAIN || errno == EPIPE;
        }
        if (b.index >= capq_.size()) continue;
        capq_[b.index].queued = false;
        if ((b.flags & V4L2_BUF_FLAG_ERROR) || pl[0].bytesused == 0) {
            queue_capture(static_cast<int>(b.index));
            continue;
        }
        uint32_t seq = static_cast<uint32_t>(b.timestamp.tv_sec);
        HwFrame fr;
        fr.index = static_cast<int>(b.index);
        const Buf &buf = capq_[b.index];
        size_t p = static_cast<size_t>(pitch_), r = static_cast<size_t>(rows_);
        fr.data[0] = buf.map;
        fr.data[1] = buf.map + p * r;
        fr.data[2] = fr.data[1] + (p / 2) * (r / 2);
        fr.linesize[0] = pitch_;
        fr.linesize[1] = fr.linesize[2] = pitch_ / 2;
        fr.width = width_;
        fr.height = height_;
        fr.pitch = pitch_;
        fr.rows = rows_;
        fr.dmabuf = buf.dmabuf;
        fr.key = (generation_ << 16) | b.index;
        int64_t sent = sent_us_[seq % kSeqWindow];
        fr.latency_ms = sent > 0 ? static_cast<double>(now_us() - sent) / 1000 : 0;
        out_++;
        if (seq == want) got_want = true;
        if (got(fr)) queue_capture(static_cast<int>(b.index));
    }
}

bool HwDecoder::decode(const uint8_t *data, size_t len, int wait_ms, const Got &got) {
    if (fd_ < 0 || len == 0) return false;
    requeue_released();
    // An input buffer the decoder is done with.
    int idx = -1;
    for (int tries = 0; idx < 0 && tries < 2; tries++) {
        for (;;) {
            v4l2_plane pl[1]{};
            v4l2_buffer b{};
            b.type = kOut;
            b.memory = V4L2_MEMORY_MMAP;
            b.m.planes = pl;
            b.length = 1;
            if (xioctl(fd_, VIDIOC_DQBUF, &b) < 0) break;
            if (b.index < outq_.size()) outq_[b.index].queued = false;
        }
        for (size_t i = 0; i < outq_.size(); i++)
            if (!outq_[i].queued) {
                idx = static_cast<int>(i);
                break;
            }
        if (idx < 0 && tries == 0) {
            pollfd p{fd_, POLLOUT, 0};
            poll(&p, 1, 100);
        }
    }
    if (idx < 0) {
        if (!stalled_) logf("hw decoder: no input buffer came free: the decoder is taking no input");
        stalled_ = true;
        return false;
    }
    stalled_ = false;
    Buf &in = outq_[static_cast<size_t>(idx)];
    if (len > in.length) {
        logf("hw decoder: a frame of %zu bytes is over the input buffers' %zu", len, in.length);
        return false;
    }
    memcpy(in.map, data, len);
    v4l2_plane pl[1]{};
    v4l2_buffer b{};
    b.type = kOut;
    b.memory = V4L2_MEMORY_MMAP;
    b.index = static_cast<uint32_t>(idx);
    b.m.planes = pl;
    b.length = 1;
    pl[0].bytesused = static_cast<uint32_t>(len);
    pl[0].length = static_cast<uint32_t>(in.length);
    // The access unit's number, which the picture carries out.
    uint32_t want = ++seq_;
    b.timestamp.tv_sec = static_cast<decltype(b.timestamp.tv_sec)>(want);
    sent_us_[want % kSeqWindow] = now_us();
    if (xioctl(fd_, VIDIOC_QBUF, &b) < 0) {
        logf("hw decoder: input refused: %s", strerror(errno));
        return false;
    }
    in.queued = true;
    in_++;

    // Wait for its picture: a hardware decoder answers in a few ms.
    int64_t deadline = now_us() + static_cast<int64_t>(wait_ms) * 1000;
    bool got_want = false;
    while (!got_want) {
        int64_t left = (deadline - now_us()) / 1000;
        if (left <= 0) break;
        pollfd p{fd_, POLLIN | POLLPRI, 0};
        int r = poll(&p, 1, static_cast<int>(left));
        if (r < 0 && errno != EINTR) return false;
        if (p.revents & POLLPRI) {
            v4l2_event ev{};
            while (xioctl(fd_, VIDIOC_DQEVENT, &ev) == 0) {
                if (ev.type != V4L2_EVENT_SOURCE_CHANGE) continue;
                std::string err;
                if (!setup_capture(err)) {
                    logf("hw decoder: %s", err.c_str());
                    return false;
                }
            }
        }
        if (cap_on_ && (p.revents & POLLIN) && !take_pictures(got, want, got_want)) {
            logf("hw decoder: pictures: %s", strerror(errno));
            return false;
        }
        // Nothing to wait on (before the size event, or with every
        // picture held by the TV): poll says so at once. Don't spin.
        if (p.revents & POLLERR) poll(nullptr, 0, 2);
        requeue_released();
    }
    return true;
}

} // namespace mz
