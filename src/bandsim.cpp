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

#include "bandsim.hpp"

#include "morse.hpp"

#include <algorithm>
#include <cmath>

namespace dcw {

namespace {
std::vector<char> keying_ms(const std::string& text, double wpm) {
    std::vector<char> on;
    auto ev = text_to_keying(text);
    double dit_ms = 1200.0 / std::clamp(wpm, 5.0, 50.0);
    for (const auto& e : ev) {
        int n = std::max(1, int(std::lround(e.units * dit_ms)));
        on.insert(on.end(), size_t(n), e.on ? 1 : 0);
    }
    // Short pause after each message so a look-around is less likely to
    // land in a long silence, while still leaving a gap the decoder can close.
    on.insert(on.end(), 1800, 0);
    if (on.empty()) on.push_back(0);
    return on;
}

float next_noise(uint64_t& s) {
    s = s * 6364136223846793005ULL + 1;
    uint32_t x = uint32_t(s >> 33);
    return (float(x) / 2147483648.0f) - 1.0f;
}
}  // namespace

std::vector<BandSimStation> default_sim_band_stations() {
    return {
        {14025000, "CQ CQ DE W1AW W1AW K", 18, 0.38},
        {14040000, "TEST TEST DE K2ABC K2ABC", 22, 0.32},
        {14060000, "CQ CQ DE N0CALL N0CALL K", 16, 0.40},
        {14062500, "QRZ DE G4XYZ G4XYZ K", 20, 0.28},
    };
}

BandSim::BandSim(int sample_rate) : rate_(sample_rate > 0 ? sample_rate : 8000) {
    stations_ = default_sim_band_stations();
    for (const auto& s : stations_) {
        Keyer k;
        k.on = keying_ms(s.text, s.wpm);
        k.amp = s.amplitude;
        k.rf_hz = s.rf_hz;
        k.pos = size_t((uint64_t(s.rf_hz) / 1000) % std::max<size_t>(1, k.on.size()));
        keyers_.push_back(std::move(k));
    }
}

void BandSim::set_radio(double dial_hz, const std::string& mode, double pitch_hz) {
    if (dial_hz > 0) dial_hz_ = dial_hz;
    if (!mode.empty()) mode_ = mode;
    if (pitch_hz >= 300.0 && pitch_hz <= 1200.0) pitch_hz_ = pitch_hz;
}

void BandSim::fill(float* out, size_t n) {
    const int samples_per_ms = std::max(1, rate_ / 1000);
    for (size_t i = 0; i < n; ++i) {
        float mix = 0.04f * next_noise(noise_);
        for (auto& k : keyers_) {
            double audio = rf_to_audio_hz(dial_hz_, mode_, pitch_hz_, k.rf_hz);
            if (audio < 200.0 || audio > kListenAudioMaxHz) {
                k.phase += 0;  // station is outside the listen slice
            } else if (!k.on.empty() && k.on[k.pos]) {
                mix += float(k.amp * std::sin(k.phase));
            }
            double tone = (audio >= 200.0 && audio <= kListenAudioMaxHz) ? audio : pitch_hz_;
            k.phase += 2.0 * M_PI * tone / rate_;
            if (k.phase > 2.0 * M_PI) k.phase -= 2.0 * M_PI;
        }
        out[i] = std::clamp(mix, -0.95f, 0.95f);
        if (++sample_in_ms_ >= samples_per_ms) {
            sample_in_ms_ = 0;
            for (auto& k : keyers_) {
                if (!k.on.empty()) k.pos = (k.pos + 1) % k.on.size();
            }
        }
    }
}

}  // namespace dcw
