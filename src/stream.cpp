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

#include "stream.hpp"

#include "fft.hpp"

#include <algorithm>
#include <cmath>
#include <complex>
#include <chrono>
#include <cstdlib>
#include <cstdio>

namespace dcw {

namespace {

bool sdebug() {
    static int v = std::getenv("DCW_STREAM_DEBUG") ? 1 : 0;
    return v;
}

double dit_seconds(double wpm) { return 1.2 / std::clamp(wpm, 4.0, 70.0); }

std::string trim(std::string s) {
    while (!s.empty() && s.front() == ' ') s.erase(s.begin());
    while (!s.empty() && s.back() == ' ') s.pop_back();
    return s;
}

// Narrow-band envelope of one tone: mix to baseband, low-pass, take power.
// Sampled once per step samples.
struct ToneEnvelope {
    std::vector<float> p;     // power per frame
    double frame_s = 0;
    double t0_s = 0;          // stream time of frame 0
};

ToneEnvelope tone_envelope(const std::vector<float>& x, int rate, double freq, int step,
                           double t0_s) {
    ToneEnvelope e;
    e.frame_s = double(step) / rate;
    e.t0_s = t0_s;
    const size_t n = x.size();
    std::vector<float> bi(n), bq(n);
    const double w = 2 * M_PI * freq / rate;
    for (size_t i = 0; i < n; ++i) {
        bi[i] = static_cast<float>(x[i] * std::cos(w * i));
        bq[i] = static_cast<float>(-x[i] * std::sin(w * i));
    }
    // Windowed-sinc low-pass, cutoff 65 Hz, length 4/65 s (as in the decoder).
    const double fc = 65.0;
    size_t L = static_cast<size_t>(4.0 * rate / fc) | 1;
    std::vector<double> h(L);
    double sum = 0;
    for (size_t i = 0; i < L; ++i) {
        double k = double(i) - double(L - 1) / 2;
        double sinc = k == 0 ? 2 * fc / rate : std::sin(2 * M_PI * fc / rate * k) / (M_PI * k);
        h[i] = sinc * (0.54 - 0.46 * std::cos(2 * M_PI * i / (L - 1)));
        sum += h[i];
    }
    for (auto& v : h) v /= sum;
    const long half = long(L / 2);
    for (size_t i = 0; i < n; i += size_t(step)) {
        double ai = 0, aq = 0;
        long lo = std::max(0L, long(i) - half), hi = std::min(long(n) - 1, long(i) + half);
        for (long j = lo; j <= hi; ++j) {
            double hv = h[j - long(i) + half];
            ai += hv * bi[j];
            aq += hv * bq[j];
        }
        e.p.push_back(static_cast<float>(ai * ai + aq * aq));
    }
    return e;
}

template <typename T>
T pct(std::vector<T> v, double p) {
    if (v.empty()) return T(0);
    size_t k = std::min(v.size() - 1, size_t(p * (v.size() - 1) + 0.5));
    std::nth_element(v.begin(), v.begin() + k, v.end());
    return v[k];
}

struct Activity {
    double first_on_s = -1;   // stream time of first key-down
    double last_on_s = -1;    // stream time of end of last key-down
    bool on_now = false;
};

// Slice a tone envelope into key-down / key-up with global percentiles.
Activity tone_activity(const ToneEnvelope& e) {
    Activity a;
    if (e.p.size() < 5) return a;
    // Smooth over ~10 ms.
    size_t sm = std::max<size_t>(1, size_t(std::lround(0.010 / e.frame_s)));
    std::vector<float> p(e.p.size());
    for (size_t i = 0; i < e.p.size(); ++i) {
        double s = 0; size_t c = 0;
        for (size_t j = i >= sm ? i - sm : 0; j <= std::min(e.p.size() - 1, i + sm); ++j) { s += e.p[j]; ++c; }
        p[i] = float(s / c);
    }
    float lo = pct(p, 0.15), hi = pct(p, 0.90);
    if (hi <= 0) return a;
    double contrast_db = 10 * std::log10((double(hi) + 1e-20) / (double(lo) + 1e-20));
    if (contrast_db < 5.0) return a;  // no keyed tone here any more
    float thr_on = float(lo + 0.45 * (hi - lo));
    float thr_off = float(lo + 0.30 * (hi - lo));
    bool on = false;
    for (size_t i = 0; i < p.size(); ++i) {
        double t = e.t0_s + i * e.frame_s;
        if (!on && p[i] > thr_on) {
            on = true;
            if (a.first_on_s < 0) a.first_on_s = t;
        } else if (on && p[i] < thr_off) {
            on = false;
            a.last_on_s = t;
        }
        if (on) a.last_on_s = t + e.frame_s;
    }
    a.on_now = on;
    return a;
}

}  // namespace

// ---------------------------------------------------------------------------
// Streaming resampler to 8 kHz: windowed-sinc low-pass (cutoff 3.4 kHz) and
// linear interpolation, keeping filter state across chunks.
class Resampler {
public:
    Resampler(int in_rate, int out_rate) : in_rate_(in_rate), out_rate_(out_rate) {
        step_ = double(in_rate) / out_rate;
        int half = 16 * int(std::ceil(step_));
        int L = 2 * half + 1;
        double fc = 3400.0 / in_rate;  // cycles/sample
        h_.resize(size_t(L));
        double sum = 0;
        for (int i = 0; i < L; ++i) {
            double k = i - half;
            double sinc = k == 0 ? 2 * fc : std::sin(2 * M_PI * fc * k) / (M_PI * k);
            double wnd = 0.5 - 0.5 * std::cos(2 * M_PI * i / (L - 1));
            h_[size_t(i)] = sinc * wnd;
            sum += h_[size_t(i)];
        }
        for (auto& v : h_) v /= sum;
        half_ = half;
        // Start with the filter centred on sample 0 (history zero padded).
        hist_.assign(size_t(L), 0.0f);
        next_in_ = 0;  // absolute input index of next sample
        pos_ = 0.0;    // next output position in input samples
    }

