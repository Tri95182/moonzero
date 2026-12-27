// Copyright (C) 2026 Tri Nguyen
// SPDX-License-Identifier: GPL-3.0-or-later
#include "http.hpp"

#include "util.hpp"

#include <algorithm>
#include <openssl/err.h>
#include <openssl/pem.h>
#include <openssl/ssl.h>
#include <openssl/x509.h>

#include <arpa/inet.h>
#include <cerrno>
#include <cstring>
#include <fcntl.h>
#include <mutex>
#include <netdb.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <set>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>

namespace mz {

namespace {

constexpr size_t kMaxResponse = 4u << 20;

std::mutex live_mu;
std::set<int> live_fds;
bool cancelled = false;

struct LiveFd {
    int fd;
    explicit LiveFd(int f) : fd(f) {
        std::lock_guard<std::mutex> l(live_mu);
        live_fds.insert(fd);
    }
    ~LiveFd() {
        std::lock_guard<std::mutex> l(live_mu);
        live_fds.erase(fd);
    }
};

int pin_index() {
    static int idx = SSL_get_ex_new_index(0, nullptr, nullptr, nullptr, nullptr);
    return idx;
}

// Accepts the server's certificate only if it is the pinned one.
int verify_pinned(int preverify, X509_STORE_CTX *store) {
    (void)preverify;
    SSL *ssl = static_cast<SSL *>(
        X509_STORE_CTX_get_ex_data(store, SSL_get_ex_data_X509_STORE_CTX_idx()));
    X509 *pin = ssl ? static_cast<X509 *>(SSL_get_ex_data(ssl, pin_index())) : nullptr;
    if (!pin) return 0;
    if (X509_STORE_CTX_get_error_depth(store) > 0) {
        // Certificates above the leaf don't matter: only the leaf is pinned,
        // and it is checked below and again after the handshake.
        X509_STORE_CTX_set_error(store, X509_V_OK);
        return 1;
    }
    X509 *cur = X509_STORE_CTX_get_current_cert(store);
    if (cur && X509_cmp(cur, pin) == 0) {
        X509_STORE_CTX_set_error(store, X509_V_OK);
        return 1;
    }
    return 0;
}

X509 *cert_from_pem(const char *pem) {
    BIO *b = BIO_new_mem_buf(pem, -1);
    if (!b) return nullptr;
    X509 *x = PEM_read_bio_X509(b, nullptr, nullptr, nullptr);
    BIO_free(b);
    return x;
}

EVP_PKEY *key_from_pem(const char *pem) {
    BIO *b = BIO_new_mem_buf(pem, -1);
    if (!b) return nullptr;
    EVP_PKEY *k = PEM_read_bio_PrivateKey(b, nullptr, nullptr, nullptr);
    BIO_free(b);
    return k;
}

bool is_ip_literal(const std::string &h) {
    in6_addr a6;
    in_addr a4;
    return inet_pton(AF_INET, h.c_str(), &a4) == 1 || inet_pton(AF_INET6, h.c_str(), &a6) == 1;
}

void set_timeouts(int fd, uint32_t ms) {
    timeval tv{};
    tv.tv_sec = ms / 1000;
    tv.tv_usec = (ms % 1000) * 1000;
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv);
    setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof tv);
}

// Connects with a deadline; returns the socket, or -1 with `err` set.
int dial(const std::string &host, uint16_t port, uint32_t connect_ms, std::string &err) {
    addrinfo hints{};
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;
    addrinfo *res = nullptr;
    std::string ps = std::to_string(port);
    int gai = getaddrinfo(host.c_str(), ps.c_str(), &hints, &res);
    if (gai != 0) {
        err = "Can't find " + host + " on the network";
        return -1;
    }
    int fd = -1;
    err = "Can't reach " + host;
    for (addrinfo *ai = res; ai; ai = ai->ai_next) {
        fd = socket(ai->ai_family, ai->ai_socktype | SOCK_CLOEXEC | SOCK_NONBLOCK, ai->ai_protocol);
        if (fd < 0) continue;
        int r = connect(fd, ai->ai_addr, ai->ai_addrlen);
        if (r != 0 && errno == EINPROGRESS) {
            pollfd p{fd, POLLOUT, 0};
            r = poll(&p, 1, static_cast<int>(connect_ms));
            if (r == 1) {
                int so = 0;
                socklen_t sl = sizeof so;
                getsockopt(fd, SOL_SOCKET, SO_ERROR, &so, &sl);
                r = so == 0 ? 0 : -1;
                if (so == ECONNREFUSED) err = host + " refused the connection. Is Sunshine running?";
            } else {
                if (r == 0) err = host + " didn't answer";
                r = -1;
            }
        }
        if (r == 0) {
            int fl = fcntl(fd, F_GETFL);
            fcntl(fd, F_SETFL, fl & ~O_NONBLOCK);
            int one = 1;
            setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof one);
            break;
        }
        close(fd);
        fd = -1;
    }
    freeaddrinfo(res);
    return fd;
}

struct Conn {
    int fd = -1;
    SSL *ssl = nullptr;

