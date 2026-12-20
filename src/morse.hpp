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

#pragma once
// Morse code tables and helpers: text -> on/off keying events, and
// dot/dash patterns -> characters.
#include <string>
#include <string_view>
#include <vector>

namespace dcw {

/// One keying element: the transmitter is keyed (on) or unkeyed (off) for
/// `units` dit-lengths.
struct KeyEvent {
    bool on;
    double units;
};

/// Look up the pattern for a character, e.g. 'A' -> ".-". Returns nullptr if
/// the character has no Morse representation. Lower case is accepted.
const char* morse_pattern(char32_t c);

/// Look up the text for a pattern, e.g. ".-" -> "A", "...-.-" -> "<SK>".
/// Returns an empty string if unknown.
std::string morse_text(std::string_view pattern);

/// Convert text to a keying timeline. Unknown characters are skipped.
/// Standard spacing: dit=1, dah=3, intra-character gap=1, inter-character
/// gap=3, word gap=7 (all in dit units).
std::vector<KeyEvent> text_to_keying(std::string_view utf8);

/// UTF-8 helpers.
std::string to_utf8(char32_t c);
std::u32string from_utf8(std::string_view s);

/// Upper-case ASCII letters (leaves other bytes alone).
std::string upper_ascii(std::string_view s);

}  // namespace dcw