    void feed(const float* x, size_t n, std::vector<float>& out) {
        for (size_t i = 0; i < n; ++i) {
            hist_.push_back(x[i]);
            ++next_in_;
            // Filtered value for input index j is available once j + half has arrived.
            while (true) {
                long j = long(std::floor(pos_));
                long need = j + 1 + half_;  // need filtered j and j+1
                if (need >= next_in_) break;
                double a = filtered(j), b = filtered(j + 1);
                double f = pos_ - double(j);
                out.push_back(float(a + (b - a) * f));
                pos_ += step_;
            }
            // drop history no longer needed
            long keep_from = long(std::floor(pos_)) - half_ - 1;
            long hist_start = next_in_ - long(hist_.size());
            if (keep_from - hist_start > 4096) {
                hist_.erase(hist_.begin(), hist_.begin() + (keep_from - hist_start));
                hist_start_ = keep_from;
            }
        }
    }

private:
    double filtered(long j) const {
        long hist_start = next_in_ - long(hist_.size());
        double acc = 0;
        for (long k = -half_; k <= half_; ++k) {
            long idx = j + k;
            if (idx < 0) continue;
            long h = idx - hist_start;
            if (h < 0 || h >= long(hist_.size())) continue;
            acc += h_[size_t(k + half_)] * hist_[size_t(h)];
        }
        return acc;
    }
    int in_rate_, out_rate_;
    double step_ = 1;
    int half_ = 0;
    std::vector<double> h_;
    std::vector<float> hist_;
    long next_in_ = 0;
    long hist_start_ = 0;
    double pos_ = 0;
};

// ---------------------------------------------------------------------------
struct StreamDecoder::Impl {
    struct Track {
        int id = 0;
        double tone = 0;
        double wpm = 15;
        double snr = 0;
        std::string text;
        std::string marked;
        double start_s = 0;
        double last_on_s = 0;
        bool sending = false;
        double reported_until_s = -1;  // suppress re-decode of an already reported burst
    };

    int rate;
    int prate;                // internal processing rate
    std::unique_ptr<Resampler> rs;
    StreamOptions opt;
    std::vector<float> buf;
    int64_t buf_start = 0;    // absolute sample index of buf[0]
    int64_t total = 0;        // absolute samples fed
    int64_t next_update = 0;  // absolute sample index of next decode
    std::vector<Track> tracks;
    int next_id = 1;

    Impl(int r, const StreamOptions& o) : rate(r), prate(r > 12000 ? 8000 : r), opt(o) {
        if (prate != rate) rs = std::make_unique<Resampler>(rate, prate);
        next_update = int64_t(opt.update_interval_s * prate);
        cur_interval = opt.update_interval_s;
    }
    double cur_interval = 0.5;

