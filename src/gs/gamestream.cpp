// Copyright (C) 2026 Tri Nguyen
// SPDX-License-Identifier: GPL-3.0-or-later
#include "gamestream.hpp"

#include <openssl/rand.h>

#include <arpa/inet.h>
#include <cstring>
#include <sys/stat.h>
#include <unistd.h>

namespace mz {

namespace {

const char *const kFallbackId = "0123456789ABCDEF";

std::string upper(std::string s) {
    for (auto &c : s)
        if (c >= 'a' && c <= 'z') c = static_cast<char>(c - 'a' + 'A');
    return s;
}

bool valid_id(const std::string &s) {
    if (s.size() != 16) return false;
    for (char c : s)
        if (!((c >= '0' && c <= '9') || (c >= 'A' && c <= 'F'))) return false;
    return true;
}

int to_int(const std::optional<std::string> &s, int dflt) {
    if (!s || s->empty()) return dflt;
    char *end = nullptr;
    long v = strtol(s->c_str(), &end, 10);
    return end == s->c_str() ? dflt : static_cast<int>(v);
}

std::optional<ServerInfo> parse_info(const std::string &doc, std::string &err) {
    auto st = xml::root_status(doc);
    if (!st) {
        err = "The PC's answer made no sense";
        return std::nullopt;
    }
    if (st->code != 200) {
        err = describe_status(*st);
        return std::nullopt;
    }
    ServerInfo si;
    si.hostname = xml::text(doc, "hostname").value_or("");
    si.uniqueid = xml::text(doc, "uniqueid").value_or("");
    si.app_version = xml::text(doc, "appversion").value_or("");
    si.gfe_version = xml::text(doc, "GfeVersion").value_or("");
    si.state = xml::text(doc, "state").value_or("");
    si.paired = xml::text(doc, "PairStatus").value_or("0") == "1";
    si.current_game = to_int(xml::text(doc, "currentgame"), 0);
    si.codec_support = to_int(xml::text(doc, "ServerCodecModeSupport"), SCM_H264);
    int hp = to_int(xml::text(doc, "HttpsPort"), 47984);
    si.https_port = (hp > 0 && hp <= 65535) ? static_cast<uint16_t>(hp) : 47984;
    si.nvidia = si.state.find("MJOLNIR") != std::string::npos;
    // GeForce Experience keeps the last game set after a stream; only a
    // busy server is really running one.
    if (si.state.find("_SERVER_BUSY") == std::string::npos) si.current_game = 0;
    if (si.app_version.empty()) {
        err = "This doesn't look like a GameStream PC";
        return std::nullopt;
    }
    if (si.hostname.empty()) si.hostname = "PC";
    return si;
}

std::string query_base(const std::string &id) {
    return "uniqueid=" + id + "&uuid=" + random_uuid();
}

} // namespace

std::string describe_status(const xml::Status &s) {
    std::string m = one_line(s.message, 120);
    if (m.empty()) return "The PC said no (error " + std::to_string(s.code) + ")";
    return "The PC said: " + m;
}

std::optional<Identity> Identity::load(bool create, std::string &err) {
    std::string base = config_dir();
    std::string dir = base + "/client";
    if (!make_dirs(dir, 0700)) {
        err = "Can't write to " + dir;
        return std::nullopt;
    }
    chmod(base.c_str(), 0700);
    chmod(dir.c_str(), 0700);
    Identity me;
    auto cert = read_file(dir + "/cert.pem");
    auto key = read_file(dir + "/key.pem");
    auto id = read_file(dir + "/uniqueid");
    if (cert && key && id && valid_id(upper(*id)) && cert->find("BEGIN CERTIFICATE") != std::string::npos) {
        me.cert_pem = *cert;
        me.key_pem = *key;
        me.unique_id = upper(*id);
        return me;
    }
    if (!create) {
        err = "Not paired with this PC yet";
        return std::nullopt;
    }
    // RSA-2048: every host takes it, and it is quick to make on this CPU.
    CLIENT_KEYPAIR_CONFIG kc{};
    kc.algorithm = "RSA";
    kc.parameter = "2048";
    PCLIENT_KEYPAIR kp = LiGenerateClientKeyPair(&kc);
    if (!kp || !kp->clientCertPem || !kp->clientKeyPem) {
        LiFreeClientKeyPair(kp);
        err = "Couldn't make this device's pairing key";
        return std::nullopt;
    }
    me.cert_pem = kp->clientCertPem;
    me.key_pem = kp->clientKeyPem;
    LiFreeClientKeyPair(kp);
    me.unique_id = upper(random_hex(8));
    if (!write_private(dir + "/key.pem", me.key_pem) || !write_private(dir + "/cert.pem", me.cert_pem) ||
        !write_private(dir + "/uniqueid", me.unique_id)) {
        err = "Can't save this device's pairing key";
        return std::nullopt;
    }
    return me;
}

Host::Host(Address a) : addr_(std::move(a)) {}

std::string Host::pin_path() const {
    return config_dir() + "/pins/" + host_key(addr_.pin.empty() ? addr_.host + ":" + std::to_string(addr_.port) : addr_.pin) + ".pem";
}

bool Host::load_pin() {
    auto p = read_file(pin_path());
    if (!p || p->find("BEGIN CERTIFICATE") == std::string::npos) {
        pin_.clear();
        return false;
    }
    pin_ = *p;
    return true;
}

bool Host::save_pin(const std::string &pem) {
    std::string dir = config_dir() + "/pins";
    if (!make_dirs(dir, 0700)) return false;
    chmod(dir.c_str(), 0700);
    if (!write_private(pin_path(), pem)) return false;
    pin_ = pem;
    return true;
}

void Host::forget_pin() {
    unlink(pin_path().c_str());
    pin_.clear();
}

HttpResponse Host::get(bool https, const std::string &path, const Identity *me, uint32_t timeout_ms) {
    HttpRequest r;
    r.https = https;
    r.host = addr_.dial();
    r.port = https ? https_port_ : addr_.port;
    r.path_and_query = path;
    r.timeout_ms = timeout_ms;
    if (https) {
        r.pinned_cert_pem = pin_.empty() ? nullptr : pin_.c_str();
        r.client_cert_pem = me ? me->cert_pem.c_str() : nullptr;
        r.client_key_pem = me ? me->key_pem.c_str() : nullptr;
    }
    HttpResponse resp = http_request(r);
    if (!resp.peer.empty()) peer_ = resp.peer;
    return resp;
}

std::optional<ServerInfo> Host::info_http(std::string &err) {
    std::string id = kFallbackId;
    std::string e2;
    if (auto me = Identity::load(false, e2)) id = me->unique_id;
    HttpResponse r = get(false, "/serverinfo?" + query_base(id), nullptr, 5000);
    if (!r.ok) {
        err = r.error;
        return std::nullopt;
    }
    auto si = parse_info(r.body, err);
    if (si) https_port_ = si->https_port;
    return si;
}

std::optional<ServerInfo> Host::info_https(const Identity &me, std::string &err, bool &rejected) {
    rejected = false;
    if (pin_.empty()) {
        err = "Not paired with this PC yet";
        rejected = true;
        return std::nullopt;
    }
    HttpResponse r = get(true, "/serverinfo?" + query_base(me.unique_id), &me, 5000);
    if (!r.ok) {
        err = r.error;
        rejected = r.tls_rejected;
        return std::nullopt;
    }
    auto si = parse_info(r.body, err);
    if (si) https_port_ = si->https_port;
    return si;
}

bool Host::pair(const Identity &me, const ServerInfo &si, const std::string &pin, std::string &err) {
    https_port_ = si.https_port;
    PAIRING_CONFIG pc{};
    pc.pin = pin.c_str();
    pc.clientCertPem = me.cert_pem.c_str();
    pc.clientKeyPem = me.key_pem.c_str();
    pc.uniqueId = si.nvidia ? nullptr : me.unique_id.c_str();
    pc.clientDeviceName = "moonzero";
    pc.appVersion = si.app_version.c_str();
    PPAIRING_CONTEXT ctx = LiAllocatePairingContext(&pc);
    if (!ctx) {
        err = "Couldn't start pairing";
        return false;
    }
    std::string unverified;
    std::string body;
    std::string transport;
    const uint8_t *prev = nullptr;
    size_t prev_len = 0;
    bool told_waiting = false;
    int status;
    for (;;) {
        PHTTP_REQUEST_DATA req = nullptr;
        status = LiNextPairingStep(ctx, &req, prev, prev_len);
        if (status != LI_PS_SEND_REQ || !req) break;
        prev = nullptr;
        prev_len = 0;
        if (req->unverifiedCertPem) unverified = req->unverifiedCertPem;
        HttpRequest hr;
        hr.https = req->useHttps;
        hr.host = addr_.dial();
        hr.port = req->useHttps ? https_port_ : addr_.port;
        hr.path_and_query = std::string(req->path ? req->path : "/");
        if (req->query && req->query[0]) hr.path_and_query += std::string("?") + req->query;
        hr.timeout_ms = req->timeoutMs;
        hr.content_type = req->contentType;
        hr.body = req->postBody;
        hr.body_len = req->postBodyLength;
        if (req->useHttps) {
            hr.pinned_cert_pem = unverified.empty() ? nullptr : unverified.c_str();
            hr.client_cert_pem = me.cert_pem.c_str();
            hr.client_key_pem = me.key_pem.c_str();
        }
        if (req->timeoutMs == 0 && !told_waiting) {
            say("pairing"); // the PC now waits for the PIN
            told_waiting = true;
        }
        HttpResponse r = http_request(hr);
        LiFreeHttpRequestData(req);
        if (!r.ok) {
            if (transport.empty()) transport = r.error;
            continue;
        }
        body = std::move(r.body);
        prev = reinterpret_cast<const uint8_t *>(body.data());
        prev_len = body.size();
    }
    LiFreePairingContext(ctx);
    switch (status) {
    case LI_PS_OK:
        if (unverified.empty() || !save_pin(unverified)) {
            err = "Paired, but couldn't save the PC's certificate";
            return false;
        }
        return true;
    case LI_PS_INCORRECT_PIN: err = "Wrong PIN. Try again"; break;
    case LI_PS_ALREADY_IN_PROGRESS: err = "Another device is pairing with this PC"; break;
    case LI_PS_CRYPTO_ERROR: err = "Pairing failed: the PC's answer didn't check out"; break;
    case LI_PS_INVALID_RESP: err = "The PC's answer made no sense"; break;
    case LI_PS_MISSING_RESP: err = transport.empty() ? "The PC stopped answering" : transport; break;
    case LI_PS_SERVER_ERROR:
        err = (si.nvidia && si.current_game) ? "Close the game on the PC, then pair" : "The PC refused to pair";
        break;
    default: err = "Pairing failed"; break;
    }
    return false;
}

std::optional<std::vector<App>> Host::apps(const Identity &me, std::string &err, bool &rejected) {
    rejected = false;
    HttpResponse r = get(true, "/applist?" + query_base(me.unique_id), &me, 10000);
    if (!r.ok) {
        err = r.error;
        rejected = r.tls_rejected;
        return std::nullopt;
    }
    auto st = xml::root_status(r.body);
    if (!st || st->code != 200) {
        err = st ? describe_status(*st) : "The PC's answer made no sense";
        return std::nullopt;
    }
    std::vector<App> out;
    for (auto b : xml::blocks(r.body, "App")) {
        App a;
        a.id = to_int(xml::text(b, "ID"), 0);
        a.title = one_line(xml::text(b, "AppTitle").value_or(""), 80);
        if (a.id != 0 && !a.title.empty()) out.push_back(std::move(a));
        if (out.size() >= 200) break;
    }
    return out;
}

bool Host::launch(const Identity &me, const ServerInfo &si, int app_id, bool pc_audio,
                  STREAM_CONFIGURATION &cfg, std::string &rtsp_url, std::string &err) {
    https_port_ = si.https_port;
    if (RAND_bytes(reinterpret_cast<unsigned char *>(cfg.remoteInputAesKey), sizeof cfg.remoteInputAesKey) != 1)
        abort();
    memset(cfg.remoteInputAesIv, 0, sizeof cfg.remoteInputAesIv);
    uint32_t keyid = 0;
    if (RAND_bytes(reinterpret_cast<unsigned char *>(cfg.remoteInputAesIv), sizeof keyid) != 1) abort();
    memcpy(&keyid, cfg.remoteInputAesIv, sizeof keyid);
    keyid = htonl(keyid);
    std::string rikey = hex(reinterpret_cast<const uint8_t *>(cfg.remoteInputAesKey), sizeof cfg.remoteInputAesKey);

    int fps = (si.nvidia && cfg.fps > 60) ? 0 : cfg.fps;
    bool resume = si.current_game != 0;
    std::string q = std::string(resume ? "/resume?" : "/launch?") + query_base(me.unique_id) +
                    "&appid=" + std::to_string(app_id) + "&mode=" + std::to_string(cfg.width) + "x" +
                    std::to_string(cfg.height) + "x" + std::to_string(fps) +
                    "&additionalStates=1&sops=0&rikey=" + rikey +
                    "&rikeyid=" + std::to_string(static_cast<int32_t>(keyid)) +
                    "&localAudioPlayMode=" + (pc_audio ? "1" : "0") +
                    "&surroundAudioInfo=" +
                    std::to_string(SURROUNDAUDIOINFO_FROM_AUDIO_CONFIGURATION(cfg.audioConfiguration)) +
                    "&remoteControllersBitmap=0&gcmap=0" + LiGetLaunchUrlQueryParameters();
    // Starting a game can take a while on the PC.
    HttpResponse r = get(true, q, &me, 60000);
    if (!r.ok) {
        err = r.error;
        return false;
    }
    auto st = xml::root_status(r.body);
    if (!st || st->code != 200) {
        err = st ? describe_status(*st) : "The PC's answer made no sense";
        return false;
    }
    auto ok = xml::text(r.body, resume ? "resume" : "gamesession");
    if (!ok) ok = xml::text(r.body, resume ? "gamesession" : "resume");
    if (!ok || *ok == "0") {
        err = resume ? "The PC couldn't resume the app" : "The PC couldn't start the app";
        return false;
    }
    rtsp_url = xml::text(r.body, "sessionUrl0").value_or("");
    return true;
}

bool Host::quit_app(const Identity &me, std::string &err) {
    HttpResponse r = get(true, "/cancel?" + query_base(me.unique_id), &me, 20000);
    if (!r.ok) {
        err = r.error;
        return false;
    }
    auto st = xml::root_status(r.body);
    if (!st || st->code != 200) {
        err = st ? describe_status(*st) : "The PC's answer made no sense";
        return false;
    }
    if (xml::text(r.body, "cancel").value_or("0") == "0") {
        err = "The PC didn't quit the app";
        return false;
    }
    return true;
}

} // namespace mz
