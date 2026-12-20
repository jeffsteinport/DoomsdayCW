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
// Radio auto-detection (Phase 3).
//
// Looks at serial ports (/dev/ttyUSB*, /dev/ttyACM*, /dev/serial/by-id/*),
// tries likely CAT speeds for the candidate models, and asks each radio for
// its frequency with a read-only query. It never sets PTT, never keys, and
// never changes the radio's settings.
#include <string>
#include <vector>

namespace dcw {

struct DetectOptions {
    std::vector<std::string> ports;   ///< empty = find serial ports automatically
    std::vector<int> models;          ///< empty = the built-in list of likely models (FTdx10 first)
    std::vector<int> bauds;           ///< empty = model default, then 38400, 19200, 9600, 4800
};

struct DetectMatch {
    std::string port;
    int model = 0;
    std::string model_name;
    int baud = 0;
    double freq_hz = 0;
    std::string id;        ///< ID the radio reported, if any (e.g. ID0761)
    bool id_confirmed = false;  ///< the reported ID names this model
};

struct DetectResult {
    std::vector<std::string> ports_tried;
    std::vector<DetectMatch> matches;
    int attempts = 0;
    std::string message;  ///< plain-English summary
};

std::vector<std::string> find_serial_ports();
DetectResult detect_radios(const DetectOptions& opt);

}  // namespace dcw