    double t_of(int64_t abs) const { return double(abs) / prate; }
    double buf_t0() const { return t_of(buf_start); }
    double now() const { return t_of(total); }

    Activity activity(double tone) const {
        int step = std::max(1, prate / 400);  // 2.5 ms frames
        ToneEnvelope e = tone_envelope(buf, prate, tone, step, buf_t0());
        return tone_activity(e);
    }

    Burst make_burst(const Track& tr) const {
        Burst b;
        b.id = tr.id;
        b.tone_hz = tr.tone;
        b.wpm = tr.wpm;
        b.snr_db = tr.snr;
        b.start_s = tr.start_s;
        b.end_s = tr.last_on_s;
        b.raw_text = trim(tr.text);
        b.marked_text = trim(tr.marked.empty() ? tr.text : tr.marked);
        return b;
    }

    // Decode the rolling buffer and update tracks. Appends bursts closed.
    void update(std::vector<Burst>& completed, bool& changed) {
        DecodeResult r = decode_cw(buf, prate, opt.decoder);

        struct Seen { double tone, wpm, snr; std::string text; std::string marked; };
        std::vector<Seen> seen;
        for (const auto& c : r.channels) seen.push_back({c.tone_hz, c.wpm, c.snr_db, c.text, c.marked_text});

        for (const auto& s : seen) {
            // Find the closest track within 60 Hz.
            Track* best = nullptr;
            double bd = 60.0;
            for (auto& t : tracks) {
                double d = std::fabs(t.tone - s.tone);
                if (d < bd) { bd = d; best = &t; }
            }
            if (best) {
                if (best->reported_until_s >= 0) {
                    Activity a = activity(s.tone);
                    if (a.first_on_s >= 0 && a.first_on_s > best->reported_until_s + 0.05) {
                        // New keying on this tone after the reported burst.
                        best->reported_until_s = -1;
                        best->id = next_id++;
                        best->text = trim(s.text);
                        best->marked = trim(s.marked);
                        best->wpm = s.wpm > 0 ? s.wpm : best->wpm;
                        best->snr = s.snr;
                        best->start_s = a.first_on_s;
                        best->last_on_s = a.last_on_s >= 0 ? a.last_on_s : now();
                        best->sending = a.on_now;
                        changed = true;
                    }
                    continue;
                }
                std::string nt = trim(s.text);
                if (nt != best->text) changed = true;
                best->text = nt;
                best->marked = trim(s.marked);
                best->tone = 0.7 * best->tone + 0.3 * s.tone;
                if (s.wpm > 0) best->wpm = s.wpm;
                best->snr = s.snr;
                continue;
            }
            Activity a = activity(s.tone);
            if (sdebug())
                std::fprintf(stderr, "[stream %.2f] new %.1f Hz '%s' first_on %.2f last_on %.2f\n", now(),
                             s.tone, s.text.c_str(), a.first_on_s, a.last_on_s);
            Track t;
            t.id = next_id++;
            t.tone = s.tone;
            t.wpm = s.wpm > 0 ? s.wpm : 15;
            t.snr = s.snr;
            t.text = trim(s.text);
            t.marked = trim(s.marked);
            t.start_s = a.first_on_s >= 0 ? a.first_on_s : buf_t0();
            t.last_on_s = a.last_on_s >= 0 ? a.last_on_s : now();
            t.sending = a.on_now;
            tracks.push_back(t);
            changed = true;
        }

        // Activity and burst closing.
        std::vector<Track> keep;
        for (auto& t : tracks) {
            if (t.reported_until_s >= 0) {
                // Placeholder kept until the old burst audio leaves the buffer.
                if (t.reported_until_s > buf_t0() - 0.5) keep.push_back(t);
                continue;
            }
            Activity a = activity(t.tone);
            if (a.last_on_s >= 0) t.last_on_s = std::max(t.last_on_s, a.last_on_s);
            t.sending = a.on_now;
            double gap = std::max(opt.burst_gap_s, opt.burst_gap_dits * dit_seconds(t.wpm));
            double silent = now() - t.last_on_s;
            bool too_long = (now() - t.start_s) > opt.max_window_s && !a.on_now && silent > 0.3;
            if (sdebug())
                std::fprintf(stderr, "[stream %.2f] track %d %.1f Hz '%s' last_on %.2f silent %.2f gap %.2f\n",
                             now(), t.id, t.tone, t.text.c_str(), t.last_on_s, silent, gap);
            if ((silent >= gap && !a.on_now) || too_long) {
                Burst b = make_burst(t);
                if (!b.raw_text.empty()) completed.push_back(b);
                changed = true;
                Track ph = t;
                ph.reported_until_s = t.last_on_s;
                ph.text.clear();
                keep.push_back(ph);
                continue;
            }
            keep.push_back(t);
        }
        tracks.swap(keep);

        // Trim the buffer: keep from a little before the earliest open burst.
        double keep_from = now() - opt.overlap_s;
        bool any_open = false;
        double earliest = 1e18;
        for (auto& t : tracks) {
            if (t.reported_until_s >= 0) continue;
            any_open = true;
            earliest = std::min(earliest, t.start_s);
        }
        if (any_open) {
            keep_from = std::min(keep_from, earliest - opt.overlap_s);
            keep_from = std::max(keep_from, now() - opt.max_window_s - 5.0);
        } else {
            keep_from = now() - 6.0;
        }
        int64_t kf = int64_t(std::floor(keep_from * prate));
        if (kf > buf_start) {
            size_t drop = size_t(std::min<int64_t>(kf - buf_start, int64_t(buf.size())));
            buf.erase(buf.begin(), buf.begin() + long(drop));
            buf_start += int64_t(drop);
        }
    }

