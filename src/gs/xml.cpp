// Copyright (C) 2026 Tri Nguyen
// SPDX-License-Identifier: GPL-3.0-or-later
#include "xml.hpp"

#include <cstdlib>

namespace mz::xml {

namespace {

// Finds "<name" followed by '>', '/' or whitespace, from `from`.
size_t find_open(std::string_view doc, std::string_view name, size_t from, size_t &body) {
    for (;;) {
        size_t p = doc.find('<', from);
        if (p == std::string_view::npos) return p;
        if (doc.compare(p + 1, name.size(), name) == 0) {
            size_t q = p + 1 + name.size();
            if (q < doc.size()) {
                char c = doc[q];
                if (c == '>' || c == ' ' || c == '\t' || c == '\r' || c == '\n' || c == '/') {
                    size_t gt = doc.find('>', q);
                    if (gt == std::string_view::npos) return std::string_view::npos;
                    // <name/> is an empty element: its body starts and ends here.
                    body = gt + 1;
                    if (doc[gt - 1] == '/') body = std::string_view::npos - 1;
                    return p;
                }
            }
        }
        from = p + 1;
    }
}

void append_utf8(std::string &out, unsigned long cp) {
    if (cp < 0x80) {
        out.push_back(static_cast<char>(cp));
    } else if (cp < 0x800) {
        out.push_back(static_cast<char>(0xC0 | (cp >> 6)));
        out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    } else if (cp < 0x10000) {
        out.push_back(static_cast<char>(0xE0 | (cp >> 12)));
        out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    } else if (cp < 0x110000) {
        out.push_back(static_cast<char>(0xF0 | (cp >> 18)));
        out.push_back(static_cast<char>(0x80 | ((cp >> 12) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    }
}

} // namespace

std::string unescape(std::string_view s) {
    std::string out;
    out.reserve(s.size());
    for (size_t i = 0; i < s.size(); i++) {
        if (s[i] != '&') {
            out.push_back(s[i]);
            continue;
        }
        size_t semi = s.find(';', i);
        if (semi == std::string_view::npos || semi - i > 10) {
            out.push_back('&');
            continue;
        }
        std::string_view ent = s.substr(i + 1, semi - i - 1);
        if (ent == "amp") out.push_back('&');
        else if (ent == "lt") out.push_back('<');
        else if (ent == "gt") out.push_back('>');
        else if (ent == "quot") out.push_back('"');
        else if (ent == "apos") out.push_back('\'');
        else if (!ent.empty() && ent[0] == '#') {
            std::string num(ent.substr(1));
            unsigned long cp = (num.size() > 1 && (num[0] == 'x' || num[0] == 'X'))
                                   ? strtoul(num.c_str() + 1, nullptr, 16)
                                   : strtoul(num.c_str(), nullptr, 10);
            append_utf8(out, cp);
        } else {
            out.append(s.substr(i, semi - i + 1));
        }
        i = semi;
    }
    return out;
}

std::optional<std::string> text(std::string_view doc, std::string_view name) {
    size_t body = 0;
    size_t p = find_open(doc, name, 0, body);
    if (p == std::string_view::npos) return std::nullopt;
    if (body == std::string_view::npos - 1) return std::string();
    std::string close = "</" + std::string(name) + ">";
    size_t e = doc.find(close, body);
    if (e == std::string_view::npos) return std::nullopt;
    std::string_view inner = doc.substr(body, e - body);
    // CDATA, if a host ever sends it.
    if (inner.size() >= 12 && inner.substr(0, 9) == "<![CDATA[" && inner.substr(inner.size() - 3) == "]]>")
        return std::string(inner.substr(9, inner.size() - 12));
    return unescape(inner);
}

std::vector<std::string_view> blocks(std::string_view doc, std::string_view name) {
    std::vector<std::string_view> out;
    std::string close = "</" + std::string(name) + ">";
    size_t from = 0;
    for (;;) {
        size_t body = 0;
        size_t p = find_open(doc, name, from, body);
        if (p == std::string_view::npos) break;
        if (body == std::string_view::npos - 1) {
            from = p + 1;
            continue;
        }
        size_t e = doc.find(close, body);
        if (e == std::string_view::npos) break;
        out.push_back(doc.substr(body, e - body));
        from = e + close.size();
    }
    return out;
}

std::optional<Status> root_status(std::string_view doc) {
    size_t body = 0;
    size_t p = find_open(doc, "root", 0, body);
    if (p == std::string_view::npos) return std::nullopt;
    size_t gt = doc.find('>', p);
    std::string_view tag = doc.substr(p, gt - p);
    Status s;
    s.code = 200;
    size_t c = tag.find("status_code=\"");
    if (c != std::string_view::npos) s.code = atoi(std::string(tag.substr(c + 13, 8)).c_str());
    size_t m = tag.find("status_message=\"");
    if (m != std::string_view::npos) {
        size_t q = tag.find('"', m + 16);
        if (q != std::string_view::npos) s.message = unescape(tag.substr(m + 16, q - m - 16));
    }
    return s;
}

} // namespace mz::xml
