// A test of finding PCs (src/gs/mdns.*, finder.*): multicast DNS packets
// made and read by hand, and which addresses a network sweep knocks on.
// tests/run-find-test.sh also finds a mock PC both ways, if it can.
//
// Copyright (C) 2026 Tri Nguyen
// SPDX-License-Identifier: GPL-3.0-or-later
#include "../src/gs/finder.hpp"
#include "../src/gs/mdns.hpp"

#include <arpa/inet.h>
#include <cstdio>
#include <sys/socket.h>
#include <unistd.h>
#include <string>
#include <vector>

namespace {

int failures = 0;

void check(const char *what, bool ok) {
    printf("%s %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok) failures++;
}

using namespace mz::mdns;

// A DNS response, written by hand.
struct Packet {
    std::vector<uint8_t> b;
    explicit Packet(uint16_t answers, uint16_t additional) {
        b = {0, 0, 0x84, 0, 0, 0, 0, 0, 0, 0, 0, 0};
        b[6] = static_cast<uint8_t>(answers >> 8);
        b[7] = static_cast<uint8_t>(answers);
        b[10] = static_cast<uint8_t>(additional >> 8);
        b[11] = static_cast<uint8_t>(additional);
    }
    size_t here() const { return b.size(); }
    void u16(uint16_t v) {
        b.push_back(static_cast<uint8_t>(v >> 8));
        b.push_back(static_cast<uint8_t>(v));
    }
    // A name, ending in a pointer to `tail` if it's not 0.
    void name(const std::vector<std::string> &labels, size_t tail = 0) {
        for (const auto &l : labels) {
            b.push_back(static_cast<uint8_t>(l.size()));
            b.insert(b.end(), l.begin(), l.end());
        }
        if (tail) {
            b.push_back(static_cast<uint8_t>(0xC0 | (tail >> 8)));
            b.push_back(static_cast<uint8_t>(tail));
        } else {
            b.push_back(0);
        }
    }
    void head(uint16_t type, uint16_t len) {
        u16(type);
        u16(0x8001);
        u16(0);
        u16(120);
        u16(len);
    }
};

void by_hand() {
    // A query, read back as the bytes a responder sees.
    auto q = query({{"_nvstream._tcp.local", kPtr}}, 7);
    const uint8_t want[] = {0, 7, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 9, '_', 'n', 'v', 's', 't', 'r', 'e', 'a', 'm', 4,
                            '_', 't', 'c', 'p', 5, 'l', 'o', 'c', 'a', 'l', 0, 0, 12, 0x80, 1};
    check("a PTR query, asking for a unicast answer", q == std::vector<uint8_t>(want, want + sizeof want));

    // Sunshine's answer through Avahi: PTR, then SRV and A as additional
    // records, with names compressed.
    Packet p(1, 2);
    size_t svc = p.here();
    p.name({"_nvstream", "_tcp", "local"});
    p.head(kPtr, 0);
    size_t len_at = p.here() - 2;
    size_t inst = p.here();
    p.name({"TRI-PC"}, svc);
    uint16_t len = static_cast<uint16_t>(p.here() - inst);
    p.b[len_at] = static_cast<uint8_t>(len >> 8);
    p.b[len_at + 1] = static_cast<uint8_t>(len);
    p.name({}, inst);
    size_t srv_len = p.here() + 8;
    p.head(kSrv, 0);
    size_t srv_data = p.here();
    p.u16(0);
    p.u16(0);
    p.u16(47989);
    size_t host = p.here();
    p.name({"tri-pc"}, svc + 1 + 9 + 1 + 4); // tri-pc.local, by pointing at "local"
    len = static_cast<uint16_t>(p.here() - srv_data);
    p.b[srv_len] = static_cast<uint8_t>(len >> 8);
    p.b[srv_len + 1] = static_cast<uint8_t>(len);
    p.name({}, host);
    p.head(kA, 4);
    for (uint8_t o : {192, 168, 1, 20}) p.b.push_back(o);

    std::vector<Record> recs;
    check("Sunshine's answer reads", parse(p.b.data(), p.b.size(), recs) && recs.size() == 3);
    if (recs.size() == 3) {
        check("its PTR names the instance",
              recs[0].type == kPtr && recs[0].name == "_nvstream._tcp.local" &&
                  recs[0].target == "TRI-PC._nvstream._tcp.local");
        check("its SRV the port and host",
              recs[1].type == kSrv && recs[1].port == 47989 && recs[1].target == "tri-pc.local");
        check("its A the address", recs[2].type == kA && recs[2].name == "tri-pc.local" && recs[2].ipv4 == "192.168.1.20");
    }
    auto s = services(recs, "_nvstream._tcp.local", "192.168.1.99");
    check("one PC, at its A record's address",
          s.size() == 1 && s[0].instance == "TRI-PC" && s[0].address == "192.168.1.20" && s[0].port == 47989);
    // With no A record, the sender's address.
    std::vector<Record> no_a(recs.begin(), recs.begin() + 2);
    s = services(no_a, "_NVSTREAM._tcp.local", "192.168.1.99");
    check("no A record: the sender, whatever the case", s.size() == 1 && s[0].address == "192.168.1.99");
    check("another service is no PC", services(recs, "_http._tcp.local", "192.168.1.99").empty());

    // Broken answers are refused, not read past their end.
    std::vector<Record> junk;
    for (size_t cut = 0; cut < p.b.size(); cut++) {
        junk.clear();
        if (parse(p.b.data(), cut, junk) && junk.size() == 3) {
            check("a cut answer is refused", false);
            break;
        }
    }
    std::vector<uint8_t> loop = p.b;
    loop[12] = 0xC0; // the first name points at itself
    loop[13] = 12;
    check("a name that loops is refused", !parse(loop.data(), loop.size(), junk));
    std::vector<uint8_t> asked = q;
    check("a query isn't an answer", !parse(asked.data(), asked.size(), junk));

    // The sweep's addresses.
    auto h = mz::sweep_hosts(0xC0A80114, 0xFFFFFF00); // 192.168.1.20/24
    check("a /24: 253 others", h.size() == 253 && h.front() == "192.168.1.1" && h.back() == "192.168.1.254");
    bool me = false;
    for (auto &x : h) me |= x == "192.168.1.20";
    check("never this device", !me);
    h = mz::sweep_hosts(0x0A000505, 0xFFFF0000); // 10.0.5.5/16
    check("a /16: only its /24", h.size() == 253 && h.front() == "10.0.5.1" && h.back() == "10.0.5.254");
    h = mz::sweep_hosts(0xC0A80111, 0xFFFFFFF0); // 192.168.1.17/28
    check("a /28: its 13 others", h.size() == 13 && h.front() == "192.168.1.18" && h.back() == "192.168.1.30");
    check("a /32: no one", mz::sweep_hosts(0x0A000001, 0xFFFFFFFF).empty());
}

// A listener on the loopback, whose port is returned.
int listener(const char *ip, uint16_t &port) {
    int fd = socket(AF_INET, SOCK_STREAM, 0);
    sockaddr_in a{};
    a.sin_family = AF_INET;
    inet_pton(AF_INET, ip, &a.sin_addr);
    a.sin_port = htons(port);
    socklen_t n = sizeof a;
    if (bind(fd, reinterpret_cast<sockaddr *>(&a), n) != 0 || listen(fd, 5) != 0) return -1;
    getsockname(fd, reinterpret_cast<sockaddr *>(&a), &n);
    port = ntohs(a.sin_port);
    return fd;
}

void which_address() {
    using mz::address_rank;
    check("home addresses first", address_rank("192.168.1.5") == 0 && address_rank("10.1.2.3") == 0 &&
                                      address_rank("172.31.0.1") == 0 && address_rank("fd00::5") == 0);
    check("then others", address_rank("8.8.8.8") == 1 && address_rank("172.32.0.1") == 1 &&
                             address_rank("100.63.0.1") == 1 && address_rank("100.128.0.1") == 1);
    check("then Tailscale's", address_rank("100.119.75.69") == 2 && address_rank("100.127.0.1") == 2 &&
                                  address_rank("fd7a:115c:a1e0::1") == 2);
    check("then names", address_rank("gamer.local") == 3);

    uint16_t port = 0;
    int fd = listener("127.0.0.1", port);
    auto r = mz::reachable({{"gamer.local", port}, {"127.0.0.9", port}, {"127.0.0.1", port}}, 1000);
    check("only the one that answers", r.size() == 1 && r[0] == 2);
    check("none", mz::reachable({{"127.0.0.9", port}}, 500).empty());
    close(fd);
}

} // namespace

int main() {
    by_hand();
    which_address();
    printf(failures ? "%d failed\n" : "all passed\n", failures);
    return failures ? 1 : 0;
}
