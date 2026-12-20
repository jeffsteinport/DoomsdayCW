// DoomsdayCW - offline CW (Morse) appliance for ham radio.
// Copyright (C) 2026 Jeff Steinport
//
// This program is free software: you can redistribute it and/or modify
// it under the terms of the GNU General Public License, version 3, as
// published by the Free Software Foundation.
//
// This program is distributed in the hope that it will be useful,
// but WITHOUT ANY WARRANTY; without even the implied warranty of
// MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
// GNU General Public License for more details.
//
// You should have received a copy of the GNU General Public License
// along with this program.  If not, see <https://www.gnu.org/licenses/>.

#include "replies.hpp"
#include "llm.hpp"
#include "morse.hpp"

#include <cctype>
#include <sstream>

namespace dcw {

std::string expand_cw(const std::string& raw);

namespace {

std::vector<std::string> tokens(const std::string& s) {
    std::vector<std::string> out;
    std::istringstream in(upper_ascii(s));
    std::string t;
    while (in >> t) {
        // strip punctuation around the token, keep '/' and '?'
        size_t b = 0, e = t.size();
        while (b < e && !std::isalnum((unsigned char)t[b]) && t[b] != '<' && t[b] != '*') ++b;
        while (e > b && !std::isalnum((unsigned char)t[e - 1]) && t[e - 1] != '/' && t[e - 1] != '?' &&
               t[e - 1] != '>')
            --e;
        if (e > b) out.push_back(t.substr(b, e - b));
    }
    return out;
}

std::string base_call(const std::string& c) {
    // Compare call signs ignoring a leading "*" (uncertain decode marker is
    // not used) and nothing else.
    return c;
}

}  // namespace

bool looks_like_callsign(const std::string& token) {
    std::string t = upper_ascii(token);
    if (t.size() < 3 || t.size() > 12) return false;
    bool digit = false, alpha = false, slash = false;
    for (unsigned char c : t) {
        if (std::isdigit(c)) digit = true;
        else if (std::isalpha(c)) alpha = true;
        else if (c == '/') slash = true;
        else return false;
    }
    if (!digit || !alpha) return false;
    if (t.front() == '/' || t.back() == '/') return false;
    // The part after the last digit must end with letters (the suffix), unless
    // there is a portable suffix.
    if (!slash && std::isdigit((unsigned char)t.back())) return false;
    // Reports such as 5NN are not calls: require the first character to be a letter or digit
    // and at least one letter after the digit.
    size_t last_digit = t.find_last_of("0123456789");
    if (last_digit == std::string::npos) return false;
    bool letter_after = false;
    for (size_t i = last_digit + 1; i < t.size(); ++i)
        if (std::isalpha((unsigned char)t[i])) letter_after = true;
    return letter_after;
}

ReplyPlan suggest_replies(const std::string& raw_heard, const StationConfig& cfg) {
    ReplyPlan p;
    auto t = tokens(raw_heard);
    const std::string me = cfg.callsign;

    auto is_me = [&](const std::string& s) { return !me.empty() && s == me; };

    bool cq = false, ending = false, exchange = false, uncertain = false;
    for (auto& w : t) {
        if (w == "CQ") cq = true;
        if (w == "SK" || w == "<SK>" || w == "73" || w == "88" || w == "CL") ending = true;
        if (w == "RST" || w == "NAME" || w == "QTH" || w == "UR" || w == "TNX" || w == "R") exchange = true;
        if (w.find('*') != std::string::npos) uncertain = true;
    }

    // Other station's call: the call after the last "DE", if it looks like a
    // call sign and is not ours. Otherwise, if exactly one call-like token is
    // present and it is not ours, use it. Anything uncertain is left out.
    std::string other;
    for (size_t i = 0; i + 1 < t.size(); ++i) {
        if (t[i] == "DE" && looks_like_callsign(t[i + 1]) && !is_me(t[i + 1])) other = t[i + 1];
    }
    if (other.empty()) {
        std::vector<std::string> calls;
        for (auto& w : t)
            if (looks_like_callsign(w) && !is_me(w)) {
                bool seen = false;
                for (auto& c : calls) seen = seen || c == w;
                if (!seen) calls.push_back(w);
            }
        if (calls.size() == 1) other = calls[0];
    }
    // A call containing the decoder's unknown marker is not reliable.
    if (other.find('*') != std::string::npos) other.clear();
    p.other_call = other;

    bool addressed_to_me = false;
    if (!me.empty()) {
        for (size_t i = 0; i < t.size(); ++i)
            if (t[i] == me && (i + 1 >= t.size() || t[i + 1] != "DE")) addressed_to_me = true;
        // "ME DE OTHER": our call before DE.
        for (size_t i = 0; i + 1 < t.size(); ++i)
            if (t[i] == me && t[i + 1] == "DE") addressed_to_me = true;
    }

    auto add = [&](const std::string& label, const std::string& cw) {
        if (cw.empty()) return;
        for (auto& r : p.replies)
            if (r.cw == cw) return;
        p.replies.push_back({label, cw, expand_cw(cw)});
    };
    auto prefix = [&]() {
        std::string s;
        if (!other.empty()) s += other + " ";
        if (!me.empty()) s += "DE " + me + " ";
        return s;
    };

    if (me.empty()) {
        p.situation = "no_callsign";
        p.summary = "Your call sign is not set in the config file, so replies that need it are not offered.";
    }

    if (ending && !cq) {
        p.situation = "ending";
        p.summary = "The other station is ending the contact or sending best regards.";
        add("Say best regards and end the contact", prefix() + "73 SK");
        add("Say best regards", prefix() + "73");
    } else if (cq && !addressed_to_me) {
        p.situation = "cq";
        p.summary = other.empty() ? "A station is calling any station (CQ). Its call sign was not read reliably."
                                  : "Station " + other + " is calling any station (CQ).";
        if (!me.empty()) {
            if (!other.empty()) {
                add("Answer " + other + " with your call sign", other + " DE " + me + " " + me + " K");
                if (!cfg.name.empty())
                    add("Answer " + other + " and give your name",
                        other + " DE " + me + " " + me + " NAME " + cfg.name + " K");
            } else {
                add("Answer with your call sign", me + " " + me + " K");
                if (!cfg.name.empty()) add("Answer and give your name", me + " " + me + " NAME " + cfg.name + " K");
            }
        }
    } else if (addressed_to_me && !exchange) {
        p.situation = "calling_you";
        p.summary = other.empty() ? "A station is calling you. Its call sign was not read reliably."
                                  : "Station " + other + " is calling you.";
        if (!me.empty()) {
            std::string body = "UR RST 599";
            if (!cfg.name.empty()) body += " NAME " + cfg.name;
            if (!cfg.qth.empty()) body += " QTH " + cfg.qth;
            add("Answer with a signal report" + std::string(cfg.name.empty() ? "" : ", your name") +
                    (cfg.qth.empty() ? "" : " and your location"),
                prefix() + body + " K");
            add("Answer with a signal report only", prefix() + "UR RST 599 K");
        }
    } else if (exchange || addressed_to_me) {
        p.situation = "exchange";
        p.summary = "The other station sent a signal report or station details.";
        add("Say received, thanks", prefix() + "R TNX K");
        add("Say best regards and end the contact", prefix() + "R TNX 73 SK");
        if (!me.empty() && !cfg.name.empty())
            add("Say received, thanks, and give your name", prefix() + "R TNX NAME " + cfg.name + " K");
    } else {
        p.situation = "other";
        p.summary = "No standard call or exchange was recognised. Type your own message.";
        add("Ask them to send again", prefix() + "AGN?");
        add("Say received", prefix() + "R");
    }
    if (uncertain && p.other_call.empty())
        p.summary += " Some characters were not decoded clearly.";
    (void)base_call;
    return p;
}

}  // namespace dcw
