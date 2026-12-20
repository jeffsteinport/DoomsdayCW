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
// Station identification helper (Phase 3 groundwork).
//
// In the US a station identifies with its call sign at the end of a contact
// and at least every 10 minutes during one (47 CFR 97.119). The call sign is
// not needed on every message.
//
// This helper decides, from the configured call sign and the message being
// sent, whether an identification ("DE <callsign>") should be added, and adds
// it. It never transmits: it only prepares text for the send path. Automatic
// timed identification is not done in Phase 3.
#include <string>

namespace dcw {

struct IdPlan {
    std::string cw;        ///< message to send, with identification added if needed
    bool id_added = false;
    std::string note;      ///< plain-English explanation, may be empty
};

/// ends_contact: the message ends the contact (contains SK, <SK> or CL).
/// id_due: an identification is due for another reason (for example 10
/// minutes have passed since the last one).
IdPlan plan_identification(const std::string& cw, const std::string& callsign, bool ends_contact,
                           bool id_due);

/// True if the CW text contains an end-of-contact prosign or word.
bool ends_contact(const std::string& cw);

/// True if the CW text already identifies with this call sign ("DE CALL").
bool contains_id(const std::string& cw, const std::string& callsign);

}  // namespace dcw
