// moonzero-gs: finds GameStream PCs on this device's networks.
//
// Copyright (C) 2026 Tri Nguyen
// SPDX-License-Identifier: GPL-3.0-or-later
#include "finder.hpp"
#include "util.hpp"

#include <arpa/inet.h>
#include <netdb.h>
#include <cerrno>
#include <ifaddrs.h>
#include <net/if.h>
#include <netinet/in.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>

#include <algorithm>

namespace mz {

namespace {

std::string ip_text(uint32_t host_order) {
    in_addr a{htonl(host_order)};
    char buf[INET_ADDRSTRLEN];
    inet_ntop(AF_INET, &a, buf, sizeof buf);
    return buf;
}

} // namespace

std::vector<std::string> sweep_hosts(uint32_t addr, uint32_t mask) {
    if (mask < 0xFFFFFF00u) mask = 0xFFFFFF00u; // a big network: its /24 only
    uint32_t net = addr & mask, bcast = net | ~mask;
    std::vector<std::string> out;
    if (bcast - net < 2) return out; // a /31 or /32: no one else
    for (uint32_t h = net + 1; h < bcast; h++)
        if (h != addr) out.push_back(ip_text(h));
    return out;
}

std::vector<std::string> local_sweep_hosts(size_t max) {
    std::vector<std::string> out;
    ifaddrs *ifs = nullptr;
    if (getifaddrs(&ifs) != 0) return out;
    for (ifaddrs *i = ifs; i; i = i->ifa_next) {
        if (!i->ifa_addr || !i->ifa_netmask || i->ifa_addr->sa_family != AF_INET) continue;
        if (!(i->ifa_flags & IFF_UP) || (i->ifa_flags & IFF_LOOPBACK)) continue;
        uint32_t a = ntohl(reinterpret_cast<sockaddr_in *>(i->ifa_addr)->sin_addr.s_addr);
        uint32_t m = ntohl(reinterpret_cast<sockaddr_in *>(i->ifa_netmask)->sin_addr.s_addr);
        if ((a >> 16) == 0xA9FE) continue; // 169.254: a link with no network
        for (std::string &h : sweep_hosts(a, m)) {
            if (out.size() >= max) break;
            if (std::find(out.begin(), out.end(), h) == out.end()) out.push_back(std::move(h));
        }
    }
    freeifaddrs(ifs);
    return out;
}

std::vector<std::string> sweep(const std::vector<std::string> &hosts, uint16_t port, int ms) {
    struct Try {
        std::string host;
        int fd;
    };
    std::vector<Try> tries;
    std::vector<std::string> open;
    for (const std::string &h : hosts) {
        sockaddr_in sa{};
        sa.sin_family = AF_INET;
        sa.sin_port = htons(port);
        if (inet_pton(AF_INET, h.c_str(), &sa.sin_addr) != 1) continue;
        int fd = socket(AF_INET, SOCK_STREAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
        if (fd < 0) break; // out of files: try what we have
        int r = connect(fd, reinterpret_cast<sockaddr *>(&sa), sizeof sa);
        if (r == 0) {
            open.push_back(h);
            close(fd);
        } else if (errno == EINPROGRESS) {
            tries.push_back({h, fd});
        } else {
            close(fd);
        }
    }
    int64_t end = now_ms() + ms;
    std::vector<pollfd> pf;
    while (!tries.empty()) {
        int64_t left = end - now_ms();
        if (left <= 0) break;
        pf.clear();
        for (const Try &t : tries) pf.push_back({t.fd, POLLOUT, 0});
        if (poll(pf.data(), pf.size(), static_cast<int>(left)) <= 0) continue;
        std::vector<Try> still;
        for (size_t i = 0; i < tries.size(); i++) {
            if (!pf[i].revents) {
                still.push_back(tries[i]);
                continue;
            }
            int so = 0;
            socklen_t sl = sizeof so;
            getsockopt(tries[i].fd, SOL_SOCKET, SO_ERROR, &so, &sl);
            if (so == 0) open.push_back(tries[i].host);
            close(tries[i].fd);
        }
        tries.swap(still);
    }
    for (const Try &t : tries) close(t.fd);
    return open;
}

int address_rank(const std::string &host) {
    in_addr v4;
    if (inet_pton(AF_INET, host.c_str(), &v4) == 1) {
        uint32_t a = ntohl(v4.s_addr);
        if ((a >> 22) == (0x64400000u >> 22)) return 2;
        bool near = (a >> 24) == 10 || (a >> 20) == 0xAC1 || (a >> 16) == 0xC0A8 || (a >> 16) == 0xA9FE ||
                    (a >> 24) == 127;
        return near ? 0 : 1;
    }
    in6_addr v6;
    std::string bare = host.substr(0, host.find('%'));
    if (inet_pton(AF_INET6, bare.c_str(), &v6) == 1) {
        static const uint8_t ts[6] = {0xfd, 0x7a, 0x11, 0x5c, 0xa1, 0xe0};
        if (std::equal(ts, ts + 6, v6.s6_addr)) return 2;
        bool near = (v6.s6_addr[0] & 0xfe) == 0xfc || (v6.s6_addr[0] == 0xfe && (v6.s6_addr[1] & 0xc0) == 0x80);
        return near ? 0 : 1;
    }
    return 3;
}

std::vector<size_t> reachable(const std::vector<std::pair<std::string, uint16_t>> &addresses, int ms) {
    constexpr int kGraceMs = 300;
    struct Try {
        size_t at;
        int rank, fd;
    };
    std::vector<Try> tries;
    std::vector<std::pair<int, size_t>> open;
    for (size_t i = 0; i < addresses.size(); i++) {
        int rank = address_rank(addresses[i].first);
        if (rank > 2) continue;
        addrinfo hints{}, *res = nullptr;
        hints.ai_socktype = SOCK_STREAM;
        hints.ai_flags = AI_NUMERICHOST | AI_NUMERICSERV;
        if (getaddrinfo(addresses[i].first.c_str(), std::to_string(addresses[i].second).c_str(), &hints, &res) != 0)
            continue;
        int fd = socket(res->ai_family, SOCK_STREAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
        int r = fd < 0 ? -1 : connect(fd, res->ai_addr, res->ai_addrlen);
        int e = errno;
        freeaddrinfo(res);
        if (fd < 0) continue;
        if (r == 0) open.emplace_back(rank, i);
        if (r != 0 && e == EINPROGRESS) tries.push_back({i, rank, fd});
        else close(fd);
    }
    int64_t end = now_ms() + ms;
    while (!tries.empty()) {
        if (!open.empty()) {
            // Only better ones are worth a wait.
            int best = std::min_element(open.begin(), open.end())->first;
            if (std::none_of(tries.begin(), tries.end(), [&](const Try &t) { return t.rank < best; })) break;
        }
        int64_t left = end - now_ms();
        if (left <= 0) break;
        std::vector<pollfd> pf;
        for (const Try &t : tries) pf.push_back({t.fd, POLLOUT, 0});
        if (poll(pf.data(), pf.size(), static_cast<int>(left)) <= 0) continue;
        std::vector<Try> still;
        for (size_t i = 0; i < tries.size(); i++) {
            if (!pf[i].revents) {
                still.push_back(tries[i]);
                continue;
            }
            int so = 0;
            socklen_t sl = sizeof so;
            getsockopt(tries[i].fd, SOL_SOCKET, SO_ERROR, &so, &sl);
            if (so == 0) {
                if (open.empty()) end = std::min(end, now_ms() + kGraceMs);
                open.emplace_back(tries[i].rank, tries[i].at);
            }
            close(tries[i].fd);
        }
        tries.swap(still);
    }
    for (const Try &t : tries) close(t.fd);
    std::sort(open.begin(), open.end());
    std::vector<size_t> out;
    for (const auto &o : open) out.push_back(o.second);
    return out;
}

} // namespace mz
