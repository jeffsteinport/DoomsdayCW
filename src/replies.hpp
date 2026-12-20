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
// Precomposed replies (Phase 3).
//
// After a completed received burst, suggest replies with fixed patterns based
// on the raw decoded CW and the station config. No language model is used, so
// a suggestion cannot contain a call sign, name or place that was not heard
// or configured. If the other station's call sign cannot be read reliably,
// it is left out rather than guessed.
//
// Suggestions only fill in or preview a message. Nothing is keyed by
// choosing one.
#include <string>
#include <vector>

#include "config.hpp"

namespace dcw {

struct ReplySuggestion {
    std::string label;    ///< plain-English label for a beginner
    std::string cw;       ///< CW abbreviations that would be sent
    std::string english;  ///< cw expanded back to plain English
};

struct ReplyPlan {
    std::string situation;    ///< cq | calling_you | exchange | ending | other
    std::string other_call;   ///< the other station's call sign, empty if not read reliably
    std::string summary;      ///< plain-English description of what was heard
    std::vector<ReplySuggestion> replies;
};

ReplyPlan suggest_replies(const std::string& raw_heard, const StationConfig& cfg);

/// True if a token looks like a call sign (letters and at least one digit).
bool looks_like_callsign(const std::string& token);

}  // namespace dcw
