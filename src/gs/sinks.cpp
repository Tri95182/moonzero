// moonzero-gs: where the stream's sound plays.
//
// Copyright (C) 2026 Tri Nguyen
// SPDX-License-Identifier: GPL-3.0-or-later
#include "sinks.hpp"
#include "util.hpp"

#include <pulse/context.h>
#include <pulse/introspect.h>
#include <pulse/mainloop.h>
#include <pulse/proplist.h>

#include <algorithm>
#include <cctype>

namespace mz {

namespace {

std::string lower(std::string s) {
    for (char &c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

bool has(const std::string &s, const char *part) { return s.find(part) != std::string::npos; }

SinkKind kind_of(SoundOut o) {
    switch (o) {
    case SoundOut::Builtin: return SinkKind::Builtin;
    case SoundOut::Hdmi: return SinkKind::Hdmi;
    case SoundOut::Usb: return SinkKind::Usb;
    case SoundOut::Bluetooth: return SinkKind::Bluetooth;
    case SoundOut::Auto: break;
    }
    return SinkKind::Hdmi;
}

// For the panel's label, in its font: capitals, no commas.
const char *shout(SinkKind k) {
    switch (k) {
    case SinkKind::Builtin: return "SPEAKER";
    case SinkKind::Hdmi: return "HDMI";
    case SinkKind::Usb: return "USB";
    case SinkKind::Bluetooth: return "BLUETOOTH";
    case SinkKind::Other: break;
    }
    return "";
}

} // namespace

SoundOut parse_sound_out(const std::string &s) {
    if (s == "builtin") return SoundOut::Builtin;
    if (s == "hdmi") return SoundOut::Hdmi;
    if (s == "usb") return SoundOut::Usb;
    if (s == "bluetooth") return SoundOut::Bluetooth;
    return SoundOut::Auto;
}

const char *kind_name(SinkKind k) {
    switch (k) {
    case SinkKind::Builtin: return "built-in";
    case SinkKind::Hdmi: return "hdmi";
    case SinkKind::Usb: return "usb";
    case SinkKind::Bluetooth: return "bluetooth";
    case SinkKind::Other: break;
    }
    return "other";
}

SinkKind classify(const std::string &name, const std::string &description,
                  const std::map<std::string, std::string> &props) {
    auto get = [&](const char *k) {
        auto it = props.find(k);
        return it == props.end() ? std::string() : lower(it->second);
    };
    std::string n = lower(name), d = lower(description), bus = get("device.bus"), api = get("device.api"),
                card = get("alsa.card_name"), factory = get("factory.name");
    // A null sink plays nowhere: Gh0st parks a paused app's sound on one.
    if (has(factory, "null") || n.rfind("gh0st-", 0) == 0 || has(n, "null")) return SinkKind::Other;
    if (api == "bluez5" || bus == "bluetooth" || n.rfind("bluez_", 0) == 0) return SinkKind::Bluetooth;
    if (bus == "usb" || has(n, ".usb-") || n.rfind("alsa_output.usb", 0) == 0) return SinkKind::Usb;
    if (has(n, "hdmi") || has(card, "hdmi") || has(d, "hdmi")) return SinkKind::Hdmi;
    if (n.rfind("alsa_output.", 0) == 0 || api == "alsa") return SinkKind::Builtin;
    return SinkKind::Other;
}

SinkPick pick_sink(const std::vector<Sink> &sinks, const std::string &default_sink, SoundOut want, bool on_hdmi) {
    if (want == SoundOut::Auto && !on_hdmi) return {};
    SinkKind kind = kind_of(want);
    const Sink *best = nullptr;
    for (const Sink &s : sinks) {
        if (s.kind != kind) continue;
        if (s.name == default_sink) return {s.name, ""};
        if (!best || s.index > best->index) best = &s;
    }
    if (best) return {best->name, ""};
    return {"", std::string("NO ") + shout(kind) + " SOUND"};
}

namespace {

struct Query {
    std::vector<Sink> *out;
    std::string *default_sink;
    int pending = 0;
    bool failed = false;
};

void on_server(pa_context *, const pa_server_info *i, void *u) {
    auto *q = static_cast<Query *>(u);
    if (i && i->default_sink_name) *q->default_sink = i->default_sink_name;
    q->pending--;
}

void on_sink(pa_context *, const pa_sink_info *i, int eol, void *u) {
    auto *q = static_cast<Query *>(u);
    if (eol != 0) {
        if (eol < 0) q->failed = true;
        q->pending--;
        return;
    }
    if (!i) return;
    Sink s;
    s.index = i->index;
    s.name = i->name ? i->name : "";
    s.description = i->description ? i->description : "";
    std::map<std::string, std::string> props;
    if (i->proplist) {
        void *state = nullptr;
        while (const char *k = pa_proplist_iterate(i->proplist, &state))
            if (const char *v = pa_proplist_gets(i->proplist, k)) props[k] = v;
    }
    s.kind = classify(s.name, s.description, props);
    q->out->push_back(std::move(s));
}

} // namespace

bool list_sinks(std::vector<Sink> &out, std::string &default_sink, std::string &err, int timeout_ms) {
    out.clear();
    default_sink.clear();
    pa_mainloop *ml = pa_mainloop_new();
    if (!ml) {
        err = "no memory";
        return false;
    }
    pa_context *c = pa_context_new(pa_mainloop_get_api(ml), "moonzero");
    bool ok = false;
    int64_t deadline = now_ms() + timeout_ms;
    // One turn of the loop, never past the deadline.
    auto step = [&] {
        int64_t left = deadline - now_ms();
        if (left <= 0) return false;
        return pa_mainloop_prepare(ml, static_cast<int>(left * 1000)) >= 0 && pa_mainloop_poll(ml) >= 0 &&
               pa_mainloop_dispatch(ml) >= 0;
    };
    Query q{&out, &default_sink};
    if (!c || pa_context_connect(c, nullptr, PA_CONTEXT_NOAUTOSPAWN, nullptr) < 0) {
        err = "no sound server";
    } else {
        for (;;) {
            pa_context_state_t st = pa_context_get_state(c);
            if (st == PA_CONTEXT_READY) {
                ok = true;
                break;
            }
            if (!PA_CONTEXT_IS_GOOD(st) || !step()) {
                err = "the sound server didn't answer";
                break;
            }
        }
        if (ok) {
            q.pending = 2;
            if (pa_operation *op = pa_context_get_server_info(c, on_server, &q)) pa_operation_unref(op);
            else q.pending--;
            if (pa_operation *op = pa_context_get_sink_info_list(c, on_sink, &q)) {
                pa_operation_unref(op);
            } else {
                q.pending--;
                q.failed = true;
            }
            while (q.pending > 0) {
                if (!PA_CONTEXT_IS_GOOD(pa_context_get_state(c)) || !step()) {
                    ok = false;
                    err = "the sound server didn't list its outputs";
                    break;
                }
            }
            if (q.failed) {
                ok = false;
                err = "the sound server didn't list its outputs";
            }
        }
        pa_context_disconnect(c);
    }
    if (c) pa_context_unref(c);
    pa_mainloop_free(ml);
    return ok;
}

} // namespace mz
