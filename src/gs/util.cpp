// Copyright (C) 2026 Tri Nguyen
// SPDX-License-Identifier: GPL-3.0-or-later
#include "util.hpp"

#include <openssl/rand.h>

#include <cerrno>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <fcntl.h>
#include <mutex>
#include <sys/stat.h>
#include <unistd.h>

namespace mz {

namespace {
std::mutex out_mu;
}

void say(std::string_view verb, std::string_view args) {
    std::lock_guard<std::mutex> l(out_mu);
    std::string line = "mz ";
    line.append(verb);
    if (!args.empty()) {
        line.push_back(' ');
        line.append(args);
    }
    line.push_back('\n');
    fwrite(line.data(), 1, line.size(), stdout);
    fflush(stdout);
}

void logf(const char *fmt, ...) {
    std::lock_guard<std::mutex> l(out_mu);
    fputs("moonzero-gs: ", stderr);
    va_list ap;
    va_start(ap, fmt);
    vfprintf(stderr, fmt, ap);
    va_end(ap);
    fputc('\n', stderr);
    fflush(stderr);
}

std::string hex(const uint8_t *p, size_t n) {
    static const char d[] = "0123456789abcdef";
    std::string s;
    s.reserve(n * 2);
    for (size_t i = 0; i < n; i++) {
        s.push_back(d[p[i] >> 4]);
        s.push_back(d[p[i] & 15]);
    }
    return s;
}

std::string random_hex(size_t bytes) {
    std::vector<uint8_t> b(bytes);
    if (RAND_bytes(b.data(), static_cast<int>(b.size())) != 1) abort();
    return hex(b.data(), b.size());
}

std::string random_uuid() {
    uint8_t b[16];
    if (RAND_bytes(b, sizeof b) != 1) abort();
    b[6] = (b[6] & 0x0f) | 0x40;
    b[8] = (b[8] & 0x3f) | 0x80;
    std::string h = hex(b, sizeof b);
    return h.substr(0, 8) + "-" + h.substr(8, 4) + "-" + h.substr(12, 4) + "-" + h.substr(16, 4) +
           "-" + h.substr(20);
}

std::optional<std::string> read_file(const std::string &path) {
    FILE *f = fopen(path.c_str(), "rb");
    if (!f) return std::nullopt;
    std::string s;
    char buf[4096];
    size_t n;
    while ((n = fread(buf, 1, sizeof buf, f)) > 0) {
        s.append(buf, n);
        if (s.size() > (1u << 20)) break; // nothing we keep is this big
    }
    fclose(f);
    return s;
}

bool write_private(const std::string &path, std::string_view data) {
    std::string tmp = path + ".tmp";
    int fd = open(tmp.c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600);
    if (fd < 0) return false;
    size_t off = 0;
    while (off < data.size()) {
        ssize_t w = write(fd, data.data() + off, data.size() - off);
        if (w < 0) {
            if (errno == EINTR) continue;
            close(fd);
            unlink(tmp.c_str());
            return false;
        }
        off += static_cast<size_t>(w);
    }
    if (fsync(fd) != 0 || close(fd) != 0) {
        unlink(tmp.c_str());
        return false;
    }
    if (rename(tmp.c_str(), path.c_str()) != 0) {
        unlink(tmp.c_str());
        return false;
    }
    return true;
}

bool make_dirs(const std::string &path, int mode) {
    std::string cur;
    for (size_t i = 0; i <= path.size(); i++) {
        if (i == path.size() || path[i] == '/') {
            if (!cur.empty() && mkdir(cur.c_str(), static_cast<mode_t>(mode)) != 0 && errno != EEXIST)
                return false;
        }
        if (i < path.size()) cur.push_back(path[i]);
    }
    return true;
}

std::string config_dir() {
    const char *x = getenv("XDG_CONFIG_HOME");
    if (x && x[0] == '/') return std::string(x) + "/moonzero";
    const char *h = getenv("HOME");
    return std::string(h && h[0] ? h : "/tmp") + "/.config/moonzero";
}

std::string host_key(std::string_view address) {
    std::string k;
    for (char c : address) {
        bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
                  c == '.' || c == '-' || c == '_' || c == ':';
        k.push_back(ok ? c : '_');
    }
    if (k.empty() || k[0] == '.') k.insert(k.begin(), '_');
    return k;
}

std::string one_line(std::string_view s, size_t max) {
    std::string o;
    for (char c : s) {
        if (o.size() >= max) break;
        unsigned char u = static_cast<unsigned char>(c);
        o.push_back(u < 0x20 || u == 0x7f ? ' ' : c);
    }
    return o;
}

std::optional<Address> parse_address(std::string_view s) {
    Address a;
    while (!s.empty() && s.front() == ' ') s.remove_prefix(1);
    while (!s.empty() && s.back() == ' ') s.remove_suffix(1);
    if (s.empty() || s.size() > 253) return std::nullopt;
    std::string_view port;
    if (s.front() == '[') {
        size_t e = s.find(']');
        if (e == std::string_view::npos) return std::nullopt;
        a.host = std::string(s.substr(1, e - 1));
        if (e + 1 < s.size()) {
            if (s[e + 1] != ':') return std::nullopt;
            port = s.substr(e + 2);
        }
    } else {
        size_t c = s.find(':');
        if (c != std::string_view::npos && s.find(':', c + 1) == std::string_view::npos) {
            a.host = std::string(s.substr(0, c));
            port = s.substr(c + 1);
        } else {
            a.host = std::string(s); // a name, an IPv4 address or a bare IPv6 one
        }
    }
    if (a.host.empty()) return std::nullopt;
    for (char c : a.host) {
        bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
                  c == '.' || c == '-' || c == ':' || c == '%' || c == '_';
        if (!ok) return std::nullopt;
    }
    if (!port.empty()) {
        unsigned v = 0;
        for (char c : port) {
            if (c < '0' || c > '9') return std::nullopt;
            v = v * 10 + static_cast<unsigned>(c - '0');
            if (v > 65535) return std::nullopt;
        }
        if (v == 0) return std::nullopt;
        a.port = static_cast<uint16_t>(v);
    }
    return a;
}

void moonlight_log(const char *fmt, ...) {
    char buf[512];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof buf, fmt, ap);
    va_end(ap);
    size_t n = strlen(buf);
    while (n && (buf[n - 1] == '\n' || buf[n - 1] == '\r')) buf[--n] = 0;
    logf("moonlight: %s", buf);
}

int64_t now_ms() {
    timespec t{};
    clock_gettime(CLOCK_MONOTONIC, &t);
    return static_cast<int64_t>(t.tv_sec) * 1000 + t.tv_nsec / 1000000;
}

int64_t now_us() {
    timespec t{};
    clock_gettime(CLOCK_MONOTONIC, &t);
    return static_cast<int64_t>(t.tv_sec) * 1000000 + t.tv_nsec / 1000;
}

} // namespace mz
