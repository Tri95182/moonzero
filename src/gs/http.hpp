// moonzero-gs: a small HTTP and HTTPS client for the GameStream API.
//
// GameStream hosts (Sunshine, Apollo, GeForce Experience) use a
// self-signed certificate. There is no CA to check it against, so this
// client pins it: the server's certificate is learnt while pairing, when
// the PIN proves who sent it, and every HTTPS request after that accepts
// exactly that certificate and nothing else. Certificate checks are never
// turned off.
//
// Copyright (C) 2026 Tri Nguyen
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <cstdint>
#include <string>

namespace mz {

struct HttpRequest {
    bool https = false;
    std::string host;
    uint16_t port = 0;
    std::string path_and_query; // starts with '/'
    // HTTPS: the server certificate to accept (PEM), and our own.
    const char *pinned_cert_pem = nullptr;
    const char *client_cert_pem = nullptr;
    const char *client_key_pem = nullptr;
    // 0: no limit, as while the host waits for the PIN.
    uint32_t timeout_ms = 10000;
    // POST when set.
    const char *content_type = nullptr;
    const uint8_t *body = nullptr;
    size_t body_len = 0;
};

struct HttpResponse {
    bool ok = false;      // a 2xx answer arrived
    int status = 0;       // the HTTP status, 0 if none arrived
    bool tls_rejected = false; // the server's certificate isn't the pinned one, or ours was refused
    std::string body;
    std::string error;    // why it failed, for the user
    std::string peer;     // the IP address it connected to
};

HttpResponse http_request(const HttpRequest &req);

// Ends every request in flight from another thread (SIGTERM).
void http_cancel_all();

} // namespace mz
