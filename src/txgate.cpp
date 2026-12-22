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

#include "txgate.hpp"

namespace dcw {

std::string TxGate::refusal(const char* what) const {
    if (lockout()) return std::string(what) + " refused: the transmit lockout is on";
    if (enabled()) return {};
    return std::string(what) + " refused: sending is not enabled (turn sending on from the web page, or start with --enable-tx)";
}

}  // namespace dcw
