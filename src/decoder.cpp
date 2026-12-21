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

#include "decoder.hpp"

#include "fft.hpp"
#include "morse.hpp"

#include <algorithm>
#include <cmath>
#include <complex>
#include <cstdio>
#include <cstdlib>

namespace dcw {

namespace {

constexpr bool kDebug = false;  // set DCW_DEBUG=1 in env for traces

bool debug_on() {
    static int v = std::getenv("DCW_DEBUG") ? 1 : 0;
    return kDebug || v;
}

template <typename T>
T percentile(std::vector<T> v, double p) {
    if (v.empty()) return T(0);
    size_t k = std::min(v.size() - 1, static_cast<size_t>(p * (v.size() - 1) + 0.5));
    std::nth_element(v.begin(), v.begin() + k, v.end());
    return v[k];
}

double median(std::vector<double> v) { return percentile(std::move(v), 0.5); }

double db10(double x) { return 10.0 * std::log10(std::max(x, 1e-20)); }

// ---------------------------------------------------------------------------
// Spectrogram: power per frame and bin.
// ---------------------------------------------------------------------------
struct Spectrogram {
    size_t nfft = 0;
    size_t hop = 0;
    size_t frames = 0;
    size_t bins = 0;      // nfft/2 + 1
    int rate = 0;
    double bin_hz = 0;
    double frame_s = 0;   // hop duration
    std::vector<float> power;  // [frame * bins + bin]