    std::vector<LiveChannel> live() const {
        std::vector<LiveChannel> v;
        for (auto& t : tracks) {
            if (t.reported_until_s >= 0) continue;
            LiveChannel l;
            l.id = t.id;
            l.tone_hz = t.tone;
            l.wpm = t.wpm;
            l.snr_db = t.snr;
            l.start_s = t.start_s;
            l.text = trim(t.text);
            l.marked = trim(t.marked.empty() ? t.text : t.marked);
            l.sending = t.sending;
            v.push_back(l);
        }
        std::sort(v.begin(), v.end(), [](auto& a, auto& b) { return a.tone_hz < b.tone_hz; });
        return v;
    }
};

StreamDecoder::StreamDecoder(int sample_rate, const StreamOptions& opt)
    : impl_(std::make_unique<Impl>(sample_rate, opt)) {}
StreamDecoder::~StreamDecoder() = default;
int StreamDecoder::sample_rate() const { return impl_->prate; }
double StreamDecoder::now_s() const { return impl_->now(); }

StreamUpdate StreamDecoder::feed(const float* samples, size_t n) {
    Impl& m = *impl_;
    if (m.rs) {
        std::vector<float> rs;
        rs.reserve(n / 2 + 8);
        m.rs->feed(samples, n, rs);
        return feed_native(rs.data(), rs.size());
    }
    return feed_native(samples, n);
}

StreamUpdate StreamDecoder::feed_native(const float* samples, size_t n) {
    Impl& m = *impl_;
    StreamUpdate u;
    size_t pos = 0;
    while (pos < n) {
        int64_t until = m.next_update - m.total;
        size_t take = size_t(std::min<int64_t>(int64_t(n - pos), std::max<int64_t>(until, 1)));
        m.buf.insert(m.buf.end(), samples + pos, samples + pos + take);
        m.total += int64_t(take);
        pos += take;
        if (m.total >= m.next_update) {
            auto t0 = std::chrono::steady_clock::now();
            bool changed = false;
            m.update(u.completed, changed);
            u.changed = u.changed || changed;
            double spent = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
            // Keep decoding below ~50% of real time: if an update takes long
            // (long buffer, slow CPU), decode less often, up to every 3 s.
            double iv = std::clamp(spent * 2.0, m.opt.update_interval_s, 3.0);
            m.cur_interval = 0.5 * m.cur_interval + 0.5 * iv;
            m.next_update += int64_t(std::max(1.0, m.cur_interval * m.prate));
        }
    }
    u.live = m.live();
    u.now_s = m.now();
    return u;
}

std::vector<Burst> StreamDecoder::finish() {
    Impl& m = *impl_;
    std::vector<Burst> out;
    bool changed = false;
    if (m.buf.size() >= size_t(m.prate / 4)) m.update(out, changed);
    for (auto& t : m.tracks) {
        if (t.reported_until_s >= 0) continue;
        Burst b = m.make_burst(t);
        if (!b.raw_text.empty()) out.push_back(b);
    }
    m.tracks.clear();
    return out;
}

// ---------------------------------------------------------------------------
// Waterfall
// ---------------------------------------------------------------------------
struct Waterfall::Impl {
    int rate;
    WaterfallOptions opt;
    size_t win = 0, nfft = 0, hop = 0;
    std::vector<float> window;
    double wsum = 0;
    std::unique_ptr<Fft> fft;
    std::vector<float> hist;
    int64_t hist_start = 0;
    int64_t total = 0;
    int64_t next_frame = 0;      // absolute index of start of next window
    int bins = 0;
    std::vector<std::pair<int, int>> bin_src;