    ssize_t read(void *buf, size_t n) {
        if (ssl) {
            int r = SSL_read(ssl, buf, static_cast<int>(n));
            if (r > 0) return r;
            int e = SSL_get_error(ssl, r);
            if (e == SSL_ERROR_ZERO_RETURN) return 0;
            // A peer that closes without close_notify is common: treat as end.
            if (e == SSL_ERROR_SYSCALL && ERR_peek_error() == 0 && errno == 0) return 0;
            return -1;
        }
        for (;;) {
            ssize_t r = ::recv(fd, buf, n, 0);
            if (r < 0 && errno == EINTR) continue;
            return r;
        }
    }

    bool write_all(const void *buf, size_t n) {
        const char *p = static_cast<const char *>(buf);
        while (n > 0) {
            ssize_t w;
            if (ssl) {
                int r = SSL_write(ssl, p, static_cast<int>(n));
                w = r > 0 ? r : -1;
            } else {
                w = ::send(fd, p, n, MSG_NOSIGNAL);
                if (w < 0 && errno == EINTR) continue;
            }
            if (w <= 0) return false;
            p += w;
            n -= static_cast<size_t>(w);
        }
        return true;
    }
};

size_t find_header_end(const std::string &s) {
    size_t p = s.find("\r\n\r\n");
    return p == std::string::npos ? p : p + 4;
}

std::string lower(std::string s) {
    for (auto &c : s)
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    return s;
}

// Decodes a chunked body. False if it isn't complete yet.
bool dechunk(const std::string &in, std::string &out) {
    size_t p = 0;
    out.clear();
    for (;;) {
        size_t eol = in.find("\r\n", p);
        if (eol == std::string::npos) return false;
        size_t len = strtoul(in.substr(p, eol - p).c_str(), nullptr, 16);
        p = eol + 2;
        if (len == 0) return true;
        if (in.size() < p + len + 2) return false;
        out.append(in, p, len);
        p += len + 2;
    }
}

} // namespace

void http_cancel_all() {
    std::lock_guard<std::mutex> l(live_mu);
    cancelled = true;
    for (int fd : live_fds) shutdown(fd, SHUT_RDWR);
}

