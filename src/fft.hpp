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
// Small self-contained radix-2 FFT (bundled so there are no external DSP
// dependencies; written for this project, GPLv3 as the rest of the code).
#include <complex>
#include <cstddef>
#include <vector>

namespace dcw {

class Fft {
public:
    /// `n` must be a power of two.
    explicit Fft(size_t n);

    size_t size() const { return n_; }

    /// In-place forward transform (unnormalized).
    void forward(std::vector<std::complex<float>>& x) const;

private:
    size_t n_;
    std::vector<size_t> rev_;
    std::vector<std::complex<float>> twiddle_;  // exp(-2*pi*i*k/n), k < n/2
};

}  // namespace dcw