    Impl(int r, const WaterfallOptions& o) : rate(r), opt(o) {
        win = 1;
        while (win < size_t(opt.window_s * rate)) win <<= 1;
        nfft = win * 2;
        hop = std::max<size_t>(1, size_t(std::lround(rate / opt.rows_per_s)));
        window.resize(win);
        for (size_t i = 0; i < win; ++i) {
            window[i] = float(0.5 - 0.5 * std::cos(2 * M_PI * i / win));
            wsum += window[i];
        }
        fft = std::make_unique<Fft>(nfft);
        bins = std::max(16, opt.bins);
        double src_bin_hz = double(rate) / nfft;
        double out_bin_hz = opt.max_freq_hz / bins;
        for (int b = 0; b < bins; ++b) {
            double f0 = b * out_bin_hz, f1 = (b + 1) * out_bin_hz;
            int s0 = int(std::floor(f0 / src_bin_hz)), s1 = int(std::ceil(f1 / src_bin_hz));
            bin_src.push_back({s0, std::max(s0, s1)});
        }
    }
};

Waterfall::Waterfall(int sample_rate, const WaterfallOptions& opt)
    : impl_(std::make_unique<Impl>(sample_rate, opt)) {}
Waterfall::~Waterfall() = default;
int Waterfall::bins() const { return impl_->bins; }
double Waterfall::bin_hz() const { return impl_->opt.max_freq_hz / impl_->bins; }

void Waterfall::feed(const float* samples, size_t n, std::vector<Row>& rows_out) {
    Impl& m = *impl_;
    m.hist.insert(m.hist.end(), samples, samples + n);
    m.total += int64_t(n);
    std::vector<std::complex<float>> buf(m.nfft);
    size_t src_bins = m.nfft / 2 + 1;
    while (m.next_frame + int64_t(m.win) <= m.total) {
        size_t off = size_t(m.next_frame - m.hist_start);
        std::fill(buf.begin(), buf.end(), std::complex<float>(0, 0));
        for (size_t i = 0; i < m.win; ++i) buf[i] = m.hist[off + i] * m.window[i];
        m.fft->forward(buf);
        Row row;
        row.t_s = double(m.next_frame + int64_t(m.win / 2)) / m.rate;
        row.db.resize(size_t(m.bins));
        for (int b = 0; b < m.bins; ++b) {
            auto [s0, s1] = m.bin_src[size_t(b)];
            double best = 0;
            if (s1 - s0 <= 1) {
                double f = (b + 0.5) * m.opt.max_freq_hz / m.bins / (double(m.rate) / m.nfft);
                int i0 = std::clamp(int(std::floor(f)), 0, int(src_bins) - 1);
                int i1 = std::min(i0 + 1, int(src_bins) - 1);
                double fr = std::clamp(f - i0, 0.0, 1.0);
                double a0 = std::norm(buf[size_t(i0)]), a1 = std::norm(buf[size_t(i1)]);
                best = a0 + (a1 - a0) * fr;
            } else {
                for (int s = s0; s < s1 && s < int(src_bins); ++s) best = std::max(best, double(std::norm(buf[size_t(s)])));
            }
            double mag = std::sqrt(best) * 2.0 / m.wsum;
            row.db[size_t(b)] = float(20.0 * std::log10(mag + 1e-9));
        }
        rows_out.push_back(std::move(row));
        m.next_frame += int64_t(m.hop);
    }
    int64_t need = m.next_frame;
    if (need > m.hist_start) {
        size_t drop = size_t(std::min<int64_t>(need - m.hist_start, int64_t(m.hist.size())));
        m.hist.erase(m.hist.begin(), m.hist.begin() + long(drop));
        m.hist_start += int64_t(drop);
    }
}

}  // namespace dcw