HttpResponse http_request(const HttpRequest &req) {
    HttpResponse resp;
    {
        std::lock_guard<std::mutex> l(live_mu);
        if (cancelled) {
            resp.error = "Stopped";
            return resp;
        }
    }
    uint32_t connect_ms = req.timeout_ms ? std::min<uint32_t>(req.timeout_ms, 5000) : 5000;
    int fd = dial(req.host, req.port, connect_ms, resp.error);
    if (fd < 0) return resp;
    LiveFd live(fd);
    sockaddr_storage peer{};
    socklen_t pl = sizeof peer;
    if (getpeername(fd, reinterpret_cast<sockaddr *>(&peer), &pl) == 0) {
        char ip[INET6_ADDRSTRLEN] = {};
        if (peer.ss_family == AF_INET)
            inet_ntop(AF_INET, &reinterpret_cast<sockaddr_in *>(&peer)->sin_addr, ip, sizeof ip);
        else if (peer.ss_family == AF_INET6)
            inet_ntop(AF_INET6, &reinterpret_cast<sockaddr_in6 *>(&peer)->sin6_addr, ip, sizeof ip);
        resp.peer = ip;
    }
    if (req.timeout_ms) set_timeouts(fd, req.timeout_ms);

    Conn c;
    c.fd = fd;
    SSL_CTX *ctx = nullptr;
    X509 *pin = nullptr;
    auto cleanup = [&] {
        if (c.ssl) {
            SSL_shutdown(c.ssl);
            SSL_free(c.ssl);
        }
        if (ctx) SSL_CTX_free(ctx);
        if (pin) X509_free(pin);
        close(fd);
    };

    if (req.https) {
        if (!req.pinned_cert_pem || !req.client_cert_pem || !req.client_key_pem) {
            resp.error = "Not paired with this PC";
            resp.tls_rejected = true;
            cleanup();
            return resp;
        }
        pin = cert_from_pem(req.pinned_cert_pem);
        X509 *mine = cert_from_pem(req.client_cert_pem);
        EVP_PKEY *key = key_from_pem(req.client_key_pem);
        ctx = SSL_CTX_new(TLS_client_method());
        bool setup = pin && mine && key && ctx;
        if (setup) {
            SSL_CTX_set_min_proto_version(ctx, TLS1_2_VERSION);
            setup = SSL_CTX_use_certificate(ctx, mine) == 1 && SSL_CTX_use_PrivateKey(ctx, key) == 1 &&
                    SSL_CTX_check_private_key(ctx) == 1;
            SSL_CTX_set_verify(ctx, SSL_VERIFY_PEER, verify_pinned);
            SSL_CTX_set_session_cache_mode(ctx, SSL_SESS_CACHE_OFF);
        }
        if (mine) X509_free(mine);
        if (key) EVP_PKEY_free(key);
        if (!setup) {
            resp.error = "The saved keys for this PC are damaged. Pair again";
            resp.tls_rejected = true;
            cleanup();
            return resp;
        }
        c.ssl = SSL_new(ctx);
        SSL_set_ex_data(c.ssl, pin_index(), pin);
        SSL_set_fd(c.ssl, fd);
        if (!is_ip_literal(req.host)) SSL_set_tlsext_host_name(c.ssl, req.host.c_str());
        ERR_clear_error();
        if (SSL_connect(c.ssl) != 1) {
            long v = SSL_get_verify_result(c.ssl);
            unsigned long e = ERR_peek_error();
            if (v != X509_V_OK) {
                resp.error = "This PC's certificate changed. Pair again";
                resp.tls_rejected = true;
            } else if (e != 0) {
                resp.error = "The PC refused the connection. Pair again";
                resp.tls_rejected = true;
            } else {
                resp.error = "Lost the connection to the PC";
            }
            cleanup();
            return resp;
        }
        // Belt and braces: the leaf we talk to is the pinned one.
        X509 *peer = SSL_get1_peer_certificate(c.ssl);
        bool same = peer && X509_cmp(peer, pin) == 0;
        if (peer) X509_free(peer);
        if (!same) {
            resp.error = "This PC's certificate changed. Pair again";
            resp.tls_rejected = true;
            cleanup();
            return resp;
        }
    }

    std::string hosthdr = req.host.find(':') != std::string::npos ? "[" + req.host + "]" : req.host;
    std::string head = std::string(req.body ? "POST " : "GET ") + req.path_and_query + " HTTP/1.1\r\n";
    head += "Host: " + hosthdr + ":" + std::to_string(req.port) + "\r\n";
    head += "User-Agent: moonzero\r\nAccept: */*\r\nConnection: close\r\n";
    if (req.body) {
        head += "Content-Type: " + std::string(req.content_type ? req.content_type : "application/octet-stream") + "\r\n";
        head += "Content-Length: " + std::to_string(req.body_len) + "\r\n";
    }
    head += "\r\n";
    if (!c.write_all(head.data(), head.size()) || (req.body && !c.write_all(req.body, req.body_len))) {
        resp.error = "Lost the connection to the PC";
        cleanup();
        return resp;
    }

    std::string raw;
    size_t hdr_end = std::string::npos;
    long content_len = -1;
    bool chunked = false;
    char buf[8192];
    bool complete = false;
    for (;;) {
        ssize_t n = c.read(buf, sizeof buf);
        if (n < 0) {
            if (req.https && hdr_end == std::string::npos && raw.empty()) {
                // TLS 1.3 reports a refused client certificate only here.
                unsigned long e = ERR_peek_error();
                if (e != 0) {
                    resp.tls_rejected = true;
                    resp.error = "The PC refused the connection. Pair again";
                }
            }
            if (resp.error.empty()) {
                bool stopped;
                {
                    std::lock_guard<std::mutex> l(live_mu);
                    stopped = cancelled;
                }
                resp.error = stopped ? "Stopped"
                             : (errno == EAGAIN || errno == EWOULDBLOCK) ? "The PC took too long to answer"
                                                                         : "Lost the connection to the PC";
            }
            cleanup();
            return resp;
        }
        if (n == 0) break;
        raw.append(buf, static_cast<size_t>(n));
        if (raw.size() > kMaxResponse) {
            resp.error = "The PC's answer was too long";
            cleanup();
            return resp;
        }
        if (hdr_end == std::string::npos) {
            hdr_end = find_header_end(raw);
            if (hdr_end != std::string::npos) {
                std::string h = lower(raw.substr(0, hdr_end));
                size_t cl = h.find("\r\ncontent-length:");
                if (cl != std::string::npos) content_len = strtol(h.c_str() + cl + 17, nullptr, 10);
                chunked = h.find("\r\ntransfer-encoding: chunked") != std::string::npos ||
                          h.find("\r\ntransfer-encoding:chunked") != std::string::npos;
            }
        }
        if (hdr_end != std::string::npos) {
            if (content_len >= 0 && raw.size() - hdr_end >= static_cast<size_t>(content_len)) {
                complete = true;
                break;
            }
            if (chunked) {
                std::string tmp;
                if (dechunk(raw.substr(hdr_end), tmp)) {
                    complete = true;
                    break;
                }
            }
        }
    }
    cleanup();
    (void)complete;

    if (hdr_end == std::string::npos) {
        resp.error = "The PC sent no answer";
        return resp;
    }
    // "HTTP/1.1 200 OK"
    size_t sp = raw.find(' ');
    resp.status = sp == std::string::npos ? 0 : atoi(raw.c_str() + sp + 1);
    std::string body = raw.substr(hdr_end);
    if (chunked) {
        std::string out;
        dechunk(body, out);
        body.swap(out);
    } else if (content_len >= 0 && body.size() > static_cast<size_t>(content_len)) {
        body.resize(static_cast<size_t>(content_len));
    }
    resp.body = std::move(body);
    resp.ok = resp.status >= 200 && resp.status < 300;
    if (!resp.ok) {
        resp.error = "The PC answered with error " + std::to_string(resp.status);
        if (req.https && (resp.status == 401 || resp.status == 403)) resp.tls_rejected = true;
    }
    return resp;
}

} // namespace mz