    float at(size_t f, size_t b) const { return power[f * bins + b]; }
};

Spectrogram make_spectrogram(const std::vector<float>& x, int rate) {
    Spectrogram s;
    s.rate = rate;
    // ~21 ms window: short enough for 40+ WPM elements (dit = 30 ms at 40 WPM),
    // long enough for ~47 Hz resolution.
    size_t win = 1;
    while (win < static_cast<size_t>(0.0213 * rate)) win <<= 1;
    s.nfft = win * 2;  // 2x zero padding for smoother frequency estimates
    s.hop = std::max<size_t>(1, static_cast<size_t>(std::lround(0.0025 * rate)));
    s.bins = s.nfft / 2 + 1;
    s.bin_hz = double(rate) / s.nfft;
    s.frame_s = double(s.hop) / rate;

    std::vector<float> window(win);
    double wsum = 0;
    for (size_t i = 0; i < win; ++i) {
        window[i] = static_cast<float>(0.5 - 0.5 * std::cos(2 * M_PI * i / win));  // Hann
        wsum += window[i];
    }
    s.frames = x.size() >= win ? (x.size() - win) / s.hop + 1 : 0;
    s.power.assign(s.frames * s.bins, 0.0f);
    Fft fft(s.nfft);
    std::vector<std::complex<float>> buf(s.nfft);
    for (size_t f = 0; f < s.frames; ++f) {
        std::fill(buf.begin(), buf.end(), std::complex<float>(0, 0));
        for (size_t i = 0; i < win; ++i) buf[i] = x[f * s.hop + i] * window[i];
        fft.forward(buf);
        for (size_t b = 0; b < s.bins; ++b) {
            double m = std::abs(buf[b]) * 2.0 / wsum;
            s.power[f * s.bins + b] = static_cast<float>(m * m);
        }
    }
    return s;
}

// ---------------------------------------------------------------------------
// Channel detection
// ---------------------------------------------------------------------------
struct ChannelGuess {
    double freq;
    double activity_db;
};

// For each bin, "activity" = P80 - P20 of its power over time (dB). A keyed
// tone is loud part of the time and quiet otherwise, so it scores high; a
// steady carrier or steady noise scores low.
std::vector<double> bin_activity(const Spectrogram& s, size_t b0, size_t b1) {
    std::vector<double> act(b1 - b0 + 1, 0.0);
    std::vector<float> col(s.frames);
    // Reference level for the whole passband. Bins outside a receiver's filter
    // passband can be almost silent, and their random fluctuations would
    // otherwise look like huge on/off activity. Treat anything far below the
    // passband's typical level as that floor.
    std::vector<float> all;
    all.reserve(s.frames * (b1 - b0 + 1));
    for (size_t b = b0; b <= b1; ++b)
        for (size_t f = 0; f < s.frames; ++f) all.push_back(s.at(f, b));
    const double ref = percentile(all, 0.5) * 1e-3;  // 30 dB below median
    for (size_t b = b0; b <= b1; ++b) {
        for (size_t f = 0; f < s.frames; ++f) col[f] = s.at(f, b);
        double hi = std::max<double>(percentile(col, 0.80), ref);
        double lo = std::max<double>(percentile(col, 0.20), ref);
        act[b - b0] = db10(hi) - db10(lo);
    }
    return act;
}

// Activity inside sliding windows. A station that only sends for part of a
// long recording can have a low whole-file P80-P20, because the quiet stretch
// fills the 80th percentile. The strongest window still sees the keying.
std::vector<double> bin_activity_windowed(const Spectrogram& s, size_t b0, size_t b1) {
    std::vector<double> best(b1 - b0 + 1, 0.0);
    const size_t W = std::max<size_t>(40, static_cast<size_t>(8.0 / s.frame_s));
    if (s.frames < W + 8) return best;
    const size_t hop = std::max<size_t>(1, W / 4);
    std::vector<float> col;
    col.reserve(W);
    for (size_t start = 0;;) {
        for (size_t b = b0; b <= b1; ++b) {
            col.resize(W);
            for (size_t i = 0; i < W; ++i) col[i] = s.at(start + i, b);
            double hi = percentile(col, 0.80);
            double lo = std::max<double>(percentile(col, 0.20), hi * 1e-4);
            best[b - b0] = std::max(best[b - b0], db10(hi) - db10(lo));
        }
        if (start + W >= s.frames) break;
        size_t next = start + hop;
        if (next + W > s.frames) next = s.frames - W;
        if (next <= start) break;
        start = next;
    }
    return best;
}

// Whole-file on/off contrast of one bin. A steady carrier stays loud, so this
// stays small even when the combined detection score is high.
double bin_contrast(const Spectrogram& s, double freq) {
    int b = static_cast<int>(std::lround(freq / s.bin_hz));
    b = std::clamp(b, 1, int(s.bins) - 2);
    std::vector<float> col(s.frames);
    for (size_t f = 0; f < s.frames; ++f) col[f] = s.at(f, size_t(b));
    double hi = percentile(col, 0.85);
    double lo = std::max<double>(percentile(col, 0.20), hi * 1e-4);
    return db10(hi) - db10(lo);
}

std::vector<ChannelGuess> find_channels(const Spectrogram& s, const DecoderOptions& opt) {
    size_t b0 = std::max<size_t>(1, static_cast<size_t>(opt.min_freq_hz / s.bin_hz));
    size_t b1 = std::min(s.bins - 2, static_cast<size_t>(opt.max_freq_hz / s.bin_hz));
    if (b1 <= b0 + 2 || s.frames < 20) return {};
    auto act = bin_activity(s, b0, b1);

    // Smooth over ~2 bins.
    std::vector<double> sm(act.size());
    for (size_t i = 0; i < act.size(); ++i) {
        double sum = 0; int n = 0;
        for (int d = -1; d <= 1; ++d) {
            long j = long(i) + d;
            if (j >= 0 && j < long(act.size())) { sum += act[j]; ++n; }
        }
        sm[i] = sum / n;
    }
    // Second detection score: how far a bin's typical (median) level stands
    // above the surrounding spectrum. Band-limited noise can make the on/off
    // activity of empty bins look large, but a keyed tone still raises the
    // median level of its own bin well above its neighbours ~150-400 Hz away.
    std::vector<double> lvl(b1 - b0 + 1, 0.0);
    {
        std::vector<float> col(s.frames);
        for (size_t b = b0; b <= b1; ++b) {
            for (size_t f = 0; f < s.frames; ++f) col[f] = s.at(f, b);
            lvl[b - b0] = db10(percentile(col, 0.5));
        }
    }
    std::vector<double> prom(lvl.size(), 0.0);
    {
        const int near = std::max(2, static_cast<int>(std::lround(150.0 / s.bin_hz)));
        const int far = std::max(near + 1, static_cast<int>(std::lround(400.0 / s.bin_hz)));
        for (size_t i = 0; i < lvl.size(); ++i) {
            std::vector<double> around;
            for (int d = -far; d <= far; ++d) {
                if (std::abs(d) < near) continue;
                long j = long(i) + d;
                if (j >= 0 && j < long(lvl.size())) around.push_back(lvl[j]);
            }
            prom[i] = around.empty() ? 0.0 : lvl[i] - median(around);
        }
    }
    // Combined score: the stronger of the two indicators, each measured
    // relative to its own floor across the search range.
    double act_floor = median(sm);
    double prom_floor = median(prom);
    std::vector<double> comb(sm.size());
    for (size_t i = 0; i < sm.size(); ++i)
        comb[i] = std::max(sm[i] - act_floor, prom[i] - prom_floor);
    sm.swap(comb);

    double floor_db = median(sm);
    if (debug_on()) { auto a2 = sm; std::sort(a2.begin(), a2.end()); std::fprintf(stderr, "detect max %.1f p99 %.1f\n", a2.back(), percentile(sm, 0.99)); }
    double thresh = floor_db + opt.detect_threshold_db;
    if (debug_on()) std::fprintf(stderr, "detect: floor %.1f dB thresh %.1f dB\n", floor_db, thresh);

    std::vector<ChannelGuess> peaks;
    for (size_t i = 1; i + 1 < sm.size(); ++i) {
        if (sm[i] >= thresh && sm[i] >= sm[i - 1] && sm[i] > sm[i + 1]) {
            // Parabolic interpolation for the frequency.
            double y0 = sm[i - 1], y1 = sm[i], y2 = sm[i + 1];
            double den = y0 - 2 * y1 + y2;
            double d = den != 0 ? 0.5 * (y0 - y2) / den : 0;
            d = std::clamp(d, -0.5, 0.5);
            peaks.push_back({(double(b0 + i) + d) * s.bin_hz, sm[i]});
        }
    }
    // Keep strongest peaks, suppressing neighbours closer than the separation.
    // A steady carrier can outscore a keyed tone 100 Hz away because its
    // median level stands above the surrounding spectrum. Drop those carriers
    // before neighbour suppression so they cannot hide the CW tone.
    std::sort(peaks.begin(), peaks.end(), [](auto& a, auto& b) { return a.activity_db > b.activity_db; });
    std::vector<ChannelGuess> chosen;
    for (auto& p : peaks) {
        if (bin_contrast(s, p.freq) < 4.0) {
            if (debug_on())
                std::fprintf(stderr, "skip steady peak %.1f Hz contrast %.1f dB\n", p.freq, bin_contrast(s, p.freq));
            continue;
        }
        bool close = false;
        for (auto& c : chosen)
            if (std::fabs(c.freq - p.freq) < opt.channel_separation_hz) close = true;
        if (!close) chosen.push_back(p);
        if (static_cast<int>(chosen.size()) >= opt.max_channels) break;
    }
    // Second pass: a station that only sends for part of the recording can be
    // invisible to the whole-file scores. Look again with windowed activity
    // and add tones that the first pass missed.
    if (static_cast<int>(chosen.size()) < opt.max_channels) {
        auto act_win = bin_activity_windowed(s, b0, b1);
        bool any = false;
        for (double v : act_win) if (v > 0) any = true;
        if (any) {
            std::vector<double> smw(act_win.size());
            for (size_t i = 0; i < act_win.size(); ++i) {
                double sum = 0; int n = 0;
                for (int d = -1; d <= 1; ++d) {
                    long j = long(i) + d;
                    if (j >= 0 && j < long(act_win.size())) { sum += act_win[j]; ++n; }
                }
                smw[i] = sum / n;
            }
            std::vector<double> lvlw(b1 - b0 + 1, 0.0);
            const size_t W = std::max<size_t>(40, static_cast<size_t>(8.0 / s.frame_s));
            const size_t hop = std::max<size_t>(1, W / 4);
            std::vector<float> wcol(W);
            for (size_t b = b0; b <= b1; ++b) {
                double best = -1e9;
                for (size_t start = 0;;) {
                    for (size_t i = 0; i < W; ++i) wcol[i] = s.at(start + i, b);
                    best = std::max(best, db10(percentile(wcol, 0.5)));
                    if (start + W >= s.frames) break;
                    size_t next = start + hop;
                    if (next + W > s.frames) next = s.frames - W;
                    if (next <= start) break;
                    start = next;
                }
                lvlw[b - b0] = best;
            }
            std::vector<double> promw(lvlw.size(), 0.0);
            const int near = std::max(2, static_cast<int>(std::lround(150.0 / s.bin_hz)));
            const int far = std::max(near + 1, static_cast<int>(std::lround(400.0 / s.bin_hz)));
            for (size_t i = 0; i < lvlw.size(); ++i) {
                std::vector<double> around;
                for (int d = -far; d <= far; ++d) {
                    if (std::abs(d) < near) continue;
                    long j = long(i) + d;
                    if (j >= 0 && j < long(lvlw.size())) around.push_back(lvlw[j]);
                }
                promw[i] = around.empty() ? 0.0 : lvlw[i] - median(around);
            }
            double act_floor_w = median(smw);
            double prom_floor_w = median(promw);
            std::vector<double> combw(smw.size());
            for (size_t i = 0; i < smw.size(); ++i)
                combw[i] = std::max(smw[i] - act_floor_w, promw[i] - prom_floor_w);
            double floor_w = median(combw);
            double thresh_w = floor_w + opt.detect_threshold_db;
            std::vector<ChannelGuess> extra;
            for (size_t i = 1; i + 1 < combw.size(); ++i) {
                if (combw[i] >= thresh_w && combw[i] >= combw[i - 1] && combw[i] > combw[i + 1]) {
                    double y0 = combw[i - 1], y1 = combw[i], y2 = combw[i + 1];
                    double den = y0 - 2 * y1 + y2;
                    double d = den != 0 ? 0.5 * (y0 - y2) / den : 0;
                    d = std::clamp(d, -0.5, 0.5);
                    extra.push_back({(double(b0 + i) + d) * s.bin_hz, combw[i]});
                }
            }
            std::sort(extra.begin(), extra.end(), [](auto& a, auto& b) { return a.activity_db > b.activity_db; });
            for (auto& p : extra) {
                if (bin_contrast(s, p.freq) < 4.0) continue;
                bool close = false;
                for (auto& c : chosen)
                    if (std::fabs(c.freq - p.freq) < opt.channel_separation_hz) close = true;
                if (!close) chosen.push_back(p);
                if (static_cast<int>(chosen.size()) >= opt.max_channels) break;
            }
        }
    }
    std::sort(chosen.begin(), chosen.end(), [](auto& a, auto& b) { return a.freq < b.freq; });
    if (debug_on())
        for (auto& c : chosen) std::fprintf(stderr, "channel %.1f Hz activity %.1f dB\n", c.freq, c.activity_db);
    return chosen;
}

// ---------------------------------------------------------------------------
// Envelope and keying for one channel
// ---------------------------------------------------------------------------
struct Run {
    bool on;
    double start_s;
    double dur_s;
};

struct Envelope {
    std::vector<float> p;      // power per frame
    std::vector<float> track;  // frequency estimate per frame
};

// Envelope by quadrature mixing: shift the tone to 0 Hz, then low-pass with a
// short moving average (~8 ms). Unlike an FFT window of ~21 ms, this keeps the
// keying edges sharp enough for 40-50 WPM, where a dit is only 24-30 ms, while
// still rejecting signals more than ~100 Hz away.
Envelope channel_envelope(const std::vector<float>& x, const Spectrogram& s, double freq,
                          double cutoff_hz = 65.0) {
    Envelope e;
    e.p.assign(s.frames, 0);
    e.track.assign(s.frames, static_cast<float>(freq));
    const int rate = s.rate;
    const size_t win = s.nfft / 2;

    // Mix down to baseband.
    std::vector<float> bi(x.size()), bq(x.size());
    const double w = 2 * M_PI * freq / rate;
    for (size_t i = 0; i < x.size(); ++i) {
        bi[i] = static_cast<float>(x[i] * std::cos(w * i));
        bq[i] = static_cast<float>(-x[i] * std::sin(w * i));
    }
    // Low-pass with a windowed-sinc FIR, cutoff ~65 Hz from the tone. The
    // filter spans ~4/65 s (about 60 ms, mostly the gentle tails), which keeps
    // keying edges sharp enough for 40-50 WPM while rejecting other stations
    // more than ~120 Hz away. The cutoff is never below ~45 Hz so very slow CW
    // is unaffected and never above ~110 Hz.
    {
        const double fc = std::clamp(cutoff_hz, 28.0, 110.0);
        size_t n = static_cast<size_t>(4.0 * rate / fc) | 1;
        std::vector<double> h(n);
        double sum = 0;
        for (size_t i = 0; i < n; ++i) {
            double k = double(i) - double(n - 1) / 2;
            double sinc = k == 0 ? 2 * fc / rate : std::sin(2 * M_PI * fc / rate * k) / (M_PI * k);
            double wnd = 0.54 - 0.46 * std::cos(2 * M_PI * i / (n - 1));  // Hamming
            h[i] = sinc * wnd;
            sum += h[i];
        }
        for (auto& v : h) v /= sum;
        auto fir = [&](std::vector<float>& v) {
            std::vector<float> o(v.size(), 0.0f);
            const long half = long(n / 2);
            for (long i = 0; i < long(v.size()); ++i) {
                double acc = 0;
                long lo = std::max(0L, i - half), hi = std::min(long(v.size()) - 1, i + half);
                for (long j = lo; j <= hi; ++j) acc += h[j - i + half] * v[j];
                o[i] = static_cast<float>(acc);
            }
            v.swap(o);
        };
        fir(bi);
        fir(bq);
    }

    int search = std::max(1, static_cast<int>(std::lround(40.0 / s.bin_hz)));
    int centre = static_cast<int>(std::lround(freq / s.bin_hz));
    for (size_t f = 0; f < s.frames; ++f) {
        size_t c = std::min(x.size() - 1, f * s.hop + win / 2);
        e.p[f] = bi[c] * bi[c] + bq[c] * bq[c];
        // Tone estimate from the spectrogram peak (only used while keyed).
        int best = centre;
        float bv = -1;
        for (int b = centre - search; b <= centre + search; ++b)
            if (b >= 1 && b < int(s.bins) - 1 && s.at(f, b) > bv) { bv = s.at(f, b); best = b; }
        if (best > 0 && best < int(s.bins) - 1) {
            double y0 = std::log(double(s.at(f, best - 1)) + 1e-20);
            double y1 = std::log(double(s.at(f, best)) + 1e-20);
            double y2 = std::log(double(s.at(f, best + 1)) + 1e-20);
            double den = y0 - 2 * y1 + y2;
            double d = den != 0 ? 0.5 * (y0 - y2) / den : 0;
            e.track[f] = static_cast<float>((best + std::clamp(d, -0.5, 0.5)) * s.bin_hz);
        }
    }
    return e;
}

// Moving-average smooth of the keyed envelope. Used only on weak-signal
// retries: noise otherwise chops marks into short spikes. The window is kept
// short enough for ~20 WPM dits and is not applied to ordinary copies.
void smooth_envelope(Envelope& e, int half_frames) {
    if (half_frames <= 0 || e.p.size() < 3) return;
    std::vector<float> o(e.p.size());
    for (size_t i = 0; i < e.p.size(); ++i) {
        double sum = 0;
        int n = 0;
        long lo = long(i) - half_frames, hi = long(i) + half_frames;
        if (lo < 0) lo = 0;
        if (hi >= long(e.p.size())) hi = long(e.p.size()) - 1;
        for (long j = lo; j <= hi; ++j) { sum += e.p[size_t(j)]; ++n; }
        o[i] = float(sum / std::max(1, n));
    }
    e.p.swap(o);
}

// Dit estimate from envelope autocorrelation. Noise spikes make the sliced
// marks look much too short, but a keyed tone still repeats at about two
// dits (mark plus element gap). Used only to decide whether a weak copy
// should be retried with a narrower filter.
double envelope_dit(const Envelope& e, double frame_s) {
    const size_t n = e.p.size();
    if (n < 80 || frame_s <= 0) return 0;
    double mean = 0;
    for (float v : e.p) mean += v;
    mean /= double(n);
    const int min_lag = std::max(2, int(std::lround(0.020 / frame_s)));
    const int max_lag = std::min(int(n / 4), int(std::lround(0.28 / frame_s)));
    double best = -1e9;
    int best_lag = 0;
    for (int lag = min_lag; lag <= max_lag; ++lag) {
        double acc = 0;
        for (size_t i = 0; i + size_t(lag) < n; ++i)
            acc += (double(e.p[i]) - mean) * (double(e.p[i + size_t(lag)]) - mean);
        if (acc > best) { best = acc; best_lag = lag; }
    }
    if (best_lag <= 0 || best <= 0) return 0;
    // Peak lag is typically one mark-plus-gap, about 2 dits.
    return 0.5 * best_lag * frame_s;
}

// Convert an envelope to key-down/key-up runs using locally adaptive
// thresholds (so slow fading does not move the signal across a fixed level).
std::vector<Run> envelope_to_runs(const Spectrogram& s, const Envelope& e, double& contrast_db,
                                double contrast_gate_db = 2.6, double median_s = 0.0075,
                                double window_s = 1.5) {
    const size_t n = e.p.size();
    std::vector<Run> runs;
    if (n < 10) return runs;

    // Local noise and signal levels from percentiles in a sliding window.
    // Window ~1.5 s: long enough to contain several elements, short enough to
    // follow fading.
    const size_t W = std::max<size_t>(20, static_cast<size_t>(window_s / s.frame_s));
    const size_t step = std::max<size_t>(1, W / 8);
    std::vector<double> noise(n), sig(n);
    std::vector<size_t> anchors;
    std::vector<double> a_noise, a_sig;
    for (size_t c = 0;; c += step) {
        size_t lo = c > W / 2 ? c - W / 2 : 0;
        size_t hi = std::min(n, lo + W);
        lo = hi > W ? hi - W : 0;
        std::vector<float> w(e.p.begin() + lo, e.p.begin() + hi);
        anchors.push_back(std::min(c, n - 1));
        double sg = percentile(w, 0.85);
        // Digital silence (or a very quiet floor) would put the threshold far
        // below the signal, where filter ringing and tiny leakage live. Do not
        // let the noise reference sit more than 30 dB below the signal level.
        double nz = std::max<double>(percentile(w, 0.15), sg * 1e-3);
        a_noise.push_back(nz);
        a_sig.push_back(sg);
        if (c >= n - 1) break;
    }
    // Interpolate anchors to every frame.
    for (size_t i = 0, k = 0; i < n; ++i) {
        while (k + 1 < anchors.size() && anchors[k + 1] < i) ++k;
        if (k + 1 < anchors.size() && anchors[k + 1] > anchors[k]) {
            double t = double(i - anchors[k]) / double(anchors[k + 1] - anchors[k]);
            t = std::clamp(t, 0.0, 1.0);
            noise[i] = a_noise[k] + t * (a_noise[k + 1] - a_noise[k]);
            sig[i] = a_sig[k] + t * (a_sig[k + 1] - a_sig[k]);
        } else {
            noise[i] = a_noise[k];
            sig[i] = a_sig[k];
        }
    }

    // Level of this channel when it is keyed, over the whole recording.
    const double global_sig = percentile(e.p, 0.90);

    // Global contrast estimate.
    std::vector<double> ratios;
    for (size_t i = 0; i < n; ++i) ratios.push_back(db10(sig[i]) - db10(noise[i]));
    contrast_db = median(ratios);

    // Thresholds in the power domain: geometric mean of noise and signal
    // levels, with hysteresis. Where the local contrast is small the signal
    // is probably absent (a pause), so require the level to also exceed the
    // local noise floor by a margin.
    std::vector<char> state(n, 0);
    bool on = false;
    for (size_t i = 0; i < n; ++i) {
        double nz = std::max<double>(noise[i], 1e-20);
        double sg = std::max<double>(sig[i], nz * 1.0001);
        double mid = std::sqrt(nz * sg);
        double hi = mid * 1.25, lo = mid / 1.25;
        double p = e.p[i];
        if (!on && p > hi) on = true;
        else if (on && p < lo) on = false;
        // Dropout or deep fade: a window with almost no on/off contrast is not
        // this station keying. Keep the gate well below a weak readable signal.
        if (db10(sg) - db10(nz) < contrast_gate_db) on = false;
        // Squelch: once a station stops, leakage from other stations or filter
        // ringing can still cross the *local* threshold. Anything more than
        // 30 dB below this channel's own keyed level is not this station.
        if (p < global_sig * 0.001) on = false;
        state[i] = on ? 1 : 0;
    }

    // Median-filter the key state over ~15 ms. Noise spikes and dropouts
    // shorter than ~7 ms are removed, while real elements (>= 20 ms even at
    // 60 WPM) survive.
    {
        const long K = std::max(1L, std::lround(median_s / s.frame_s));
        std::vector<char> filt(state);
        std::vector<int> cnt;
        for (long i = 0; i < long(n); ++i) {
            int ones = 0, tot = 0;
            for (long j = i - K; j <= i + K; ++j)
                if (j >= 0 && j < long(n)) { ones += state[j]; ++tot; }
            filt[i] = ones * 2 > tot ? 1 : 0;
        }
        state.swap(filt);
    }

    // Runs.
    size_t start = 0;
    for (size_t i = 1; i <= n; ++i) {
        if (i == n || state[i] != state[start]) {
            runs.push_back({state[start] != 0, start * s.frame_s, (i - start) * s.frame_s});
            start = i;
        }
    }
    return runs;
}

// Remove glitches: runs shorter than `min_s` are absorbed into neighbours.
void deglitch(std::vector<Run>& runs, double min_s) {
    bool changed = true;
    while (changed && runs.size() >= 3) {
        changed = false;
        for (size_t i = 1; i + 1 < runs.size(); ++i) {
            if (runs[i].dur_s < min_s) {
                // Merge i-1, i, i+1 (same state on both sides).
                runs[i - 1].dur_s += runs[i].dur_s + runs[i + 1].dur_s;
                runs.erase(runs.begin() + i, runs.begin() + i + 2);
                changed = true;
                break;
            }
        }
    }
    // Merge neighbours that now share a state (can happen at the edges).
    for (size_t i = 1; i < runs.size();) {
        if (runs[i].on == runs[i - 1].on) {
            runs[i - 1].dur_s += runs[i].dur_s;
            runs.erase(runs.begin() + i);
        } else ++i;
    }
}

// ---------------------------------------------------------------------------
// Timing -> text
// ---------------------------------------------------------------------------
struct TimingResult {
    std::string text;
    std::string marked;  // text with uncertain characters followed by "?"
    double wpm = 0;
    std::vector<SpeedSegment> segments;
    int elements = 0;
    int unknown = 0;
    double fit_error = 0;
};

// Two-means clustering on log durations. Returns the split threshold (in the
// original units) and cluster sizes; ok=false if the data is unimodal.
struct TwoMeans {
    bool ok = false;
    double c_lo = 0, c_hi = 0;
    int n_lo = 0, n_hi = 0;
};

TwoMeans two_means(const std::vector<double>& d) {
    TwoMeans r;
    if (d.size() < 4) return r;
    std::vector<double> x;
    for (double v : d) if (v > 0) x.push_back(std::log(v));
    if (x.size() < 4) return r;
    double lo = percentile(x, 0.1), hi = percentile(x, 0.9);
    if (hi - lo < 1e-6) return r;
    for (int it = 0; it < 30; ++it) {
        double slo = 0, shi = 0; int nlo = 0, nhi = 0;
        double mid = (lo + hi) / 2;
        for (double v : x) {
            if (v < mid) { slo += v; ++nlo; } else { shi += v; ++nhi; }
        }
        if (!nlo || !nhi) return r;
        double nlo_c = slo / nlo, nhi_c = shi / nhi;
        if (std::fabs(nlo_c - lo) < 1e-9 && std::fabs(nhi_c - hi) < 1e-9) break;
        lo = nlo_c; hi = nhi_c;
    }
    double mid = (lo + hi) / 2;
    for (double v : x) (v < mid ? r.n_lo : r.n_hi)++;
    r.c_lo = std::exp(lo);
    r.c_hi = std::exp(hi);
    // Bimodal if clusters are separated by roughly a factor of 1.8 or more.
    r.ok = (hi - lo) > std::log(1.8) && r.n_lo >= 2 && r.n_hi >= 2;
    return r;
}

// Initial dit estimate from the statistics of mark and gap durations.
double initial_dit(const std::vector<Run>& runs) {
    std::vector<double> marks, gaps;
    for (size_t i = 0; i < runs.size(); ++i) {
        if (runs[i].on) marks.push_back(runs[i].dur_s);
        else if (i > 0 && i + 1 < runs.size()) gaps.push_back(runs[i].dur_s);
    }
    if (marks.empty()) return 0;
    double dit_marks = 0;
    auto tm = two_means(marks);
    if (tm.ok) {
        double ratio = tm.c_hi / std::max(tm.c_lo, 1e-9);
        // Standard Morse keeps the original dit estimate. A clearly heavy or
        // long dah uses the short-mark cluster as the dit.
        if (ratio >= 1.55 && (ratio < 2.55 || ratio > 3.55) && ratio <= 6.0) dit_marks = tm.c_lo;
        else dit_marks = (tm.c_lo + tm.c_hi / 3.0) / 2.0;
    } else {
        // All marks similar: either all dits or all dahs. Compare with the
        // shortest typical gap: intra-character gaps are 1 dit.
        double m = median(marks);
        std::vector<double> short_gaps;
        if (!gaps.empty()) {
            double gmin = percentile(gaps, 0.2);
            for (double g : gaps) if (g < 2.0 * gmin) short_gaps.push_back(g);
        }
        if (!short_gaps.empty()) {
            double g = median(short_gaps);
            dit_marks = (m / g > 2.0) ? m / 3.0 : m;
        } else {
            dit_marks = m;
        }
    }
    // Cross-check with gaps: the shortest gap cluster is the element gap (1 dit).
    if (gaps.size() >= 4) {
        auto tg = two_means(gaps);
        double g1 = tg.ok ? tg.c_lo : percentile(gaps, 0.2);
        if (g1 > 0 && (g1 / dit_marks > 2.2 || g1 / dit_marks < 0.45)) {
            // Disagreement: trust the marks less. If marks look like dahs
            // relative to gaps, scale down.
            if (g1 / dit_marks > 2.2) dit_marks = g1;  // gaps say dit is longer
        }
    }
    return dit_marks;
}

// Robust dit estimate in the presence of noise spikes: ignore runs shorter
// than 15 ms (below ~80 WPM nothing real is that short) and take the lower
// cluster of the remaining mark lengths.
double robust_dit(const std::vector<Run>& runs) {
    std::vector<double> marks;
    for (auto& r : runs)
        if (r.on && r.dur_s >= 0.015) marks.push_back(r.dur_s);
    if (marks.size() < 4) return 0;
    auto tm = two_means(marks);
    if (tm.ok && tm.c_hi / tm.c_lo < 4.5) return (tm.c_lo + tm.c_hi / 3.0) / 2.0;
    return percentile(marks, 0.3);
}

// Dit estimate that ignores noise spikes. Used only as an extra clean-up
// candidate, so ordinary copies keep the original dit estimate.
double slow_dit(const std::vector<Run>& runs) {
    std::vector<double> marks;
    for (auto& r : runs)
        if (r.on && r.dur_s >= 0.015) marks.push_back(r.dur_s);
    if (marks.size() < 4) return 0;
    double floor = 0.45 * percentile(marks, 0.35);
    std::vector<double> kept;
    for (double m : marks)
        if (m >= floor) kept.push_back(m);
    if (kept.size() < 4) return 0;
    auto tm = two_means(kept);
    if (tm.ok && tm.c_hi / tm.c_lo < 6.0) return tm.c_lo;
    return percentile(kept, 0.35);
}

// Estimate the sender's dah/dit ratio from mark clusters. Standard Morse is
// 3; a heavy hand may be near 2 and a long dah near 4.5.
double estimate_dah_ratio(const std::vector<Run>& runs, double dit) {
    std::vector<double> marks;
    for (auto& r : runs)
        if (r.on && r.dur_s >= 0.55 * dit) marks.push_back(r.dur_s);
    auto tm = two_means(marks);
    if (!tm.ok) return 3.0;
    double ratio = tm.c_hi / std::max(tm.c_lo, 1e-6);
    if (ratio < 1.55 || ratio > 6.0) return 3.0;
    // Stick with the standard 3 unless the measured ratio is clearly a
    // heavy or long dah. Small departures are usually noise or keying edges.
    if (ratio > 2.55 && ratio < 3.55) return 3.0;
    return ratio;
}

TimingResult runs_to_text(const std::vector<Run>& runs_in, double frame_s) {
    TimingResult res;
    // Drop leading/trailing silence.
    std::vector<Run> runs;
    for (auto& r : runs_in) runs.push_back(r);
    while (!runs.empty() && !runs.front().on) runs.erase(runs.begin());
    while (!runs.empty() && !runs.back().on) runs.pop_back();
    if (runs.empty()) return res;

    double dit0 = initial_dit(runs);
    if (dit0 <= 0) return res;
    double dah_ratio = estimate_dah_ratio(runs, dit0);
    // Standard sending keeps the usual dit/dah boundary of 2. A heavy hand
    // with dahs near 2 dits needs a lower boundary, and a long dah can use a
    // slightly higher one.
    double dash_boundary = 2.0;
    if (dah_ratio < 2.55) dash_boundary = 0.5 * (1.0 + dah_ratio);
    else if (dah_ratio > 3.55) dash_boundary = std::min(2.4, 0.55 * dah_ratio);
    // Word-gap threshold in dit units. Standard spacing is 3 vs 7, so 5 sits
    // between them. Short word gaps near 4 dits need a lower threshold, but
    // only when a longer gap cluster is actually present.
    double word_thr = 5.0;
    double char_gap_u = 3.0;
    double word_gap_u = 7.0;
    // Short word gaps (~4 dits) never reach the usual threshold of 5. If the
    // recording has a cluster of gaps near 4 dits and no ordinary long word
    // gaps, treat that cluster as the word gap.
    {
        std::vector<double> gap_u;
        for (size_t i = 1; i + 1 < runs.size(); ++i) {
            if (runs[i].on) continue;
            double u = runs[i].dur_s / dit0;
            if (u > 0.3 && u < 12.0) gap_u.push_back(u);
        }
        int n_elem = 0, n_char = 0, n_mid = 0, n_long = 0;
        for (double u : gap_u) {
            if (u < 1.8) ++n_elem;
            else if (u < 3.45) ++n_char;
            else if (u < 5.15) ++n_mid;
            else if (u >= 5.8) ++n_long;
        }
        if (n_elem >= 4 && n_char >= 3 && n_mid >= 3 && n_long == 0) {
            word_thr = 3.45;
            word_gap_u = 4.0;
        }
    }
    if (debug_on())
        std::fprintf(stderr, "initial dit %.1f ms dah_ratio %.2f word_thr %.2f\n",
                     dit0 * 1000, dah_ratio, word_thr);

    // The measured key-down runs are slightly longer than the true element
    // because of the analysis window and keying edges; key-up runs are
    // correspondingly shorter. Estimate that bias later if needed; start
    // with none.

    // Each emitted character carries a time and the dit estimate at that time.
    struct Sym { double t; double dit; std::string text; bool space_before; bool unsure = false; };
    std::vector<Sym> syms;

    double dit = dit0;
    std::string pattern;
    double char_start = runs.front().start_s;
    bool pending_space = false;
    std::vector<double> dit_hist;
    double fit_sum = 0;
    int fit_n = 0;
    // Uncertain timing: an element whose length is close to the dit/dah
    // boundary (2 dits), or a gap close to the boundary between a character
    // gap and a word gap (5 dits) or between an element gap and a character
    // gap (2 dits). The decoder still chooses, but marks the character.
    bool char_unsure = false;
    auto near = [](double u, double b, double tol) { return std::fabs(u - b) < tol; };

    auto flush = [&](double t_end) {
        if (pattern.empty()) return;
        std::string txt = morse_text(pattern);
        if (txt.empty()) { txt = "*"; res.unknown++; }  // undecodable pattern
        syms.push_back({char_start, dit, txt, pending_space, char_unsure || txt == "*"});
        char_unsure = false;
        pending_space = false;
        pattern.clear();
        (void)t_end;
    };

    for (size_t i = 0; i < runs.size(); ++i) {
        const Run& r = runs[i];
        if (r.on) {
            if (pattern.empty()) char_start = r.start_s;
            // Speed-up detection: if the gap right after this mark is much
            // shorter than the current dit, the sender sped up. That gap is an
            // element gap (1 new dit) when the mark is ~1 or ~3 of it.
            if (i + 1 < runs.size() && !runs[i + 1].on && i + 2 < runs.size()) {
                double g = runs[i + 1].dur_s;
                if (g < 0.65 * dit && g > 0.25 * dit) {
                    double ratio = r.dur_s / g;
                    double ratio2 = i + 2 < runs.size() ? runs[i + 2].dur_s / g : 0;
                    auto morse_ratio = [&](double x) {
                        if (dah_ratio > 2.55 && dah_ratio < 3.55)
                            return (x > 0.6 && x < 1.5) || (x > 2.4 && x < 3.8);
                        return (x > 0.6 && x < 1.5) || (x > 0.75 * dah_ratio && x < 1.35 * dah_ratio);
                    };
                    // Both the mark before the gap and the mark after it must
                    // look like 1 or 3 of the gap.
                    if (morse_ratio(ratio) && morse_ratio(ratio2)) dit = g;
                }
            }
            double u = r.dur_s / dit;
            // Fit against the *local* dit estimate so speed changes do not
            // look like bad timing.
            bool dash = u >= dash_boundary;
            double target = dash ? dah_ratio : 1.0;
            fit_sum += std::min(std::fabs(u - target) / target, 1.0);
            ++fit_n;
            if (near(u, dash_boundary, 0.35)) char_unsure = true;
            pattern.push_back(dash ? '-' : '.');
            res.elements++;
            // Adapt the dit estimate towards this element.
            double obs = dash ? r.dur_s / dah_ratio : r.dur_s;
            if (u > 0.45 && u < 6.0) {  // ignore implausible outliers
                dit += 0.25 * (obs - dit);
            }
            dit_hist.push_back(dit);
        } else {
            double u = r.dur_s / dit;
            // Speed-change handling: a word gap sent at a new, faster speed can
            // be shorter than 5 old dits. Look ahead at the next few marks and
            // also measure the gap in the upcoming dit units.
            double u_next = u;
            if (i + 1 < runs.size() && runs[i + 1].on) {
                std::vector<double> nxt;
                for (size_t j = i + 1; j < runs.size() && nxt.size() < 5; ++j)
                    if (runs[j].on) nxt.push_back(runs[j].dur_s);
                double m1 = nxt[0];
                double local = dit;
                if (m1 <= 1.4 * dit) {
                    local = m1;  // a dit, possibly at a faster speed
                } else if (m1 >= 2.0 * dit) {
                    local = dit;  // a dah at the current speed
                } else {
                    // Between 1.4 and 2 dits: either a dah at a faster speed or
                    // a stretched dit. If a clearly shorter mark follows, m1 is a dah.
                    double mn = *std::min_element(nxt.begin(), nxt.end());
                    local = (mn < 0.5 * m1) ? mn : m1;
                }
                if (local < dit) u_next = r.dur_s / local;
            }
            // Ratio test against the following mark, independent of the dit
            // estimate: a word gap is 7 dit, a dah is 3 dit, so a word gap
            // followed by a dah is ~2.33 marks long; followed by a dit, ~7.
            // A character gap followed by a dit is ~3 marks, so the ranges
            // 2.0-2.7 and >= 5.0 indicate word gaps.
            bool ratio_word = false;
            if (i + 1 < runs.size() && runs[i + 1].on && runs[i + 1].dur_s > 0) {
                double rr = r.dur_s / runs[i + 1].dur_s;
                // The 1.9-2.7 range only means "word gap then dah" if the next
                // mark really is a dah: it is followed by an element gap much
                // shorter than itself.
                bool next_is_dah = i + 2 < runs.size() && runs[i + 2].dur_s < 0.5 * runs[i + 1].dur_s;
                ratio_word = (next_is_dah && rr >= 1.9 && rr <= 2.7) || rr >= 5.0;
            }
            double ug = std::max(u, u_next);
            if (ratio_word && ug >= 2.0) ug = std::max(ug, 5.0);
            {
                double best = std::min({std::fabs(ug - 1), std::fabs(ug - char_gap_u) / char_gap_u,
                                        std::fabs(ug - word_gap_u) / word_gap_u,
                                        ug > word_gap_u ? (ug - word_gap_u) / (2 * word_gap_u) : 1e9});
                fit_sum += std::min(best, 1.0);
                ++fit_n;
            }
            if (near(ug, 2.0, 0.3)) char_unsure = true;       // element or character gap
            if (ug >= 2.0 && near(ug, word_thr, 0.6)) char_unsure = true;  // character or word gap
            if (ug < 2.0) {
                // intra-character gap
                if (u > 0.4) {
                    dit += 0.10 * (r.dur_s - dit);
                } else if (r.dur_s > 0.25 * dit && i + 1 < runs.size() && runs[i + 1].on) {
                    // Clearly shorter than the current dit: maybe the sender
                    // sped up. Only believe it if the next mark is ~1 or ~3 of
                    // this gap; otherwise it is probably a noise glitch.
                    double ratio = runs[i + 1].dur_s / r.dur_s;
                    double ratio0 = i > 0 && runs[i - 1].on ? runs[i - 1].dur_s / r.dur_s : 0;
                    auto morse_ratio = [&](double x) {
                        if (dah_ratio > 2.55 && dah_ratio < 3.55)
                            return (x > 0.6 && x < 1.5) || (x > 2.4 && x < 3.8);
                        return (x > 0.6 && x < 1.5) || (x > 0.75 * dah_ratio && x < 1.35 * dah_ratio);
                    };
                    if (morse_ratio(ratio) && (ratio0 == 0 || morse_ratio(ratio0)))
                        dit += 0.5 * (r.dur_s - dit);
                }
            } else if (ug < word_thr) {
                flush(r.start_s);
            } else {
                flush(r.start_s);
                pending_space = true;
            }
        }
    }
    flush(0);
    (void)frame_s;

    // Build text.
    std::string text;
    for (auto& s : syms) {
        if (s.space_before && !text.empty()) text += ' ';
        text += s.text;
    }
    res.text = text;
    std::string marked;
    for (auto& s : syms) {
        if (s.space_before && !marked.empty()) marked += ' ';
        marked += s.text;
        if (s.unsure && s.text != "*") marked += '?';
    }
    res.marked = marked;
    res.fit_error = fit_n ? fit_sum / fit_n : 1e9;
    if (debug_on()) std::fprintf(stderr, "fit error %.3f unknown %d/%d\n", res.fit_error, res.unknown, int(syms.size()));
    std::vector<double> dh = dit_hist;
    res.wpm = dh.empty() ? 0 : 1.2 / median(dh);

    // Speed segments: split where the smoothed dit estimate changes by more
    // than ~15% and stays there. Simpler: group characters into windows of
    // ~8 characters and report each window's speed; merge neighbours within 8%.
    const size_t G = 8;
    for (size_t i = 0; i < syms.size(); i += G) {
        size_t j = std::min(syms.size(), i + G);
        std::vector<double> ds;
        std::string t;
        for (size_t k = i; k < j; ++k) {
            ds.push_back(syms[k].dit);
            if (syms[k].space_before && !t.empty()) t += ' ';
            t += syms[k].text;
        }
        double w = 1.2 / median(ds);
        double t0 = syms[i].t;
        double t1 = syms[j - 1].t;
        if (!res.segments.empty() && std::fabs(res.segments.back().wpm - w) / w < 0.08) {
            auto& b = res.segments.back();
            bool sp = syms[i].space_before && !b.text.empty();
            b.text += (sp ? " " : "") + t;
            b.end_s = t1;
            b.wpm = (b.wpm + w) / 2;
        } else {
            if (!res.segments.empty() && syms[i].space_before) t = " " + t;
            res.segments.push_back({t0, t1, w, t});
        }
    }
    return res;
}

// Similarity of the keying of two envelopes: correlation of their
// "above local midpoint" states, measured as agreement above chance.
// Returns about 1 for identical keying and about 0 for unrelated signals.
double keying_similarity(const Spectrogram& s, const Envelope& a, const Envelope& b) {
    const size_t n = std::min(a.p.size(), b.p.size());
    if (n < 20) return 0;
    auto states = [&](const Envelope& e) {
        std::vector<char> st(n, 0);
        double c = 0;
        auto runs = envelope_to_runs(s, e, c);
        for (auto& r : runs) {
            if (!r.on) continue;
            size_t f0 = static_cast<size_t>(std::lround(r.start_s / s.frame_s));
            size_t f1 = static_cast<size_t>(std::lround((r.start_s + r.dur_s) / s.frame_s));
            for (size_t f = f0; f < f1 && f < n; ++f) st[f] = 1;
        }
        return st;
    };
    auto sa = states(a), sb = states(b);
    double ma = 0, mb = 0;
    for (size_t i = 0; i < n; ++i) { ma += sa[i]; mb += sb[i]; }
    ma /= n; mb /= n;
    double cov = 0, va = 0, vb = 0;
    for (size_t i = 0; i < n; ++i) {
        cov += (sa[i] - ma) * (sb[i] - mb);
        va += (sa[i] - ma) * (sa[i] - ma);
        vb += (sb[i] - mb) * (sb[i] - mb);
    }
    if (va <= 0 || vb <= 0) return 0;
    return cov / std::sqrt(va * vb);
}

// Subtract steady carriers so a tone ~100 Hz from a CW signal does not leak
// into the CW envelope or hide the keyed tone during detection.
std::vector<float> suppress_steady_carriers(const std::vector<float>& x, const Spectrogram& s,
                                            const DecoderOptions& opt) {
    size_t b0 = std::max<size_t>(1, static_cast<size_t>(opt.min_freq_hz / s.bin_hz));
    size_t b1 = std::min(s.bins - 2, static_cast<size_t>(opt.max_freq_hz / s.bin_hz));
    if (b1 <= b0 + 2 || s.frames < 20) return x;
    std::vector<double> med(b1 - b0 + 1);
    std::vector<float> col(s.frames);
    for (size_t b = b0; b <= b1; ++b) {
        for (size_t f = 0; f < s.frames; ++f) col[f] = s.at(f, b);
        med[b - b0] = db10(percentile(col, 0.5));
    }
    std::vector<float> y = x;
    const int near = std::max(2, static_cast<int>(std::lround(150.0 / s.bin_hz)));
    const int far = std::max(near + 1, static_cast<int>(std::lround(400.0 / s.bin_hz)));
    for (size_t i = 1; i + 1 < med.size(); ++i) {
        if (!(med[i] >= med[i - 1] && med[i] > med[i + 1])) continue;
        std::vector<double> around;
        for (int d = -far; d <= far; ++d) {
            if (std::abs(d) < near) continue;
            long j = long(i) + d;
            if (j >= 0 && j < long(med.size())) around.push_back(med[j]);
        }
        double prom = around.empty() ? 0.0 : med[i] - median(around);
        double freq = double(b0 + i) * s.bin_hz;
        double contrast = bin_contrast(s, freq);
        if (prom < 8.0 || contrast > 3.8) continue;
        // Least-squares amplitude of a steady tone at this frequency.
        double re = 0, im = 0;
        const double w = 2 * M_PI * freq / s.rate;
        for (size_t n = 0; n < y.size(); ++n) {
            re += y[n] * std::cos(w * n);
            im -= y[n] * std::sin(w * n);
        }
        re *= 2.0 / double(y.size());
        im *= 2.0 / double(y.size());
        if (debug_on())
            std::fprintf(stderr, "subtract carrier %.1f Hz prom %.1f contrast %.1f amp %.3f\n",
                         freq, prom, contrast, std::hypot(re, im));
        for (size_t n = 0; n < y.size(); ++n)
            y[n] -= float(re * std::cos(w * n) - im * std::sin(w * n));
    }
    return y;
}

void cleanup_timing(std::vector<Run>& runs, TimingResult& t, double frame_s) {
    if (t.fit_error <= 0.10) return;
    double d = robust_dit(runs);
    double dslow = slow_dit(runs);
    std::vector<double> candidates;
    if (d > 0) candidates.push_back(0.45 * d);
    if (dslow > 0 && (d <= 0 || dslow > 1.6 * d)) candidates.push_back(0.50 * dslow);
    for (double ms : {20.0, 30.0, 45.0, 60.0}) candidates.push_back(ms / 1000.0);
    for (double thr : candidates) {
        double dguard = d;
        if (dslow > dguard) dguard = dslow;
        if (dguard > 0 && thr > 0.7 * dguard) continue;
        auto cleaned = runs;
        deglitch(cleaned, thr);
        TimingResult t2 = runs_to_text(cleaned, frame_s);
        if (t2.fit_error + 0.005 < t.fit_error && t2.elements >= 3) {
            t = t2;
            runs = cleaned;
        }
    }
}

TimingResult decode_runs(std::vector<Run> runs, double frame_s, std::vector<Run>* runs_out = nullptr) {
    std::vector<double> ons;
    for (auto& r : runs) if (r.on) ons.push_back(r.dur_s);
    double rough = ons.empty() ? 0.05 : percentile(ons, 0.3);
    rough = std::clamp(rough, 0.015, 0.2);
    deglitch(runs, 0.35 * rough);
    double slow0 = slow_dit(runs);
    if (slow0 >= 0.14 && slow0 > 1.6 * rough) deglitch(runs, 0.35 * slow0);
    TimingResult t = runs_to_text(runs, frame_s);
    cleanup_timing(runs, t, frame_s);
    if (runs_out) *runs_out = runs;
    return t;
}

// Local on/off contrast of an envelope, same windows as the slicer.
std::vector<double> envelope_contrast(const Spectrogram& s, const Envelope& e) {
    const size_t n = e.p.size();
    std::vector<double> out(n, 0.0);
    if (n < 10) return out;
    const size_t W = std::max<size_t>(20, static_cast<size_t>(1.5 / s.frame_s));
    const size_t step = std::max<size_t>(1, W / 8);
    std::vector<size_t> anchors;
    std::vector<double> a_con;
    for (size_t c = 0;; c += step) {
        size_t lo = c > W / 2 ? c - W / 2 : 0;
        size_t hi = std::min(n, lo + W);
        lo = hi > W ? hi - W : 0;
        std::vector<float> w(e.p.begin() + lo, e.p.begin() + hi);
        double sg = percentile(w, 0.85);
        double nz = std::max<double>(percentile(w, 0.15), sg * 1e-3);
        anchors.push_back(std::min(c, n - 1));
        a_con.push_back(db10(sg) - db10(nz));
        if (c >= n - 1) break;
    }
    for (size_t i = 0, k = 0; i < n; ++i) {
        while (k + 1 < anchors.size() && anchors[k + 1] < i) ++k;
        if (k + 1 < anchors.size() && anchors[k + 1] > anchors[k]) {
            double t = double(i - anchors[k]) / double(anchors[k + 1] - anchors[k]);
            t = std::clamp(t, 0.0, 1.0);
            out[i] = a_con[k] + t * (a_con[k + 1] - a_con[k]);
        } else {
            out[i] = a_con[k];
        }
    }
    return out;
}

bool has_long_gap(const std::vector<Run>& runs, double min_s) {
    for (size_t i = 1; i + 1 < runs.size(); ++i)
        if (!runs[i].on && runs[i].dur_s >= min_s) return true;
    return false;
}

// Drop the first or last character's runs. Dropouts often cut a letter in
// half, which spoils the timing of an otherwise readable piece.
std::vector<Run> trim_piece_edge(const std::vector<Run>& piece, bool trim_front, bool trim_back) {
    std::vector<Run> r = piece;
    auto drop_front_char = [&]() {
        size_t i = 0;
        while (i < r.size() && !r[i].on) ++i;
        while (i < r.size() && r[i].on) ++i;          // first mark
        while (i < r.size() && !r[i].on && r[i].dur_s < 0.18) ++i;  // element gaps
        if (i < r.size() && r[i].on) {
            // still inside the same character: keep walking marks separated by short gaps
            while (i < r.size()) {
                if (r[i].on) { ++i; continue; }
                if (r[i].dur_s < 0.18) { ++i; continue; }
                break;
            }
        }
        if (i > 0 && i < r.size()) r.erase(r.begin(), r.begin() + long(i));
    };
    auto drop_back_char = [&]() {
        if (r.empty()) return;
        size_t i = r.size();
        while (i > 0 && !r[i - 1].on) --i;
        while (i > 0 && r[i - 1].on) --i;
        while (i > 0 && !r[i - 1].on && r[i - 1].dur_s < 0.18) --i;
        if (i > 0 && i < r.size()) r.erase(r.begin() + long(i), r.end());
    };
    if (trim_front) drop_front_char();
    if (trim_back) drop_back_char();
    return r;
}

bool piece_ok(const TimingResult& t) {
    return t.elements >= 3 && t.fit_error <= 0.13 && t.unknown * 3 <= t.elements && !t.text.empty();
}

// Split marks that are much longer than a dah when the envelope dips in the
// middle. Weak signals sometimes miss a short gap and glue two elements.
void split_long_marks(std::vector<Run>& runs, const Envelope& e, double frame_s, double dit) {
    if (dit <= 0 || frame_s <= 0 || e.p.size() < 8) return;
    std::vector<Run> out;
    out.reserve(runs.size() + 8);
    for (auto& r : runs) {
        if (!r.on || r.dur_s < 4.2 * dit) { out.push_back(r); continue; }
        size_t f0 = std::min(e.p.size() - 1, size_t(std::lround(r.start_s / frame_s)));
        size_t f1 = std::min(e.p.size(), size_t(std::lround((r.start_s + r.dur_s) / frame_s)));
        if (f1 < f0 + 8) { out.push_back(r); continue; }
        size_t margin = std::max<size_t>(2, size_t(std::lround(0.35 * dit / frame_s)));
        if (f1 <= f0 + 2 * margin) { out.push_back(r); continue; }
        size_t best = f0 + margin;
        float bv = e.p[best];
        float peak = 0;
        for (size_t f = f0; f < f1; ++f) peak = std::max(peak, e.p[f]);
        for (size_t f = f0 + margin; f + margin < f1; ++f) {
            if (e.p[f] < bv) { bv = e.p[f]; best = f; }
        }
        if (peak <= 0 || bv > 0.55f * peak) { out.push_back(r); continue; }
        double split_t = best * frame_s;
        double left = split_t - r.start_s;
        double right = r.start_s + r.dur_s - split_t;
        if (left < 0.55 * dit || right < 0.55 * dit) { out.push_back(r); continue; }
        double gap = std::min(0.9 * dit, std::max(0.45 * dit, 2.0 * frame_s));
        if (left + right <= gap + 0.8 * dit) { out.push_back(r); continue; }
        out.push_back({true, r.start_s, left - 0.5 * gap});
        out.push_back({false, r.start_s + left - 0.5 * gap, gap});
        out.push_back({true, r.start_s + left + 0.5 * gap, right - 0.5 * gap});
    }
    runs.swap(out);
}

// Decode pieces separated by long silences. Dropouts leave ~1 s gaps that
// chop characters; each remaining piece can still fit Morse on its own.
TimingResult decode_gap_pieces(const std::vector<Run>& runs, double frame_s, double gap_s) {
    TimingResult joined;
    std::string text, marked;
    int elements = 0, unknown = 0;
    double fit_sum = 0;
    int fit_n = 0;
    std::vector<double> wpms;
    std::vector<Run> piece;
    auto flush_piece = [&]() {
        if (piece.size() < 5) { piece.clear(); return; }
        std::vector<Run> kept;
        TimingResult t = decode_runs(piece, frame_s, &kept);
        if (!piece_ok(t)) {
            TimingResult best = t;
            for (int mode = 1; mode <= 3; ++mode) {
                auto trimmed = trim_piece_edge(piece, mode & 1, mode & 2);
                if (trimmed.size() < 5) continue;
                TimingResult t2 = decode_runs(trimmed, frame_s);
                if (piece_ok(t2) && (!piece_ok(best) || t2.elements > best.elements ||
                    (t2.elements == best.elements && t2.fit_error < best.fit_error)))
                    best = t2;
            }
            t = best;
        }
        if (piece_ok(t)) {
            if (!text.empty()) { text += ' '; marked += ' '; }
            text += t.text;
            marked += t.marked;
            elements += t.elements;
            unknown += t.unknown;
            fit_sum += t.fit_error * std::max(1, t.elements);
            fit_n += std::max(1, t.elements);
            if (t.wpm > 0) wpms.push_back(t.wpm);
        }
        piece.clear();
    };
    for (auto& r : runs) {
        if (!r.on && r.dur_s >= gap_s) {
            flush_piece();
            continue;
        }
        piece.push_back(r);
    }
    flush_piece();
    joined.text = text;
    joined.marked = marked;
    joined.elements = elements;
    joined.unknown = unknown;
    joined.fit_error = fit_n ? fit_sum / fit_n : 1e9;
    joined.wpm = wpms.empty() ? 0 : median(wpms);
    return joined;
}

// Split on absolute envelope level. Test dropouts attenuate the whole
// recording, so contrast stays high while the tone itself goes quiet.
TimingResult decode_level_segments(const Spectrogram& s, const Envelope& e) {
    TimingResult joined;
    const size_t n = e.p.size();
    if (n < 20) return joined;
    double keyed = percentile(e.p, 0.90);
    double floorp = percentile(e.p, 0.15);
    double thr = std::max(floorp * 4.0, keyed * 0.06);
    const size_t min_frames = std::max<size_t>(20, static_cast<size_t>(0.70 / s.frame_s));
    std::string text, marked;
    int elements = 0, unknown = 0;
    double fit_sum = 0;
    int fit_n = 0;
    std::vector<double> wpms;
    size_t i = 0;
    while (i < n) {
        while (i < n && e.p[i] < thr) ++i;
        if (i >= n) break;
        size_t j = i;
        size_t hang = 0;
        const size_t hang_max = std::max<size_t>(1, static_cast<size_t>(0.10 / s.frame_s));
        while (j < n && (e.p[j] >= thr || hang < hang_max)) {
            if (e.p[j] >= thr) hang = 0;
            else ++hang;
            ++j;
        }
        if (j - i >= min_frames) {
            Envelope sub;
            sub.p.assign(e.p.begin() + long(i), e.p.begin() + long(j));
            sub.track.assign(e.track.begin() + long(i), e.track.begin() + long(j));
            double contrast = 0;
            auto runs = envelope_to_runs(s, sub, contrast);
            TimingResult t = decode_runs(runs, s.frame_s);
            if (t.elements >= 3 && t.fit_error <= 0.13 && t.unknown * 3 <= t.elements && !t.text.empty()) {
                if (!text.empty()) { text += ' '; marked += ' '; }
                text += t.text;
                marked += t.marked;
                elements += t.elements;
                unknown += t.unknown;
                fit_sum += t.fit_error * std::max(1, t.elements);
                fit_n += std::max(1, t.elements);
                if (t.wpm > 0) wpms.push_back(t.wpm);
            }
        }
        i = std::max(j, i + 1);
    }
    joined.text = text;
    joined.marked = marked;
    joined.elements = elements;
    joined.unknown = unknown;
    joined.fit_error = fit_n ? fit_sum / fit_n : 1e9;
    joined.wpm = wpms.empty() ? 0 : median(wpms);
    return joined;
}

// Decode only the stretches where the tone is actually present. Fades and
// dropouts otherwise fill the gaps with noise keying and spoil the whole copy.
TimingResult decode_present_segments(const Spectrogram& s, const Envelope& e, double gate_db,
                                    double window_s = 1.5) {
    TimingResult joined;
    auto con = envelope_contrast(s, e);
    const size_t n = e.p.size();
    const size_t min_frames = std::max<size_t>(20, static_cast<size_t>(0.70 / s.frame_s));
    std::string text, marked;
    int elements = 0, unknown = 0;
    double fit_sum = 0;
    int fit_n = 0;
    std::vector<double> wpms;
    size_t i = 0;
    while (i < n) {
        while (i < n && con[i] < gate_db) ++i;
        if (i >= n) break;
        size_t j = i;
        size_t hang = 0;
        const size_t hang_max = std::max<size_t>(1, static_cast<size_t>(0.12 / s.frame_s));
        while (j < n && (con[j] >= gate_db || hang < hang_max)) {
            if (con[j] >= gate_db) hang = 0;
            else ++hang;
            ++j;
        }
        if (j - i >= min_frames) {
            Envelope sub;
            sub.p.assign(e.p.begin() + long(i), e.p.begin() + long(j));
            sub.track.assign(e.track.begin() + long(i), e.track.begin() + long(j));
            double contrast = 0;
            auto runs = envelope_to_runs(s, sub, contrast, 2.6, 0.0075, window_s);
            std::vector<Run> kept;
            TimingResult t = decode_runs(runs, s.frame_s, &kept);
            if (t.elements >= 3 && t.fit_error <= 0.13 && t.unknown * 3 <= t.elements && !t.text.empty()) {
                if (!text.empty()) { text += ' '; marked += ' '; }
                text += t.text;
                marked += t.marked;
                elements += t.elements;
                unknown += t.unknown;
                fit_sum += t.fit_error * std::max(1, t.elements);
                fit_n += std::max(1, t.elements);
                if (t.wpm > 0) wpms.push_back(t.wpm);
                joined.segments.insert(joined.segments.end(), t.segments.begin(), t.segments.end());
            }
        }
        i = j;
    }
    joined.text = text;
    joined.marked = marked;
    joined.elements = elements;
    joined.unknown = unknown;
    joined.fit_error = fit_n ? fit_sum / fit_n : 1e9;
    joined.wpm = wpms.empty() ? 0 : median(wpms);
    if (debug_on()) {
        double cmin = 1e9, cmax = -1e9, cmed = 0;
        if (!con.empty()) {
            cmin = *std::min_element(con.begin(), con.end());
            cmax = *std::max_element(con.begin(), con.end());
            cmed = median(con);
        }
        std::fprintf(stderr, "segments gate %.1f contrast min/med/max %.1f/%.1f/%.1f text '%s' fit %.3f el %d\n",
                     gate_db, cmin, cmed, cmax, joined.text.c_str(), joined.fit_error, joined.elements);
    }
    return joined;
}

bool marks_look_like_morse(const std::vector<Run>& runs) {
    std::vector<double> marks, gaps;
    for (size_t i = 0; i < runs.size(); ++i) {
        if (runs[i].on && runs[i].dur_s >= 0.015) marks.push_back(runs[i].dur_s);
        else if (!runs[i].on && i > 0 && i + 1 < runs.size()) gaps.push_back(runs[i].dur_s);
    }
    if (marks.size() < 12) return false;
    auto tm = two_means(marks);
    if (!tm.ok) return false;
    double ratio = tm.c_hi / std::max(tm.c_lo, 1e-9);
    if (ratio < 1.7 || ratio > 5.8) return false;
    int near = 0;
    for (double m : marks) {
        double a = std::fabs(m - tm.c_lo) / tm.c_lo;
        double b = std::fabs(m - tm.c_hi) / tm.c_hi;
        if (std::min(a, b) < 0.38) ++near;
    }
    if (near * 5 < int(marks.size()) * 4) return false;  // 80% near a cluster
    if (gaps.size() >= 6) {
        double g1 = percentile(gaps, 0.25);
        if (g1 <= 0) return false;
        double dit = tm.c_lo;
        if (g1 / dit > 2.4 || g1 / dit < 0.35) return false;
    }
    return true;
}

}  // namespace

DecodeResult decode_cw(const std::vector<float>& samples, int sample_rate, const DecoderOptions& opt) {
    DecodeResult out;
    out.duration_s = sample_rate > 0 ? double(samples.size()) / sample_rate : 0;
    if (sample_rate <= 0 || samples.size() < static_cast<size_t>(sample_rate / 4)) return out;

    Spectrogram s0 = make_spectrogram(samples, sample_rate);
    std::vector<float> audio = suppress_steady_carriers(samples, s0, opt);
    Spectrogram s = make_spectrogram(audio, sample_rate);
    auto chans = find_channels(s, opt);
    struct Cand {
        ChannelGuess guess;
        Envelope env;
        std::vector<Run> runs;
        double contrast = 0;
        bool ok = false;
        TimingResult timing;
    };
    std::vector<Cand> cands;
    for (auto& c : chans) {
        Cand cd;
        cd.guess = c;
        cd.env = channel_envelope(audio, s, c.freq);
        cd.runs = envelope_to_runs(s, cd.env, cd.contrast);
        cands.push_back(std::move(cd));
    }

    // Keying sidebands and spectral leakage of one strong signal look like
    // extra tones that switch on and off in exact sync with it. Drop a
    // candidate whose key-down pattern matches a stronger candidate's.
    std::vector<char> dup(cands.size(), 0);
    for (size_t i = 0; i < cands.size(); ++i) {
        for (size_t j = 0; j < cands.size(); ++j) {
            if (i == j || dup[j]) continue;
            if (cands[j].guess.activity_db <= cands[i].guess.activity_db) continue;
            double sim = keying_similarity(s, cands[i].env, cands[j].env);
            if (debug_on())
                std::fprintf(stderr, "similarity %.1f vs %.1f Hz: %.3f\n", cands[i].guess.freq,
                             cands[j].guess.freq, sim);
            if (sim > 0.6) { dup[i] = 1; break; }
        }
    }

    for (size_t ci = 0; ci < cands.size(); ++ci) {
        if (dup[ci]) continue;
        Cand& cd = cands[ci];
        auto& c = cd.guess;
        double contrast = cd.contrast;
        auto runs = cd.runs;
        const Envelope& e = cd.env;
        if (contrast < opt.squelch_db) continue;

        // Glitch removal: anything shorter than ~35% of a dit. Dit is not
        // known yet, so estimate it from raw on-runs first (robust enough).
        std::vector<double> ons;
        for (auto& r : runs) if (r.on) ons.push_back(r.dur_s);
        double rough = ons.empty() ? 0.05 : percentile(ons, 0.3);
        rough = std::clamp(rough, 0.015, 0.2);
        deglitch(runs, 0.35 * rough);
        // Slow CW with noise: the first pass can mistake spikes for the dit
        // length. If the spike-resistant dit is much longer, drop the spikes.
        double slow0 = slow_dit(runs);
        if (slow0 >= 0.14 && slow0 > 1.6 * rough) deglitch(runs, 0.35 * slow0);

        if (debug_on()) {
            std::fprintf(stderr, "runs for %.1f Hz contrast %.1f:", c.freq, contrast);
            for (auto& r : runs) std::fprintf(stderr, " %c%.0f", r.on ? 'M' : 'g', r.dur_s * 1000);
            std::fprintf(stderr, "\n");
        }
        TimingResult t = runs_to_text(runs, s.frame_s);
        // Noise clean-up passes: if the timing does not fit Morse well, short
        // noise spikes/dropouts are probably to blame. Try absorbing runs
        // shorter than a fraction of the estimated dit and keep the variant
        // whose timing fits Morse best.
        if (t.fit_error > 0.10) {
            double d = robust_dit(runs);
            double dslow = slow_dit(runs);
            std::vector<double> candidates;
            if (d > 0) candidates.push_back(0.45 * d);
            if (dslow > 0 && (d <= 0 || dslow > 1.6 * d)) candidates.push_back(0.50 * dslow);
            for (double ms : {20.0, 30.0, 45.0, 60.0}) candidates.push_back(ms / 1000.0);
            for (double thr : candidates) {
                double dguard = d;
                if (dslow > dguard) dguard = dslow;
                if (dguard > 0 && thr > 0.7 * dguard) continue;  // would eat real dits
                auto cleaned = runs;
                deglitch(cleaned, thr);
                TimingResult t2 = runs_to_text(cleaned, s.frame_s);
                if (debug_on())
                    std::fprintf(stderr, "cleanup: thr %.1f ms, fit %.3f -> %.3f\n", thr * 1000,
                                 t.fit_error, t2.fit_error);
                if (t2.fit_error + 0.005 < t.fit_error && t2.elements >= 3) {
                    t = t2;
                    runs = cleaned;
                }
            }
        }
        // Weak or slow signals can still be poorly sliced after the 65 Hz
        // envelope filter. Retry with a narrower filter when the first copy
        // does not fit Morse and the estimated speed leaves room to narrow.
        // Noise spikes can make the first speed look far too high; a
        // spike-resistant dit estimate is used so a weak 20 WPM signal still
        // gets the narrower retry.
        if (t.fit_error > 0.13 || t.elements < 8) {
            double wpm_guess = t.wpm;
            if (wpm_guess <= 0) {
                double d = robust_dit(runs);
                if (d > 0) wpm_guess = 1.2 / d;
            }
            double dslow = slow_dit(runs);
            if (dslow > 0) {
                double wslow = 1.2 / dslow;
                if (wpm_guess <= 0 || (wpm_guess > 36.0 && wslow < 32.0) ||
                    (t.fit_error > 0.18 && wslow + 4.0 < wpm_guess))
                    wpm_guess = wslow;
            }
            double denv = envelope_dit(cd.env, s.frame_s);
            if (denv > 0.035 && denv < 0.20) {
                double wenv = 1.2 / denv;
                if (wpm_guess <= 0 || wpm_guess > 36.0) wpm_guess = wenv;
            }
            if (wpm_guess > 0 && wpm_guess < 32.0) {
                double fc = wpm_guess <= 8.0 ? 30.0 : (wpm_guess <= 16.0 ? 36.0 : 45.0);
                Envelope env2 = channel_envelope(audio, s, c.freq, fc);
                double contrast2 = 0;
                auto runs2 = envelope_to_runs(s, env2, contrast2);
                std::vector<double> ons2;
                for (auto& r : runs2) if (r.on) ons2.push_back(r.dur_s);
                double rough2 = ons2.empty() ? 0.05 : percentile(ons2, 0.3);
                rough2 = std::clamp(rough2, 0.015, 0.2);
                deglitch(runs2, 0.35 * rough2);
                TimingResult t2 = runs_to_text(runs2, s.frame_s);
                if (t2.fit_error > 0.10) {
                    double d = robust_dit(runs2);
                    double dslow = slow_dit(runs2);
                    std::vector<double> thrs;
                    if (d > 0) thrs.push_back(0.45 * d);
                    if (dslow > 0 && (d <= 0 || dslow > 1.6 * d)) thrs.push_back(0.50 * dslow);
                    for (double ms : {20.0, 30.0, 45.0, 60.0}) thrs.push_back(ms / 1000.0);
                    for (double thr : thrs) {
                        double dguard = std::max(d, dslow);
                        if (dguard > 0 && thr > 0.7 * dguard) continue;
                        auto cleaned = runs2;
                        deglitch(cleaned, thr);
                        TimingResult t3 = runs_to_text(cleaned, s.frame_s);
                        if (t3.fit_error + 0.005 < t2.fit_error && t3.elements >= 3) {
                            t2 = t3;
                            runs2 = cleaned;
                        }
                    }
                }
                if (debug_on())
                    std::fprintf(stderr, "narrow retry %.1f Hz fc %.0f fit %.3f -> %.3f contrast %.1f\n",
                                 c.freq, fc, t.fit_error, t2.fit_error, contrast2);
                if (t2.elements >= 3 && t2.fit_error + 0.002 < t.fit_error) {
                    t = t2;
                    runs = runs2;
                    contrast = contrast2;
                    cd.env = std::move(env2);
                }
            }
        }
        // Still a poor fit: try a narrower filter, a stricter fade/dropout
        // gate, and decoding only the stretches where the tone is present.
        // These retries run only after the ordinary copy has already failed,
        // so a clean signal keeps the original path. A much weaker companion
        // of a strong station is usually a keying image; do not let a retry
        // turn that image into a second decode.
        bool weaker_image = false;
        for (size_t j = 0; j < cands.size(); ++j) {
            if (j == ci || dup[j]) continue;
            if (cands[j].guess.activity_db > c.activity_db + 8.0) weaker_image = true;
        }
        Envelope env_orig = cd.env;
        if (t.fit_error > 0.13 && !weaker_image) {
            double wpm_guess = t.wpm;
            if (wpm_guess <= 0) {
                double d = robust_dit(runs);
                if (d > 0) wpm_guess = 1.2 / d;
            }
            double dslow = slow_dit(runs);
            if (dslow > 0) {
                double wslow = 1.2 / dslow;
                if (wpm_guess <= 0 || (wpm_guess > 36.0 && wslow < 32.0) ||
                    (t.fit_error > 0.18 && wslow + 4.0 < wpm_guess))
                    wpm_guess = wslow;
            }
            double denv = envelope_dit(env_orig, s.frame_s);
            if (denv > 0.035 && denv < 0.20) {
                double wenv = 1.2 / denv;
                if (wpm_guess <= 0 || wpm_guess > 36.0) wpm_guess = wenv;
            }
            bool weakish = contrast < 15.0;
            Envelope env_weak;
            bool have_weak_env = false;
            if (wpm_guess <= 0 || wpm_guess < 28.0 || weakish) {
                for (double fc : {32.0, 28.0}) {
                    for (int smooth : {0, 3, 4, 5, 6, 8}) {
                    if (smooth && contrast >= 15.0) continue;
                    Envelope env2 = channel_envelope(audio, s, c.freq, fc);
                    if (smooth) smooth_envelope(env2, smooth);
                    double contrast2 = 0;
                    auto runs2 = envelope_to_runs(s, env2, contrast2, 2.6, smooth ? 0.0125 : 0.0075);
                    std::vector<Run> kept;
                    TimingResult t2 = decode_runs(runs2, s.frame_s, &kept);
                    if (t2.fit_error > 0.13 && t2.wpm >= 8.0 && t2.wpm <= 32.0) {
                        double dit = 1.2 / t2.wpm;
                        auto cleaned = kept.empty() ? runs2 : kept;
                        deglitch(cleaned, 0.40 * dit);
                        TimingResult t3 = runs_to_text(cleaned, s.frame_s);
                        if (t3.elements >= 3 && t3.fit_error + 0.002 < t2.fit_error) {
                            t2 = t3;
                            kept = cleaned;
                        }
                    }
                    if (debug_on()) {
                        std::fprintf(stderr, "weak retry %.1f Hz fc %.0f smooth %d fit %.3f -> %.3f wpm %.1f text '%s'\n",
                                     c.freq, fc, smooth, t.fit_error, t2.fit_error, t2.wpm, t2.text.c_str());
                    }
                    if (t2.elements >= 3 && t2.wpm >= 6.0 && t2.wpm <= 40.0 &&
                        t2.fit_error + 0.002 < t.fit_error) {
                        t = t2;
                        runs = kept;
                        contrast = contrast2;
                        env_weak = env2;
                        have_weak_env = true;
                        // Keep the unsmoothed envelope for later fade/dropout
                        // splits unless this retry already fits Morse.
                        if (t2.fit_error <= 0.13) cd.env = env2;
                    }
                    if (t.fit_error <= 0.13) break;
                    }
                    if (t.fit_error <= 0.13) break;
                }
            }
            // If a weak retry found a plausible speed but the copy still does
            // not fit Morse, integrate the envelope over about half a dit.
            if (t.fit_error > 0.13 && t.wpm >= 8.0 && t.wpm <= 28.0 && contrast < 15.0) {
                double dit = 1.2 / t.wpm;
                int half = std::max(3, int(std::lround(0.28 * dit / s.frame_s)));
                for (double fc : {32.0, 28.0, 24.0}) {
                    Envelope env2 = channel_envelope(audio, s, c.freq, fc);
                    smooth_envelope(env2, half);
                    double contrast2 = 0;
                    auto runs2 = envelope_to_runs(s, env2, contrast2, 2.6, 0.0125);
                    std::vector<Run> kept;
                    TimingResult t2 = decode_runs(runs2, s.frame_s, &kept);
                    if (t2.fit_error > 0.13 && t2.wpm >= 8.0 && t2.wpm <= 32.0) {
                        auto cleaned = kept.empty() ? runs2 : kept;
                        deglitch(cleaned, 0.40 * (1.2 / t2.wpm));
                        TimingResult t3 = runs_to_text(cleaned, s.frame_s);
                        if (t3.elements >= 3 && t3.fit_error + 0.002 < t2.fit_error) {
                            t2 = t3;
                            kept = cleaned;
                        }
                    }
                    if (debug_on())
                        std::fprintf(stderr, "matched retry %.1f Hz fc %.0f half %d fit %.3f -> %.3f text '%s'\n",
                                     c.freq, fc, half, t.fit_error, t2.fit_error, t2.text.c_str());
                    if (t2.elements >= 3 && t2.wpm >= 6.0 && t2.wpm <= 40.0 &&
                        t2.fit_error + 0.002 < t.fit_error) {
                        t = t2;
                        runs = kept;
                        contrast = contrast2;
                        env_weak = env2;
                        have_weak_env = true;
                        if (t2.fit_error <= 0.13) cd.env = env2;
                    }
                    if (t.fit_error <= 0.13) break;
                }
            }
            // A weak copy can sit just above the ordinary fit limit while
            // still being a readable Morse message. Try a little more
            // clean-up, but keep the same 0.13 acceptance limit.
            if (t.fit_error > 0.13 && t.fit_error <= 0.18 && contrast < 15.0 &&
                t.wpm >= 8.0 && t.wpm <= 32.0 && t.elements >= 16 &&
                t.unknown * 6 <= t.elements) {
                double dit = 1.2 / t.wpm;
                std::vector<double> thrs = {0.30 * dit, 0.40 * dit, 0.50 * dit, 0.022, 0.028, 0.035};
                for (double thr : thrs) {
                    if (thr > 0.65 * dit) continue;
                    auto cleaned = runs;
                    deglitch(cleaned, thr);
                    TimingResult t2 = runs_to_text(cleaned, s.frame_s);
                    if (debug_on())
                        std::fprintf(stderr, "near-miss cleanup %.1f Hz thr %.1f ms fit %.3f -> %.3f text '%s'\n",
                                     c.freq, thr * 1000, t.fit_error, t2.fit_error, t2.text.c_str());
                    if (t2.elements >= 12 && t2.fit_error + 0.002 < t.fit_error &&
                        t2.unknown * 6 <= t2.elements) {
                        t = t2;
                        runs = cleaned;
                    }
                    if (t.fit_error <= 0.13) break;
                }
                if (t.fit_error > 0.13 && have_weak_env) {
                    auto split = runs;
                    split_long_marks(split, env_weak, s.frame_s, 1.2 / std::max(t.wpm, 8.0));
                    TimingResult ts = runs_to_text(split, s.frame_s);
                    if (debug_on())
                        std::fprintf(stderr, "near-miss split %.1f Hz fit %.3f -> %.3f text '%s'\n",
                                     c.freq, t.fit_error, ts.fit_error, ts.text.c_str());
                    if (ts.elements >= 12 && ts.fit_error + 0.0005 < t.fit_error &&
                        ts.unknown * 6 <= ts.elements) {
                        t = ts;
                        runs = split;
                    }
                }
                if (t.fit_error > 0.13 && have_weak_env) {
                    for (double gate : {2.2, 3.0, 3.6}) {
                        double contrast2 = 0;
                        auto runs2 = envelope_to_runs(s, env_weak, contrast2, gate, 0.0125);
                        std::vector<Run> kept;
                        TimingResult t2 = decode_runs(runs2, s.frame_s, &kept);
                        if (debug_on())
                            std::fprintf(stderr, "near-miss gate %.1f Hz gate %.1f fit %.3f -> %.3f text '%s'\n",
                                         c.freq, gate, t.fit_error, t2.fit_error, t2.text.c_str());
                        if (t2.elements >= 12 && t2.fit_error + 0.002 < t.fit_error &&
                            t2.unknown * 6 <= t2.elements) {
                            t = t2;
                            runs = kept;
                            contrast = contrast2;
                        }
                        if (t.fit_error <= 0.13) break;
                    }
                }
            }
            if (t.fit_error > 0.13) {
                for (double gate : {4.2, 5.5, 7.0}) {
                    double contrast2 = 0;
                    auto runs2 = envelope_to_runs(s, cd.env, contrast2, gate);
                    std::vector<Run> kept;
                    TimingResult t2 = decode_runs(runs2, s.frame_s, &kept);
                    if (debug_on())
                        std::fprintf(stderr, "gate retry %.1f Hz gate %.1f fit %.3f -> %.3f\n",
                                     c.freq, gate, t.fit_error, t2.fit_error);
                    if (t2.elements >= 3 && t2.fit_error + 0.002 < t.fit_error) {
                        t = t2;
                        runs = kept;
                        contrast = contrast2;
                    }
                    if (t.fit_error <= 0.13) break;
                }
            }
            // Dropouts leave long silences. Decode those pieces before the
            // fade splitter, which can otherwise keep only a few fragments.
            {
                double dit_est = t.wpm > 0 ? 1.2 / t.wpm : 0.06;
                double dropout_gap = std::max(0.80, 9.0 * dit_est);
                if (t.fit_error > 0.13 && has_long_gap(runs, dropout_gap)) {
                    TimingResult t2 = decode_gap_pieces(runs, s.frame_s, dropout_gap);
                    if (debug_on())
                        std::fprintf(stderr, "gap pieces %.1f Hz fit %.3f text '%s'\n",
                                     c.freq, t2.fit_error, t2.text.c_str());
                    if (t2.elements >= 6 && t2.fit_error <= 0.13)
                        t = t2;
                }
            }
            // Uneven hand timing can sit just above the strict fit limit while
            // still being a continuous, readable copy. Do not replace that
            // copy with fade/dropout fragments.
            bool keep_hand = t.fit_error <= 0.175 && contrast >= 16.0 &&
                             t.unknown * 8 <= t.elements && t.elements >= 16 &&
                             !has_long_gap(runs, 0.85) && marks_look_like_morse(runs);
            // A long weak copy that is only a little above the fit limit is
            // more useful than a short fragment. Keep it for the later
            // guarded acceptance check.
            bool keep_weak = t.fit_error <= 0.155 && contrast < 15.0 &&
                             t.unknown * 8 <= t.elements && t.elements >= 28 &&
                             t.wpm >= 8.0 && t.wpm <= 32.0 &&
                             !has_long_gap(runs, 0.85) && marks_look_like_morse(runs);
            TimingResult kept_weak = t;
            auto kept_weak_runs = runs;
            if (t.fit_error > 0.13 && !keep_hand && !keep_weak) {
                cd.env = env_orig;
                TimingResult best;
                best.fit_error = 1e9;
                auto consider = [&](const TimingResult& t2) {
                    if (t2.elements >= 6 && t2.fit_error <= 0.13 && t2.elements > best.elements)
                        best = t2;
                };
                TimingResult tlev = decode_level_segments(s, cd.env);
                if (debug_on())
                    std::fprintf(stderr, "level segments %.1f Hz fit %.3f text '%s'\n",
                                 c.freq, tlev.fit_error, tlev.text.c_str());
                consider(tlev);
                for (double gate : {8.0, 11.0, 14.0, 17.0}) {
                    TimingResult t2 = decode_present_segments(s, cd.env, gate);
                    if (debug_on())
                        std::fprintf(stderr, "segment retry %.1f Hz gate %.1f fit %.3f text '%s'\n",
                                     c.freq, gate, t2.fit_error, t2.text.c_str());
                    consider(t2);
                }
                if (have_weak_env) {
                    TimingResult tlevw = decode_level_segments(s, env_weak);
                    consider(tlevw);
                    for (double gate : {6.0, 8.0, 11.0}) {
                        TimingResult t2 = decode_present_segments(s, env_weak, gate);
                        if (debug_on())
                            std::fprintf(stderr, "weak segments %.1f Hz gate %.1f fit %.3f text '%s'\n",
                                         c.freq, gate, t2.fit_error, t2.text.c_str());
                        consider(t2);
                    }
                }
                if (best.elements >= 6) t = best;
            }
            if (keep_weak && (t.fit_error > 0.13 || t.elements < kept_weak.elements)) {
                t = kept_weak;
                runs = kept_weak_runs;
            }
        }
        if (t.elements < 3) continue;
        // Reject junk: mostly undecodable patterns.
        if (t.unknown * 3 > t.elements) continue;

        bool uneven_hand = false;
        if (t.fit_error > 0.13 && t.fit_error <= 0.175 && contrast >= 16.0 &&
            t.unknown * 8 <= t.elements && t.wpm >= 8.0 && t.wpm <= 40.0 &&
            t.elements >= 16 && !has_long_gap(runs, 0.85) && marks_look_like_morse(runs)) {
            // A weaker copy of a much stronger station is usually a keying
            // image, not a second operator. Keep the strict fit limit there.
            bool stronger_nearby = false;
            for (size_t j = 0; j < cands.size(); ++j) {
                if (j == ci || dup[j]) continue;
                if (cands[j].guess.activity_db > c.activity_db + 10.0) stronger_nearby = true;
            }
            uneven_hand = !stronger_nearby;
        }
        // A weak but readable copy can sit just above 0.13 because noise
        // stretches a few elements. Accept it only when the marks still look
        // like Morse, the copy is long, and this is not a weaker image of
        // another station. The ordinary 0.13 limit is unchanged for every
        // other copy.
        bool weak_readable = false;
        if (t.fit_error > 0.13 && t.fit_error <= 0.155 && contrast < 15.0 &&
            t.unknown * 8 <= t.elements && t.wpm >= 8.0 && t.wpm <= 32.0 &&
            t.elements >= 28 && !has_long_gap(runs, 0.85) && marks_look_like_morse(runs)) {
            bool stronger_nearby = false;
            bool strongest = true;
            for (size_t j = 0; j < cands.size(); ++j) {
                if (j == ci || dup[j]) continue;
                if (cands[j].guess.activity_db > c.activity_db + 6.0) stronger_nearby = true;
                if (cands[j].guess.activity_db > c.activity_db) strongest = false;
            }
            weak_readable = strongest && !stronger_nearby;
        }
        if (t.fit_error > 0.13 && !uneven_hand && !weak_readable) {
            if (debug_on()) std::fprintf(stderr, "reject %.1f Hz: fit %.3f text '%s'\n", c.freq, t.fit_error, t.text.c_str());
            continue;
        }
        if (weak_readable && debug_on())
            std::fprintf(stderr, "accept weak readable %.1f Hz: fit %.3f text '%s'\n",
                         c.freq, t.fit_error, t.text.c_str());
        if (uneven_hand && debug_on())
            std::fprintf(stderr, "accept uneven hand %.1f Hz: fit %.3f text '%s'\n",
                         c.freq, t.fit_error, t.text.c_str());

        DecodedChannel dc;
        dc.text = t.text;
        dc.marked_text = t.marked;
        dc.wpm = t.wpm;
        dc.snr_db = contrast;
        dc.segments = t.segments;
        // Tone estimate: median refined frequency over key-down frames.
        std::vector<double> fr;
        for (auto& r : runs) {
            if (!r.on) continue;
            size_t f0 = static_cast<size_t>(r.start_s / s.frame_s);
            size_t f1 = std::min(s.frames, static_cast<size_t>((r.start_s + r.dur_s) / s.frame_s) + 1);
            for (size_t f = f0; f < f1 && f < s.frames; ++f) fr.push_back(e.track[f]);
        }
        dc.tone_hz = fr.empty() ? c.freq : median(fr);
        out.channels.push_back(dc);
    }
    std::sort(out.channels.begin(), out.channels.end(),
              [](auto& a, auto& b) { return a.tone_hz < b.tone_hz; });
    return out;
}

}  // namespace dcw
