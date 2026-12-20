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
// Saved station identification state (shared by dcw-station and dcw-rig).
//
// The 10-minute identification timer is saved in a small file next to the
// station config, so it survives a restart of dcw-station and is shared with
// "dcw-rig send". The file records the call sign it belongs to, whether a
// contact is in progress, and the wall-clock time of the reference point
// (the last identification, or the first send of the contact).
#include <cstdint>
#include <string>

namespace dcw {

struct SavedIdState {
    bool valid = false;       ///< a usable state was read
    std::string callsign;
    bool in_contact = false;
    int64_t ref_utc_ms = 0;   ///< wall-clock reference time
};

/// Path of the state file for a config file path: "<config>.id-state".
std::string id_state_path(const std::string& config_path);

/// Read the saved state. valid is false if missing, unreadable, or saved for
/// a different call sign.
SavedIdState load_id_state(const std::string& path, const std::string& callsign);

/// Save the state (atomic replace). Does nothing harmful on failure.
bool save_id_state(const std::string& path, const std::string& callsign, bool in_contact, int64_t ref_utc_ms);

}  // namespace dcw
