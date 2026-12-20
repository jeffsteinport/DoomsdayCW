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

#include "generator.hpp"

#include "fft.hpp"
#include "morse.hpp"

#include <algorithm>
#include <cmath>
#include <complex>
#include <random>
#include <stdexcept>

namespace dcw {

namespace {

// Render one signal's keyed tone into `out` (added), returning [start,end] seconds.
GeneratedSignal render_signal(const SignalSpec& s, int rate, std::vector<float>& out) {
    // Build the list of (on, units, dit_seconds) segments, honouring speed changes.
    struct Seg { bool on; double units; double dit; };
    std::vector<Seg> segs;

    const std::u32string chars = from_utf8(s.text);
    // Split text into character pieces so speed changes can be applied at a
    // character boundary. We generate keying per piece and join with gaps.
    size_t change_idx = 0;
    auto changes = s.speed_changes;
    std::sort(changes.begin(), changes.end(), [](auto& a, auto& b) { return a.char_index < b.char_index; });
    double wpm = s.wpm;
    // pending gap units between pieces
    // Simpler: walk characters, tracking gaps.
    bool have_any = false;
    bool word_gap = false;
    std::string piece;  // accumulated plain char or prosign
    (void)piece;

    auto add_pattern = [&](const std::string& pat, double dit) {
        if (have_any) segs.push_back({false, word_gap ? 7.0 : 3.0, dit});
        for (size_t i = 0; i < pat.size(); ++i) {
            if (i) segs.push_back({false, 1.0, dit});
            segs.push_back({true, pat[i] == '-' ? 3.0 : 1.0, dit});
        }
        have_any = true;
        word_gap = false;
    };

    const std::u32string up = from_utf8(upper_ascii(s.text));
    for (size_t i = 0; i < up.size(); ++i) {
        while (change_idx < changes.size() && changes[change_idx].char_index <= i) {
            wpm = changes[change_idx].wpm;
            ++change_idx;
        }
        const double dit = 1.2 / wpm;
        char32_t c = up[i];
        if (c == ' ' || c == '\t' || c == '\n') { if (have_any) word_gap = true; continue; }
        if (c == '<') {
            size_t j = i + 1;
            std::string name;
            while (j < up.size() && up[j] != '>' && name.size() < 3) { name.push_back(char(up[j])); ++j; }
            std::string pat;
            if (j < up.size() && up[j] == '>') {
                if (name == "SK") pat = "...-.-";
                if (name == "HH") pat = "........";
            }
            if (!pat.empty()) { add_pattern(pat, dit); i = j; continue; }
        }
        const char* pat = morse_pattern(c);
        if (pat) add_pattern(pat, dit);
    }
    (void)chars;

    // Total length
    double total = 0;
    for (auto& g : segs) total += g.units * g.dit * (g.on ? s.weight : 1.0);
    // Note: weighting changes element lengths; keep it simple by scaling on-times
    // and leaving gaps, which is how "weight" controls behave approximately.

    const double start = s.start_s;
    const size_t needed = static_cast<size_t>((start + total + 0.1) * rate) + 1;
    if (out.size() < needed) out.resize(needed, 0.0f);

    double t = start;  // seconds
    const double rise = std::max(0.0005, s.rise_ms / 1000.0);
    for (auto& g : segs) {
        double dur = g.units * g.dit * (g.on ? s.weight : 1.0);
        if (g.on) {
            size_t i0 = static_cast<size_t>(std::lround(t * rate));
            size_t i1 = static_cast<size_t>(std::lround((t + dur) * rate));
            const double edge = std::min(rise, dur / 2);
            for (size_t i = i0; i < i1 && i < out.size(); ++i) {
                double ts = static_cast<double>(i) / rate;
                double rel = ts - t;
                double env = 1.0;
                if (rel < edge) env = 0.5 - 0.5 * std::cos(M_PI * rel / edge);
                else if (dur - rel < edge) env = 0.5 - 0.5 * std::cos(M_PI * (dur - rel) / edge);
                if (s.qsb_depth > 0) {
                    double fade = 1.0 - s.qsb_depth * 0.5 *
                                  (1.0 + std::sin(2 * M_PI * ts / s.qsb_period_s + s.qsb_phase));
                    env *= std::max(0.0, fade);
                }
                double ph = 2 * M_PI * s.tone_hz * ts;
                out[i] += static_cast<float>(s.amplitude * env * std::sin(ph));
            }
        }
        t += dur;
    }
    return {start, start + total, s.tone_hz, s.wpm};
}

}  // namespace

GeneratedAudio generate_cw(const GeneratorOptions& opt) {
    if (opt.sample_rate < 4000) throw std::invalid_argument("sample rate too low");
    if (opt.signals.empty()) throw std::invalid_argument("no signals to generate");
    GeneratedAudio g;
    g.sample_rate = opt.sample_rate;
    std::vector<float>& out = g.samples;

    for (const auto& s : opt.signals) {
        if (s.wpm <= 0) throw std::invalid_argument("WPM must be positive");
        g.signals.push_back(render_signal(s, opt.sample_rate, out));
    }
    double end = 0;
    for (auto& s : g.signals) end = std::max(end, s.end_s);
    out.resize(std::max(out.size(), static_cast<size_t>((end + opt.tail_s) * opt.sample_rate)), 0.0f);

    std::mt19937_64 rng(opt.seed);

    // Measure first signal keyed power and its duty cycle, for noise scaling.
    const auto& s0 = g.signals.front();
    size_t a = static_cast<size_t>(s0.start_s * opt.sample_rate);
    size_t b = std::min(out.size(), static_cast<size_t>(s0.end_s * opt.sample_rate));
    double p_sig = 0;
    size_t keyed = 0, span = 0;
    double amp0 = opt.signals.front().amplitude;
    for (size_t i = a; i < b; ++i) {
        ++span;
        if (std::fabs(out[i]) > 0.05 * amp0) { p_sig += double(out[i]) * out[i]; ++keyed; }
    }
    p_sig = keyed ? p_sig / keyed : amp0 * amp0 / 2;
    (void)span;

    if (opt.snr_db < 90.0) {
        // Generate noise, optionally band-limited by FFT filtering in blocks.
        std::normal_distribution<double> nd(0.0, 1.0);
        std::vector<float> noise(out.size());
        for (auto& v : noise) v = static_cast<float>(nd(rng));
        double bw_frac = 1.0;  // fraction of Nyquist band the noise occupies
        if (opt.noise_type == NoiseType::Band) {
            const size_t N = 1024;
            Fft fft(N);
            double lo = opt.noise_band_lo_hz, hi = std::min(opt.noise_band_hi_hz, opt.sample_rate / 2.0);
            for (size_t off = 0; off + N <= noise.size(); off += N) {
                std::vector<std::complex<float>> x(N);
                for (size_t i = 0; i < N; ++i) x[i] = noise[off + i];
                fft.forward(x);
                for (size_t k = 0; k <= N / 2; ++k) {
                    double f = double(k) * opt.sample_rate / N;
                    if (f < lo || f > hi) {
                        x[k] = 0;
                        if (k) x[N - k] = 0;
                    }
                }
                // inverse via conjugate trick
                for (auto& v : x) v = std::conj(v);
                fft.forward(x);
                for (size_t i = 0; i < N; ++i) noise[off + i] = std::conj(x[i]).real() / float(N);
            }
            bw_frac = (hi - lo) / (opt.sample_rate / 2.0);
        }
        double pn = 0;
        for (float v : noise) pn += double(v) * v;
        pn /= std::max<size_t>(1, noise.size());
        // Noise power in 500 Hz = pn * 500 / (occupied bandwidth)
        double occupied = bw_frac * opt.sample_rate / 2.0;
        double pn500 = pn * std::min(1.0, 500.0 / occupied);
        // SNR = S / N500  =>  N500 = S / 10^(snr/10)
        double ratio = std::pow(10.0, opt.snr_db / 10.0);
        double want = p_sig / std::max(1e-9, ratio);
        double scale = pn500 > 0 ? std::sqrt(want / pn500) : 0;
        for (size_t i = 0; i < out.size(); ++i) out[i] += static_cast<float>(noise[i] * scale);
    }

    if (opt.qrm_carrier_hz > 0 && opt.qrm_carrier_amp > 0) {
        for (size_t i = 0; i < out.size(); ++i) {
            double ts = double(i) / opt.sample_rate;
            out[i] += static_cast<float>(opt.qrm_carrier_amp * std::sin(2 * M_PI * opt.qrm_carrier_hz * ts));
        }
    }

    if (opt.qrm_crashes_per_min > 0) {
        double dur_min = double(out.size()) / opt.sample_rate / 60.0;
        std::poisson_distribution<int> pd(std::max(1e-9, opt.qrm_crashes_per_min * dur_min));
        int n = pd(rng);
        std::uniform_real_distribution<double> ud(0.0, 1.0);
        std::normal_distribution<double> nd(0.0, 1.0);
        for (int k = 0; k < n; ++k) {
            size_t at = static_cast<size_t>(ud(rng) * out.size());
            double tau = (0.005 + 0.03 * ud(rng)) * opt.sample_rate;  // decay 5-35 ms
            for (size_t i = at; i < out.size(); ++i) {
                double e = std::exp(-double(i - at) / tau);
                if (e < 0.01) break;
                out[i] += static_cast<float>(opt.qrm_crash_amp * e * nd(rng));
            }
        }
    }

    float peak = 0;
    for (float v : out) peak = std::max(peak, std::fabs(v));
    if (peak > opt.peak_limit) {
        float k = static_cast<float>(opt.peak_limit / peak);
        for (auto& v : out) v *= k;
    }
    return g;
}

}  // namespace dcw
