// DoomsdayCW - offline CW (Morse) appliance for ham radio.
// Copyright (C) 2026 Jeff Steinport
//
// This program is free software: you can redistribute it and/or modify
// it under the terms of the GNU General Public License as published by
// the Free Software Foundation, either version 3 of the License, or
// (at your option) any later version.
//
// This program is distributed in the hope that it will be useful,
// but WITHOUT ANY WARRANTY; without even the implied warranty of
// MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
// GNU General Public License for more details.
//
// You should have received a copy of the GNU General Public License
// along with this program.  If not, see <https://www.gnu.org/licenses/>.

#include "morse.hpp"

#include <unordered_map>

namespace dcw {

namespace {
struct Entry { char32_t c; const char* pat; };

// Letters, digits and common punctuation. Some prosigns share a pattern with
// punctuation (e.g. <BT> = '=', <KN> = '(', <AR> = '+'); they decode as the
// punctuation character.
const Entry kTable[] = {
    {'A', ".-"},    {'B', "-..."},  {'C', "-.-."},  {'D', "-.."},
    {'E', "."},     {'F', "..-."},  {'G', "--."},   {'H', "...."},
    {'I', ".."},    {'J', ".---"},  {'K', "-.-"},   {'L', ".-.."},
    {'M', "--"},    {'N', "-."},    {'O', "---"},   {'P', ".--."},
    {'Q', "--.-"},  {'R', ".-."},   {'S', "..."},   {'T', "-"},
    {'U', "..-"},   {'V', "...-"},  {'W', ".--"},   {'X', "-..-"},
    {'Y', "-.--"},  {'Z', "--.."},
    {'0', "-----"}, {'1', ".----"}, {'2', "..---"}, {'3', "...--"},
    {'4', "....-"}, {'5', "....."}, {'6', "-...."}, {'7', "--..."},
    {'8', "---.."}, {'9', "----."},
    {'.', ".-.-.-"}, {',', "--..--"}, {'?', "..--.."}, {'\'', ".----."},
    {'!', "-.-.--"}, {'/', "-..-."},  {'(', "-.--."},  {')', "-.--.-"},
    {'&', ".-..."},  {':', "---..."}, {';', "-.-.-."}, {'=', "-...-"},
    {'+', ".-.-."},  {'-', "-....-"}, {'_', "..--.-"}, {'"', ".-..-."},
    {'$', "...-..-"},{'@', ".--.-."},
};

// Prosigns written in text as <SK>, <HH>.
struct Prosign { const char* name; const char* pat; };
const Prosign kProsigns[] = {
    {"SK", "...-.-"}, {"HH", "........"},
};

const std::unordered_map<char32_t, std::string>& encode_map() {
    static const auto m = [] {
        std::unordered_map<char32_t, std::string> r;
        for (const auto& e : kTable) r[e.c] = e.pat;
        return r;
    }();
    return m;
}
const std::unordered_map<std::string, std::string>& decode_map() {
    static const auto m = [] {
        std::unordered_map<std::string, std::string> r;
        for (const auto& e : kTable) r.emplace(e.pat, to_utf8(e.c));
        r.emplace("...-.-", "<SK>");
        r.emplace("........", "<HH>");
        return r;
    }();
    return m;
}
}  // namespace

std::string to_utf8(char32_t c) {
    std::string s;
    if (c < 0x80) {
        s.push_back(static_cast<char>(c));
    } else if (c < 0x800) {
        s.push_back(static_cast<char>(0xC0 | (c >> 6)));
        s.push_back(static_cast<char>(0x80 | (c & 0x3F)));
    } else if (c < 0x10000) {
        s.push_back(static_cast<char>(0xE0 | (c >> 12)));
        s.push_back(static_cast<char>(0x80 | ((c >> 6) & 0x3F)));
        s.push_back(static_cast<char>(0x80 | (c & 0x3F)));
    } else {
        s.push_back(static_cast<char>(0xF0 | (c >> 18)));
        s.push_back(static_cast<char>(0x80 | ((c >> 12) & 0x3F)));
        s.push_back(static_cast<char>(0x80 | ((c >> 6) & 0x3F)));
        s.push_back(static_cast<char>(0x80 | (c & 0x3F)));
    }
    return s;
}

std::u32string from_utf8(std::string_view s) {
    std::u32string out;
    for (size_t i = 0; i < s.size();) {
        unsigned char b = static_cast<unsigned char>(s[i]);
        char32_t cp = 0;
        int n = 0;
        if (b < 0x80) { cp = b; n = 0; }
        else if ((b & 0xE0) == 0xC0) { cp = b & 0x1F; n = 1; }
        else if ((b & 0xF0) == 0xE0) { cp = b & 0x0F; n = 2; }
        else if ((b & 0xF8) == 0xF0) { cp = b & 0x07; n = 3; }
        else { ++i; continue; }
        ++i;
        for (int k = 0; k < n && i < s.size(); ++k, ++i)
            cp = (cp << 6) | (static_cast<unsigned char>(s[i]) & 0x3F);
        out.push_back(cp);
    }
    return out;
}

std::string upper_ascii(std::string_view s) {
    std::string r(s);
    for (auto& ch : r)
        if (ch >= 'a' && ch <= 'z') ch = static_cast<char>(ch - 'a' + 'A');
    return r;
}

const char* morse_pattern(char32_t c) {
    if (c >= 'a' && c <= 'z') c = c - 'a' + 'A';
    const auto& m = encode_map();
    auto it = m.find(c);
    return it == m.end() ? nullptr : it->second.c_str();
}

std::string morse_text(std::string_view pattern) {
    const auto& m = decode_map();
    auto it = m.find(std::string(pattern));
    return it == m.end() ? std::string() : it->second;
}

std::vector<KeyEvent> text_to_keying(std::string_view utf8) {
    std::vector<KeyEvent> ev;
    auto u = from_utf8(upper_ascii(utf8));
    bool pending_char_gap = false;   // a gap is owed before the next character
    bool pending_word_gap = false;

    auto emit_char = [&](std::string_view pat) {
        if (pending_word_gap) ev.push_back({false, 7});
        else if (pending_char_gap) ev.push_back({false, 3});
        pending_word_gap = pending_char_gap = false;
        for (size_t i = 0; i < pat.size(); ++i) {
            if (i) ev.push_back({false, 1});
            ev.push_back({true, pat[i] == '-' ? 3.0 : 1.0});
        }
        pending_char_gap = true;
    };

    for (size_t i = 0; i < u.size(); ++i) {
        char32_t c = u[i];
        if (c == ' ' || c == '\t' || c == '\n') {
            if (!ev.empty()) pending_word_gap = true;
            continue;
        }
        if (c == '<') {
            // Prosign like <SK>
            size_t j = i + 1;
            std::string name;
            while (j < u.size() && u[j] != '>' && name.size() < 3) {
                name.push_back(static_cast<char>(u[j]));
                ++j;
            }
            bool found = false;
            if (j < u.size() && u[j] == '>') {
                for (const auto& p : kProsigns)
                    if (name == p.name) { emit_char(p.pat); found = true; break; }
            }
            if (found) { i = j; continue; }
        }
        const char* pat = morse_pattern(c);
        if (pat) emit_char(pat);
    }
    return ev;
}

}  // namespace dcw
