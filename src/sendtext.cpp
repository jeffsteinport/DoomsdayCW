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

#include "sendtext.hpp"
#include "llm.hpp"
#include "morse.hpp"

#include <algorithm>
#include <cctype>
#include <sstream>

namespace dcw {

// Declared in llm.cpp (Phase 2 fixed receive table).
std::string expand_cw(const std::string& raw);

namespace {

struct Rule { const char* english; const char* cw; };

// Longest matching phrase wins. Phrases are lower case, words separated by
// single spaces.
const Rule kRules[] = {
    // Calling
    {"calling any station", "CQ"}, {"calling cq", "CQ"}, {"calling all stations", "CQ"},
    {"who is calling me", "QRZ"}, {"who is calling", "QRZ"},
    // "this is" is not converted to DE: in ordinary English ("this is a test") it is not an identification.
    {"from", "DE"},
    // Common words
    {"please", "PSE"}, {"thanks", "TNX"}, {"thank you", "TNX"}, {"many thanks", "TNX"},
    {"for", "FER"}, {"your", "UR"}, {"you are", "UR"}, {"you're", "UR"}, {"yours", "URS"},
    {"and", "ES"}, {"here", "HR"}, {"now", "NW"}, {"with", "WID"}, {"very", "VY"},
    {"about", "ABT"}, {"again", "AGN"}, {"sorry", "SRI"}, {"hope", "HPE"},
    {"see you later", "CUL"}, {"see you", "CU"}, {"be seeing you", "BCNU"}, {"goodbye", "GB"},
    {"good bye", "GB"},
    // Signal report and station details
    {"signal report is", "RST"}, {"signal report", "RST"}, {"signals are", "SIGS"},
    {"signal is", "SIG"}, {"signal", "SIG"}, {"my name is", "NAME"}, {"name is", "NAME"},
    {"the name here is", "NAME"}, {"my location is", "QTH"}, {"location is", "QTH"},
    {"my location", "QTH"}, {"operator", "OP"}, {"radio is", "RIG"}, {"antenna", "ANT"},
    {"antenna is", "ANT"}, {"power", "PWR"}, {"weather is", "WX"}, {"weather", "WX"},
    {"temperature", "TEMP"}, {"how are you copying", "HW?"}, {"how do you copy", "HW?"},
    {"how copy", "HW?"},
    // Greetings
    {"good morning", "GM"}, {"good afternoon", "GA"}, {"good evening", "GE"},
    {"good night", "GN"}, {"good day", "GD"}, {"dear", "DR"}, {"old man", "OM"},
    // Acknowledgements
    {"received", "R"}, {"roger", "R"}, {"all received", "R"}, {"i confirm receipt", "QSL"},
    {"i confirm", "CFM"}, {"confirm", "CFM"}, {"good luck", "GL"},
    {"best regards", "73"}, {"best wishes", "73"}, {"kind regards", "73"},
    {"love and kisses", "88"},
    // Turn-taking and ending
    {"back to you", "BK"}, {"go ahead", "K"}, {"over to you", "K"}, {"over", "K"},
    {"end of contact", "SK"}, {"end of message", "AR"}, {"closing station", "CL"},
    {"closing down", "CL"}, {"please wait", "AS"}, {"stand by", "AS"},
    // Q-codes
    {"interference from other stations", "QRM"}, {"static noise", "QRN"},
    {"fading signal", "QSB"}, {"low power", "QRP"}, {"high power", "QRO"},
    {"change frequency", "QSY"}, {"send slower", "QRS"}, {"send faster", "QRQ"},
    {"stop sending", "QRT"},
};

struct Tok {
    std::string lead;   ///< punctuation before the word
    std::string word;   ///< the word, lower case, as typed letters
    std::string orig;   ///< the word as typed
    std::string trail;  ///< punctuation after the word
};

bool is_word_char(unsigned char c) {
    return std::isalnum(c) || c == '/' || c == '\'' || c >= 0x80;
}

std::vector<Tok> tokenize(const std::string& s) {
    std::vector<Tok> out;
    std::istringstream in(s);
    std::string raw;
    while (in >> raw) {
        Tok t;
        size_t b = 0, e = raw.size();
        while (b < e && !is_word_char((unsigned char)raw[b]) && raw[b] != '<') ++b;
        // keep a trailing '?' as part of the comparison for HW? but strip for words
        while (e > b && !is_word_char((unsigned char)raw[e - 1]) && raw[e - 1] != '>') --e;
        t.lead = raw.substr(0, b);
        t.orig = raw.substr(b, e - b);
        t.trail = raw.substr(e);
        for (unsigned char c : t.orig) t.word.push_back(char(std::tolower(c)));
        // curly apostrophe is not handled; plain apostrophe is kept.
        if (t.word.empty() && t.orig.empty()) { t.orig = raw; t.lead.clear(); t.trail.clear(); }
        out.push_back(t);
    }
    return out;
}

std::vector<std::string> split_phrase(const char* p) {
    std::vector<std::string> v;
    std::istringstream in(p);
    std::string w;
    while (in >> w) v.push_back(w);
    return v;
}

}  // namespace

std::string english_to_cw(const std::string& typed) {
    std::vector<Tok> toks = tokenize(typed);
    std::vector<std::pair<std::vector<std::string>, std::string>> rules;
    for (const auto& r : kRules) rules.push_back({split_phrase(r.english), r.cw});
    std::stable_sort(rules.begin(), rules.end(),
                     [](const auto& a, const auto& b) { return a.first.size() > b.first.size(); });

    std::string out;
    auto emit = [&](const std::string& piece) {
        if (!out.empty()) out += ' ';
        out += piece;
    };

    for (size_t i = 0; i < toks.size();) {
        const Tok& first = toks[i];
        // Text already in angle brackets (prosigns) is kept.
        const Rule* hit = nullptr;
        size_t hit_len = 0;
        std::string hit_cw;
        for (const auto& [words, cw] : rules) {
            if (i + words.size() > toks.size()) continue;
            bool ok = true;
            for (size_t k = 0; k < words.size() && ok; ++k) {
                const Tok& t = toks[i + k];
                if (t.word != words[k]) ok = false;
                // punctuation inside a phrase ends it
                if (k + 1 < words.size() && !t.trail.empty()) ok = false;
                if (k > 0 && !t.lead.empty()) ok = false;
            }
            if (ok) { hit_len = words.size(); hit_cw = cw; hit = kRules; break; }
        }
        if (hit) {
            const Tok& last = toks[i + hit_len - 1];
            std::string trail = last.trail;
            // "how are you copying?" -> "HW?"; do not double the question mark.
            if (!hit_cw.empty() && !trail.empty() && hit_cw.back() == trail.front()) trail.erase(0, 1);
            // A sentence-ending period is dropped; Morse can send it, but CW
            // practice does not use full stops between sentences.
            if (trail == ".") trail.clear();
            emit(first.lead + hit_cw + trail);
            i += hit_len;
            continue;
        }
        std::string w = upper_ascii(first.orig);
        std::string trail = first.trail;
        if (trail == ".") trail.clear();
        emit(first.lead + w + trail);
        ++i;
    }
    return out;
}

std::string unsendable_chars(const std::string& cw) {
    std::string bad;
    auto u = from_utf8(cw);
    for (size_t i = 0; i < u.size(); ++i) {
        char32_t c = u[i];
        if (c == ' ' || c == '\t' || c == '\n') continue;
        if (c == '<') {
            size_t j = i + 1;
            std::string name;
            while (j < u.size() && u[j] != '>' && name.size() < 3) { name.push_back(char(u[j])); ++j; }
            if (j < u.size() && u[j] == '>' && (name == "SK" || name == "HH")) { i = j; continue; }
        }
        if (!morse_pattern(c)) {
            std::string s = to_utf8(c);
            if (bad.find(s) == std::string::npos) bad += s;
        }
    }
    return bad;
}

SendPrep prepare_send(const std::string& typed, bool literal) {
    SendPrep p;
    p.typed = typed;
    if (literal) {
        std::istringstream in(upper_ascii(typed));
        std::string w;
        while (in >> w) { if (!p.cw.empty()) p.cw += ' '; p.cw += w; }
    } else {
        p.cw = english_to_cw(typed);
    }
    p.english = expand_cw(p.cw);
    p.skipped = unsendable_chars(p.cw);
    return p;
}

std::vector<std::string> send_table_lines() {
    std::vector<std::string> v;
    for (const auto& r : kRules) v.push_back(std::string(r.english) + " -> " + r.cw);
    return v;
}

}  // namespace dcw
