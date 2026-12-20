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
// Station configuration (Phase 3): the operator's call sign, name, location
// and default sending speed.
//
// File: $XDG_CONFIG_HOME/doomsdaycw/config, or ~/.config/doomsdaycw/config.
// Format, one setting per line:
//   callsign = W1AW
//   name = Bob
//   qth = Boston
//   wpm = 18
//   timezone = America/Detroit
// Lines starting with # are comments.
#include <string>
#include <utility>
#include <vector>

namespace dcw {

struct StationConfig {
    std::string callsign;   ///< upper case, empty if not set
    std::string name;       ///< upper case, empty if not set
    std::string qth;        ///< upper case, empty if not set
    double wpm = 20;        ///< default sending speed
    std::string timezone;   ///< IANA zone such as America/Detroit; empty = system local time
    std::string rig_model;  ///< Hamlib model number or name, empty if no radio configured
    std::string rig_device; ///< CAT serial port
    int rig_baud = 0;       ///< CAT serial speed, 0 = model default
    std::string key_device; ///< serial port whose DTR/RTS keys the radio, empty if none
    std::string key_line = "dtr";  ///< dtr or rts
    bool invert_key = false;       ///< key when the line is low
    bool tx_lockout = false;       ///< hard transmit lockout (Phase 4)
    std::string path;       ///< file that was read, empty if none
    bool loaded = false;
    std::vector<std::string> warnings;
};

/// Default config path.
std::string default_config_path();

/// Load the config. A missing file is not an error: defaults are returned.
StationConfig load_config(const std::string& path);

/// Save or update settings in the config file, keeping other lines and
/// comments. Creates the directory and file if needed. Keys are written as
/// given; an existing line with the same key (case-insensitive) is replaced.
bool save_config_values(const std::string& path, const std::vector<std::pair<std::string, std::string>>& kv,
                        std::string& err);

}  // namespace dcw
