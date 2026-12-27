// moonzero-gs: multicast DNS, to find GameStream PCs and their names.
//
// Copyright (C) 2026 Tri Nguyen
// SPDX-License-Identifier: GPL-3.0-or-later
#include "mdns.hpp"
#include "util.hpp"

#include <arpa/inet.h>
#include <ifaddrs.h>
#include <net/if.h>
#include <netinet/in.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>

#include <algorithm>
#include <cctype>
#include <map>

namespace mz::mdns {

namespace {

std::string lower(std::string s) {
    for (char &c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

void put16(std::vector<uint8_t> &b, uint16_t v) {
    b.push_back(static_cast<uint8_t>(v >> 8));
    b.push_back(static_cast<uint8_t>(v));
}

uint16_t get16(const uint8_t *p) { return static_cast<uint16_t>(p[0] << 8 | p[1]); }

// A name at `at`, following compression pointers; `next` is where the
// record goes on after it. False if it runs off the end or loops.
bool read_name(const uint8_t *p, size_t n, size_t at, std::string &name, size_t &next) {
    name.clear();
    bool jumped = false;
    for (int hops = 0; hops < 64; hops++) {
        if (at >= n) return false;
        uint8_t len = p[at];
        if (len == 0) {
            if (!jumped) next = at + 1;
            return true;
        }
        if ((len & 0xC0) == 0xC0) {
            if (at + 1 >= n) return false;
            if (!jumped) next = at + 2;
            jumped = true;
            at = static_cast<size_t>((len & 0x3F) << 8 | p[at + 1]);
            continue;
        }
        if ((len & 0xC0) != 0 || at + 1 + len > n) return false;
        if (!name.empty()) name += '.';
        name.append(reinterpret_cast<const char *>(p + at + 1), len);
        if (name.size() > 255) return false;
        at += 1 + len;
    }
    return false;
}

} // namespace

std::vector<uint8_t> query(const std::vector<std::pair<std::string, uint16_t>> &questions, uint16_t id) {
    std::vector<uint8_t> b;
    put16(b, id);
    put16(b, 0); // a standard query
    put16(b, static_cast<uint16_t>(questions.size()));
    put16(b, 0);
    put16(b, 0);
    put16(b, 0);
    for (const auto &[name, type] : questions) {
        size_t start = 0;
        while (start <= name.size()) {
            size_t dot = name.find('.', start);
            if (dot == std::string::npos) dot = name.size();
            size_t len = std::min<size_t>(dot - start, 63);
            if (len > 0) {
                b.push_back(static_cast<uint8_t>(len));
                b.insert(b.end(), name.begin() + static_cast<long>(start),
                         name.begin() + static_cast<long>(start + len));
            }
            start = dot + 1;
        }
        b.push_back(0);
        put16(b, type);
        put16(b, 0x8001); // IN, and the unicast-response bit
    }
    return b;
}

bool parse(const uint8_t *p, size_t n, std::vector<Record> &out) {
    if (n < 12 || !(p[2] & 0x80)) return false; // not a response
    size_t qd = get16(p + 4), records = size_t(get16(p + 6)) + get16(p + 8) + get16(p + 10);
    size_t at = 12;
    std::string name;
    for (size_t i = 0; i < qd; i++) {
        if (!read_name(p, n, at, name, at) || at + 4 > n) return false;
        at += 4;
    }
    for (size_t i = 0; i < records; i++) {
        Record r;
        if (!read_name(p, n, at, r.name, at) || at + 10 > n) return false;
        r.type = get16(p + at);
        size_t len = get16(p + at + 8);
        size_t data = at + 10;
        if (data + len > n) return false;
        size_t ignored = 0;
        if (r.type == kA && len == 4) {
            char buf[INET_ADDRSTRLEN];
            inet_ntop(AF_INET, p + data, buf, sizeof buf);
            r.ipv4 = buf;
        } else if (r.type == kPtr) {
            if (!read_name(p, n, data, r.target, ignored)) return false;
        } else if (r.type == kSrv && len >= 7) {
            r.port = get16(p + data + 4);
            if (!read_name(p, n, data + 6, r.target, ignored)) return false;
        }
        at = data + len;
        if (r.type == kA || r.type == kPtr || r.type == kSrv) out.push_back(std::move(r));
    }
    return true;
}

std::vector<Service> services(const std::vector<Record> &records, const std::string &service,
                              const std::string &sender) {
    std::string svc = lower(service);
    std::map<std::string, const Record *> srv;
    std::map<std::string, std::string> a;
    for (const Record &r : records) {
        if (r.type == kSrv) srv[lower(r.name)] = &r;
        if (r.type == kA && !r.ipv4.empty()) a[lower(r.name)] = r.ipv4;
    }
    std::vector<Service> out;
    for (const Record &r : records) {
        if (r.type != kPtr || lower(r.name) != svc) continue;
        std::string inst = lower(r.target);
        Service s;
        s.instance = r.target.size() > service.size() + 1 && inst.compare(inst.size() - svc.size(), svc.size(), svc) == 0
                         ? r.target.substr(0, r.target.size() - service.size() - 1)
                         : r.target;
        s.address = sender;
        s.port = 47989;
        if (auto it = srv.find(inst); it != srv.end()) {
            s.port = it->second->port;
            if (auto ip = a.find(lower(it->second->target)); ip != a.end()) s.address = ip->second;
        }
        if (s.address.empty()) continue;
        bool dup = std::any_of(out.begin(), out.end(),
                               [&](const Service &o) { return o.address == s.address && o.port == s.port; });
        if (!dup) out.push_back(s);
    }
    return out;
}

namespace {

// Sends `q` out of every IPv4 network that takes multicast, then gathers
// answers until `ms` is up, sending again now and then; `on` gets each
// answer's records and sender.
template <typename F> void ask(const std::vector<uint8_t> &q, int ms, F on) {
    int fd = socket(AF_INET, SOCK_DGRAM | SOCK_CLOEXEC, 0);
    if (fd < 0) return;
    sockaddr_in me{};
    me.sin_family = AF_INET;
    bind(fd, reinterpret_cast<sockaddr *>(&me), sizeof me);
    int ttl = 255;
    setsockopt(fd, IPPROTO_IP, IP_MULTICAST_TTL, &ttl, sizeof ttl);
    std::vector<in_addr> nets;
    ifaddrs *ifs = nullptr;
    if (getifaddrs(&ifs) == 0) {
        for (ifaddrs *i = ifs; i; i = i->ifa_next)
            if (i->ifa_addr && i->ifa_addr->sa_family == AF_INET && (i->ifa_flags & IFF_UP) &&
                !(i->ifa_flags & IFF_LOOPBACK) && (i->ifa_flags & IFF_MULTICAST))
                nets.push_back(reinterpret_cast<sockaddr_in *>(i->ifa_addr)->sin_addr);
        freeifaddrs(ifs);
    }
    sockaddr_in group{};
    group.sin_family = AF_INET;
    group.sin_port = htons(5353);
    inet_pton(AF_INET, "224.0.0.251", &group.sin_addr);
    auto send_all = [&] {
        if (nets.empty()) {
            sendto(fd, q.data(), q.size(), 0, reinterpret_cast<sockaddr *>(&group), sizeof group);
            return;
        }
        for (const in_addr &a : nets) {
            setsockopt(fd, IPPROTO_IP, IP_MULTICAST_IF, &a, sizeof a);
            sendto(fd, q.data(), q.size(), 0, reinterpret_cast<sockaddr *>(&group), sizeof group);
        }
    };
    int64_t start = now_ms(), end = start + ms;
    // Again at 0.3 s and 1 s: a lost packet is likely on Wi-Fi.
    int64_t resend[] = {start + 300, start + 1000};
    size_t next = 0;
    send_all();
    uint8_t buf[9000];
    for (;;) {
        int64_t now = now_ms();
        if (now >= end) break;
        if (next < 2 && now >= resend[next]) {
            send_all();
            next++;
        }
        int64_t until = std::min(end, next < 2 ? resend[next] : end);
        pollfd p{fd, POLLIN, 0};
        if (poll(&p, 1, static_cast<int>(std::max<int64_t>(1, until - now))) <= 0) continue;
        sockaddr_in from{};
        socklen_t fl = sizeof from;
        ssize_t n = recvfrom(fd, buf, sizeof buf, 0, reinterpret_cast<sockaddr *>(&from), &fl);
        if (n <= 0) continue;
        std::vector<Record> recs;
        if (!parse(buf, static_cast<size_t>(n), recs)) continue;
        char ip[INET_ADDRSTRLEN];
        inet_ntop(AF_INET, &from.sin_addr, ip, sizeof ip);
        if (on(recs, std::string(ip))) break;
    }
    close(fd);
}

} // namespace

std::vector<Service> browse(const std::string &service, int ms) {
    std::vector<Service> out;
    ask(query({{service, kPtr}}, static_cast<uint16_t>(now_ms())), ms,
        [&](const std::vector<Record> &recs, const std::string &from) {
            for (Service &s : services(recs, service, from)) {
                bool dup = std::any_of(out.begin(), out.end(),
                                       [&](const Service &o) { return o.address == s.address && o.port == s.port; });
                if (!dup) out.push_back(std::move(s));
            }
            return false;
        });
    return out;
}

bool resolve(const std::string &name, std::string &ipv4, int ms) {
    std::string want = lower(name);
    ipv4.clear();
    ask(query({{name, kA}}, static_cast<uint16_t>(now_ms())), ms,
        [&](const std::vector<Record> &recs, const std::string &) {
            for (const Record &r : recs)
                if (r.type == kA && lower(r.name) == want && !r.ipv4.empty()) {
                    ipv4 = r.ipv4;
                    return true;
                }
            return false;
        });
    return !ipv4.empty();
}

} // namespace mz::mdns
