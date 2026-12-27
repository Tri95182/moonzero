// moonzero-gs: finds GameStream PCs on this device's networks.
//
// Copyright (C) 2026 Tri Nguyen
// SPDX-License-Identifier: GPL-3.0-or-later
#include "finder.hpp"
#include "util.hpp"

#include <arpa/inet.h>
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

} // namespace mz
