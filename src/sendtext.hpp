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

#pragma once
// Keyboard sending for beginners (Phase 3).
//
// The operator types ordinary English. english_to_cw() turns common phrases
// into the usual CW abbreviations with a fixed table ("thanks" -> TNX,
// "my name is" -> NAME, "over" -> K, ...). It is rule based, not a language
// model, so it cannot add call signs, names or places that were not typed.
// Words with no abbreviation are sent as typed, in capitals.
#include <string>
#include <vector>

namespace dcw {

struct SendPrep {
    std::string typed;     ///< exactly what the operator typed
    std::string cw;        ///< text that will be keyed, in CW abbreviations
    std::string english;   ///< cw expanded back to plain English (receive table)
    std::string skipped;   ///< characters that cannot be sent in Morse
};

/// Convert typed English to CW abbreviations.
std::string english_to_cw(const std::string& typed);

/// Prepare a message for sending. If literal is true, the typed text is
/// treated as CW abbreviations already and is only upper-cased.
SendPrep prepare_send(const std::string& typed, bool literal = false);

/// Characters in a CW text that have no Morse code (spaces excluded).
std::string unsendable_chars(const std::string& cw);

/// The conversion table, as "english phrase -> abbreviation" lines, for help.
std::vector<std::string> send_table_lines();

}  // namespace dcw
