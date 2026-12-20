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
// Simulated ham band for testing without a radio.
//
// A few CW stations sit on fixed radio frequencies. The audio is what a
// receiver would hear at the current dial frequency: only stations inside
// the listen slice (about 0 to 3000 Hz of audio) appear. Changing the dial
// moves those tones, as a real radio would.
#include "rftune.hpp"

#include <cstdint>
#include <string>
#include <vector>

namespace dcw {

struct BandSimStation {
    double rf_hz = 0;
    std::string text;
    double wpm = 20;
    double amplitude = 0.35;
};

class BandSim {
public:
    explicit BandSim(int sample_rate = 8000);

    void set_radio(double dial_hz, const std::string& mode, double pitch_hz);
    double dial_hz() const { return dial_hz_; }
    std::string mode() const { return mode_; }
    double pitch_hz() const { return pitch_hz_; }

    const std::vector<BandSimStation>& stations() const { return stations_; }

    /// Fill `n` mono samples of receive audio for the current dial.
    void fill(float* out, size_t n);

    int sample_rate() const { return rate_; }

private:
    struct Keyer {
        std::vector<char> on;  // 1 = keyed, sampled per dit-scale hop of 1 ms
        size_t pos = 0;
        double amp = 0.3;
        double rf_hz = 0;
        double phase = 0;
    };

    int rate_;
    double dial_hz_ = 14060000;
    std::string mode_ = "CW";
    double pitch_hz_ = kDefaultCwPitchHz;
    std::vector<BandSimStation> stations_;
    std::vector<Keyer> keyers_;
    uint64_t noise_ = 1;
    int sample_in_ms_ = 0;
};

/// Default 20 m CW practice stations used by --sim-band.
std::vector<BandSimStation> default_sim_band_stations();

}  // namespace dcw
