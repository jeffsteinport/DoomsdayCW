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
#include <atomic>
#include <string>

namespace dcw {

class TxGate {
public:
    TxGate() = default;
    explicit TxGate(bool enabled) : enabled_(enabled) {}

    /// True if the operator allowed sending with --enable-tx (regardless of the lockout).
    bool enabled() const { return enabled_; }
    /// True if sending may happen now: allowed by --enable-tx and not locked out.
    bool allowed() const { return enabled_ && !lockout_.load(); }
    /// Explicit operator action, e.g. the --enable-tx option.
    void enable() { enabled_ = true; }
    void disable() { enabled_ = false; }

    /// Empty if transmitting is allowed, otherwise the reason it is refused.
    std::string refusal(const char* what) const;

    /// Hard transmit lockout (Phase 4). While set, nothing may transmit even
    /// if --enable-tx was given. Can be changed while the program runs.
    void set_lockout(bool on) { lockout_ = on; }
    bool lockout() const { return lockout_.load(); }

private:
    bool enabled_ = false;
    std::atomic<bool> lockout_{false};
};

}  // namespace dcw
