#!/usr/bin/env python3
"""A multicast DNS responder for tests: answers as Sunshine (through Avahi)
does, for one PC at 127.0.0.1 (tests/mock_host.py on --port).

    python3 tests/fake_mdns.py --port 47989

Answers one-shot queries straight back to the asker, for
`_nvstream._tcp.local` (PTR, with SRV and A) and `mockpc.local` (A).
Prints "listening" once it is, and "asked NAME" for each question.

Copyright (C) 2026 Tri Nguyen
SPDX-License-Identifier: GPL-3.0-or-later
"""
import argparse
import socket
import struct
import sys

SERVICE = "_nvstream._tcp.local"
INSTANCE = "MOCKPC." + SERVICE
HOST = "mockpc.local"


def name(n):
    out = b""
    for label in n.split("."):
        out += bytes([len(label)]) + label.encode()
    return out + b"\0"


def read_name(p, at):
    labels = []
    while True:
        ln = p[at]
        if ln == 0:
            return ".".join(labels), at + 1
        if ln & 0xC0 == 0xC0:
            rest, _ = read_name(p, ((ln & 0x3F) << 8) | p[at + 1])
            labels.append(rest)
            return ".".join(labels), at + 2
        labels.append(p[at + 1:at + 1 + ln].decode(errors="replace"))
        at += 1 + ln


def record(n, rtype, data):
    return name(n) + struct.pack(">HHIH", rtype, 1, 120, len(data)) + data


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--port", type=int, default=47989)
    args = ap.parse_args()
    s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    s.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
    if hasattr(socket, "SO_REUSEPORT"):
        s.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEPORT, 1)
    try:
        s.bind(("", 5353))
        mreq = socket.inet_aton("224.0.0.251") + socket.inet_aton("0.0.0.0")
        s.setsockopt(socket.IPPROTO_IP, socket.IP_ADD_MEMBERSHIP, mreq)
    except OSError as e:
        print("can't listen on 5353:", e, flush=True)
        return 1
    print("listening", flush=True)
    a = socket.inet_aton("127.0.0.1")
    while True:
        p, sender = s.recvfrom(9000)
        if len(p) < 12 or p[2] & 0x80:
            continue
        qid, _, qd = struct.unpack(">HHH", p[:6])
        at = 12
        answers, extra = [], []
        for _ in range(qd):
            q, at = read_name(p, at)
            qtype = struct.unpack(">H", p[at:at + 2])[0]
            at += 4
            print("asked", q, qtype, flush=True)
            if q.lower() == SERVICE.lower() and qtype == 12:
                answers.append(record(SERVICE, 12, name(INSTANCE)))
                extra.append(record(INSTANCE, 33, struct.pack(">HHH", 0, 0, args.port) + name(HOST)))
                extra.append(record(HOST, 1, a))
            elif q.lower() == HOST and qtype == 1:
                answers.append(record(HOST, 1, a))
        if not answers:
            continue
        head = struct.pack(">HHHHHH", qid, 0x8400, 0, len(answers), 0, len(extra))
        s.sendto(head + b"".join(answers + extra), sender)


if __name__ == "__main__":
    sys.exit(main())
