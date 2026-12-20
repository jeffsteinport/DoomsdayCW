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
// Minimal RIFF/WAVE reader and writer (no external libraries).
// Reader supports PCM 8/16/24/32-bit and IEEE float 32-bit, any channel
// count (channels are averaged to mono). Writer produces 16-bit PCM mono.
#include <cstdint>
#include <string>
#include <vector>

namespace dcw {

struct Audio {
    int sample_rate = 0;
    std::vector<float> samples;  // mono, nominally in [-1, 1]
};

/// Read a WAV file. Throws std::runtime_error on failure.
Audio read_wav(const std::string& path);

/// Write mono samples as 16-bit PCM WAV. Samples are clipped to [-1, 1].
void write_wav(const std::string& path, const std::vector<float>& samples, int sample_rate);

}  // namespace dcw
