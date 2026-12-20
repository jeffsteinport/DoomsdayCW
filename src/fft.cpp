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

#include "fft.hpp"

#include <cmath>
#include <stdexcept>

namespace dcw {

Fft::Fft(size_t n) : n_(n) {
    if (n < 2 || (n & (n - 1)) != 0) throw std::invalid_argument("FFT size must be a power of two");
    int bits = 0;
    while ((size_t(1) << bits) < n) ++bits;
    rev_.resize(n);
    for (size_t i = 0; i < n; ++i) {
        size_t r = 0;
        for (int b = 0; b < bits; ++b)
            if (i & (size_t(1) << b)) r |= size_t(1) << (bits - 1 - b);
        rev_[i] = r;
    }
    twiddle_.resize(n / 2);
    for (size_t k = 0; k < n / 2; ++k) {
        double a = -2.0 * M_PI * static_cast<double>(k) / static_cast<double>(n);
        twiddle_[k] = std::complex<float>(static_cast<float>(std::cos(a)), static_cast<float>(std::sin(a)));
    }
}

void Fft::forward(std::vector<std::complex<float>>& x) const {
    if (x.size() != n_) throw std::invalid_argument("FFT input size mismatch");
    for (size_t i = 0; i < n_; ++i)
        if (i < rev_[i]) std::swap(x[i], x[rev_[i]]);
    for (size_t len = 2; len <= n_; len <<= 1) {
        const size_t half = len >> 1;
        const size_t step = n_ / len;
        for (size_t i = 0; i < n_; i += len) {
            for (size_t j = 0; j < half; ++j) {
                std::complex<float> u = x[i + j];
                std::complex<float> v = x[i + j + half] * twiddle_[j * step];
                x[i + j] = u + v;
                x[i + j + half] = u - v;
            }
        }
    }
}

}  // namespace dcw
