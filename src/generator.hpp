// DoomsdayCW - offline CW (Morse) appliance for ham radio.
// Copyright (C) 2026 Jeff Steinport
//
// This program is free software: you can redistribute it and/or modify
// it under the terms of the GNU General Public License as published by
// the Free Software Foundation, either version 3 of the License, or
// (at your option) any later version.
//
// This program is distributed in the hope that it will be useful,
// but WITHOUT ANY WARRANTY; without even the implied warranty of
// MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
// GNU General Public License for more details.
//
// You should have received a copy of the GNU General Public License
// along with this program.  If not, see <https://www.gnu.org/licenses/>.

#pragma once
// Synthetic CW audio generator, used to test the decoder without a radio.
//
// Produces one or more CW signals (each with its own text, speed and tone),
// optionally with QSB (slow fading), additive noise, and simple QRM
// (an interfering carrier and/or random static crashes).
#include <cstdint>
#include <string>
#include <vector>

namespace dcw {

/// A speed change part-way through a signal's message.
struct SpeedChange {
    size_t char_index = 0;  ///< apply from this character of the text (spaces count)
    double wpm = 20.0;
};

struct SignalSpec {
    std::string text = "CQ CQ DE TEST";
    double wpm = 20.0;
    double tone_hz = 600.0;
    double amplitude = 0.5;       ///< peak amplitude, 0..1
    double start_s = 0.5;         ///< silence before this signal starts
    double rise_ms = 5.0;         ///< raised-cosine keying edge time
    double weight = 1.0;          ///< dit length multiplier (1.0 = standard)
    double qsb_depth = 0.0;       ///< 0 = none, 1 = fades fully to zero
    double qsb_period_s = 3.0;    ///< fading cycle length
    double qsb_phase = 0.0;       ///< fading phase in radians
    std::vector<SpeedChange> speed_changes;
};

enum class NoiseType { White, Band };

struct GeneratorOptions {
    int sample_rate = 8000;
    std::vector<SignalSpec> signals;
    double tail_s = 0.5;          ///< silence after the last signal ends

    /// Noise. `snr_db` is the signal to noise ratio (S/N) in a 500 Hz
    /// bandwidth, measured on the first signal while keyed. >= 90 disables.
    double snr_db = 99.0;
    NoiseType noise_type = NoiseType::White;
    double noise_band_lo_hz = 300.0;  ///< for NoiseType::Band
    double noise_band_hi_hz = 2700.0;

    /// QRM: an interfering steady carrier.
    double qrm_carrier_hz = 0.0;      ///< 0 = off
    double qrm_carrier_amp = 0.0;

    /// QRM: random broadband static crashes (e.g. nearby lightning).
    int qrm_crashes_per_min = 0;
    double qrm_crash_amp = 0.5;

    uint64_t seed = 1;
    double peak_limit = 0.95;     ///< whole mix is scaled down if it exceeds this
};

struct GeneratedSignal {
    double start_s;
    double end_s;
    double tone_hz;
    double wpm;
};

struct GeneratedAudio {
    std::vector<float> samples;
    int sample_rate;
    std::vector<GeneratedSignal> signals;  ///< timing of each generated signal
};

GeneratedAudio generate_cw(const GeneratorOptions& opt);

}  // namespace dcw
