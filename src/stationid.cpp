#include <cctype>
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

#include "stationid.hpp"
#include "morse.hpp"

#include <sstream>
#include <vector>
#include <algorithm>

namespace dcw {

namespace {
std::vector<std::string> words(const std::string& s) {
    std::vector<std::string> v;
    std::istringstream in(upper_ascii(s));
    std::string w;
    while (in >> w) v.push_back(w);
    return v;
}
std::string bare(std::string w) {
    while (!w.empty() && !std::isalnum((unsigned char)w.back()) && w.back() != '>') w.pop_back();
    return w;
}
}  // namespace

bool ends_contact(const std::string& cw) {
    for (auto& w : words(cw)) {
        std::string b = bare(w);
        if (b == "SK" || b == "<SK>" || b == "CL") return true;
    }
    return false;
}

bool contains_id(const std::string& cw, const std::string& callsign) {
    if (callsign.empty()) return false;
    auto v = words(cw);
    for (size_t i = 0; i + 1 < v.size(); ++i)
        if (v[i] == "DE" && bare(v[i + 1]) == callsign) return true;
    return false;
}

IdPlan plan_identification(const std::string& cw, const std::string& callsign, bool ends, bool id_due) {
    IdPlan p;
    p.cw = cw;
    if (callsign.empty()) {
        if (ends || id_due) p.note = "Your call sign is not set in the config file, so no identification was added.";
        return p;
    }
    if (!(ends || id_due)) return p;
    if (contains_id(cw, callsign)) return p;
    auto v = words(cw);
    // Put the identification before a final K, SK or CL if there is one.
    size_t at = v.size();
    if (!v.empty()) {
        std::string last = bare(v.back());
        if (last == "K" || last == "SK" || last == "<SK>" || last == "CL" || last == "KN") at = v.size() - 1;
    }
    std::vector<std::string> out;
    for (size_t i = 0; i < v.size(); ++i) {
        if (i == at) {
            out.push_back("DE");
            out.push_back(callsign);
        }
        out.push_back(v[i]);
    }
    if (at == v.size()) {
        out.push_back("DE");
        out.push_back(callsign);
    }
    p.cw.clear();
    for (auto& w : out) {
        if (!p.cw.empty()) p.cw += ' ';
        p.cw += w;
    }
    p.id_added = true;
    p.note = ends ? "Identification DE " + callsign + " added because this message ends the contact."
                  : "Identification DE " + callsign + " added because it is due.";
    return p;
}

bool IdentificationTracker::due(double now_s) const {
    return in_contact_ && have_ref_ && now_s - ref_s_ >= interval_;
}

void IdentificationTracker::note_sent(double now_s, bool identified, bool ends) {
    if (ends) {
        in_contact_ = false;
        have_ref_ = false;
        return;
    }
    if (!in_contact_) {
        in_contact_ = true;
        have_ref_ = true;
        ref_s_ = now_s;
    }
    if (identified) {
        have_ref_ = true;
        ref_s_ = now_s;
    }
}

double IdentificationTracker::since_ref_s(double now_s) const {
    if (!in_contact_ || !have_ref_) return -1;
    return std::max(0.0, now_s - ref_s_);
}

void IdentificationTracker::restore(bool in_contact, double since_ref_s, double now_s) {
    in_contact_ = in_contact;
    have_ref_ = in_contact;
    ref_s_ = now_s - std::max(0.0, since_ref_s);
}

}  // namespace dcw
