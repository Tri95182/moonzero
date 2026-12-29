// moonzero-gs: finds GameStream PCs on this device's networks.
//
// First multicast DNS (mdns.hpp), which Sunshine and Apollo answer. Then,
// for PCs whose announcements don't get through (a firewall, a router
// that drops multicast), a knock on GameStream's port, 47989, at every
// address of each network this device is on: at most the 254 of the /24
// around its own address. Every PC either way is asked for /serverinfo
// before it's reported, so only GameStream PCs come back.
//
// Copyright (C) 2026 Tri Nguyen
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <cstdint>
#include <string>
#include <utility>
#include <vector>

namespace mz {

// The addresses to knock on for a network: every host of the one this
// device's `addr` and `mask` (host order) are in, or of the /24 around it
// if that's bigger; never `addr` itself, the network or its broadcast.
std::vector<std::string> sweep_hosts(uint32_t addr, uint32_t mask);

// sweep_hosts() for every IPv4 network this device is on, up to `max`.
std::vector<std::string> local_sweep_hosts(size_t max = 1024);

// Those of `hosts` that accept a connection on `port` within `ms`, all
// tried at once.
std::vector<std::string> sweep(const std::vector<std::string> &hosts, uint16_t port, int ms);

// Which of a PC's addresses to try first: 0 this network's kind (private,
// link-local), 1 any other, 2 a VPN's like Tailscale's (100.64.0.0/10 and
// its IPv6 range), 3 a name, which takes looking up.
int address_rank(const std::string &host);

// The addresses, as numbers, that take a connection, best rank first. Waits
// `ms` at most, and only a moment for better ones once one has answered.
std::vector<size_t> reachable(const std::vector<std::pair<std::string, uint16_t>> &addresses, int ms);

} // namespace mz
