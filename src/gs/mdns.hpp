// moonzero-gs: multicast DNS, to find GameStream PCs and their names.
//
// Sunshine and Apollo announce themselves as `_nvstream._tcp.local`, and
// Windows, macOS and Linux with Avahi answer for `NAME.local`. These are
// one-shot queries (RFC 6762 5.1): sent to 224.0.0.251:5353 from a port of
// our own, which responders answer straight back to, so nothing binds
// 5353 and an Avahi on the device is left alone.
//
// Copyright (C) 2026 Tri Nguyen
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

namespace mz::mdns {

constexpr uint16_t kA = 1, kPtr = 12, kSrv = 33;

// One record from an answer: names without the final dot.
struct Record {
    std::string name;
    uint16_t type = 0;
    std::string target; // PTR: the instance; SRV: the host
    uint16_t port = 0;  // SRV
    std::string ipv4;   // A
};

// A query for each (name, type), asking for a unicast answer.
std::vector<uint8_t> query(const std::vector<std::pair<std::string, uint16_t>> &questions, uint16_t id);

// The records of an answer (answers, authority and additional), or false
// if it isn't a well-formed response.
bool parse(const uint8_t *p, size_t n, std::vector<Record> &out);

struct Service {
    std::string instance; // "TRI-PC" of "TRI-PC._nvstream._tcp.local"
    std::string address;  // IPv4
    uint16_t port = 0;
};

// The instances of `service` in `records`, each with the IPv4 of its SRV
// target, else `sender`: the address the answer came from.
std::vector<Service> services(const std::vector<Record> &records, const std::string &service,
                              const std::string &sender);

// Asks every network for `service` ("_nvstream._tcp.local") for `ms`.
std::vector<Service> browse(const std::string &service, int ms);

// NAME.local's IPv4 address, within `ms`.
bool resolve(const std::string &name, std::string &ipv4, int ms);

} // namespace mz::mdns
