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
// Transmit permission (Phase 3).
//
// Nothing in DoomsdayCW keys a radio or switches it to transmit unless the
// operator has explicitly enabled sending, on the command line with
// --enable-tx. The gate starts locked. Turning CAT PTT on and driving the
// DTR/RTS keyer both check it. Turning PTT off and releasing the key are
// always allowed. A hard TX lockout (for unattended relay) is planned for
// Phase 4; this gate is the Phase 3 safeguard.
#include <string>

namespace dcw {

class TxGate {
public:
    TxGate() = default;
    explicit TxGate(bool enabled) : enabled_(enabled) {}

    bool enabled() const { return enabled_; }
    /// Explicit operator action, e.g. the --enable-tx option.
    void enable() { enabled_ = true; }
    void disable() { enabled_ = false; }

    /// Empty if transmitting is allowed, otherwise the reason it is refused.
    std::string refusal(const char* what) const;

private:
    bool enabled_ = false;
};

}  // namespace dcw
