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
#include <utility>
// Hamlib CAT radio control (Phase 3): read and set frequency, mode and PTT.
//
// Turning PTT on is transmitting, so it needs an enabled TxGate. Turning PTT
// off is always allowed. Reading never transmits.
#include <string>
#include <vector>

#include "txgate.hpp"

namespace dcw {

struct CatOptions {
    int model = 1;             ///< Hamlib model number (1 = dummy, 1042 = Yaesu FTdx10)
    std::string device;        ///< serial device, e.g. /dev/ttyUSB0; empty = backend default
    int baud = 0;              ///< 0 = backend default
    bool short_wait = false;   ///< detection: give up quickly when nothing answers
};

struct CatResult {
    bool ok = false;
    std::string error;
};

class CatRig {
public:
    CatRig();
    ~CatRig();
    CatRig(const CatRig&) = delete;
    CatRig& operator=(const CatRig&) = delete;

    /// True if this build includes Hamlib.
    static bool compiled_in();

    bool open(const CatOptions& opt, std::string& err);
    void close();
    bool is_open() const;
    /// Shorten how long Hamlib waits for a reply (used while probing optional
    /// controls, so an unanswered query does not stall the status page).
    /// Returns the previous setting as {timeout_ms, retry}; pass it back to restore.
    std::pair<int, int> set_reply_wait(int timeout_ms, int retry);
    /// Hamlib's rig_get_info string (for many radios this includes the model
    /// ID the radio reports). Empty if the radio or backend gives none.
    std::string get_info();

    std::string model_name() const;

    CatResult get_freq(double& hz);
    CatResult set_freq(double hz);
    /// Mode name as Hamlib spells it (CW, CWR, USB, LSB, ...) and passband in Hz.
    CatResult get_mode(std::string& mode, long& passband_hz);
    /// Passband 0 or negative selects the radio's normal passband for the mode.
    CatResult set_mode(const std::string& mode, long passband_hz = 0);
    CatResult get_ptt(bool& on);
    /// on=true is refused unless the gate is enabled. on=false is always sent.
    CatResult set_ptt(bool on, const TxGate& gate);

    /// Receive controls. kind: "level" (AF, RF, CWPITCH, IF, AGC) or "func" (NB, NR, ANF).
    /// Levels are returned as numbers (float levels 0..1, others as integers).
    CatResult get_control(const std::string& name, double& value);
    CatResult set_control(const std::string& name, double value);
    /// Names of the receive controls this rig supports.
    std::vector<std::string> supported_controls();

private:
    struct Impl;
    Impl* impl_;
};

/// Hamlib model number for a name ("dummy", "ftdx10", "FTDX-10") or a number.
/// Returns -1 if unknown.
int cat_model_from_string(const std::string& s);

struct CatModelInfo {
    int model = 0;
    std::string mfg;
    std::string name;
};
std::vector<CatModelInfo> cat_models();

/// Known models useful for the help text: "number  manufacturer  model".
std::vector<std::string> cat_model_list();

}  // namespace dcw
