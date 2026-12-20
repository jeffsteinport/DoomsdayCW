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
// Time zone handling for log and UI timestamps (Phase 3).
#include <cstdint>
#include <string>

namespace dcw {

/// Choose the zone used for "local" times. An IANA name such as
/// America/Detroit, or a POSIX TZ string. Empty means the system local time.
/// Returns false (and keeps the previous zone) if the name is not a known zone.
bool set_display_timezone(const std::string& zone, std::string& err);

/// Name of the zone used for local times.
std::string display_timezone();

/// "YYYY-MM-DD HH:MM:SS" in the display zone, with its abbreviation, e.g.
/// "2026-12-19 17:05:03 EST".
std::string zone_time_string(int64_t utc_ms);

/// "YYYY-MM-DD HH:MM:SS UTC".
std::string utc_time_string(int64_t utc_ms);

}  // namespace dcw
