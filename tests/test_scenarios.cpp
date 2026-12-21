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

// Real-world scenario tests.
//
// Generates synthetic CW audio for conditions heard on the air: weak signals,
// fading, signals that come and go, noise, a nearby carrier or station,
// speed changes, slow and fast sending, different tone pitches, and uneven
// hand-sent timing (a beginner's "fist"). Each scenario is decoded and the
// character accuracy is measured and printed in a table.
//
// Scenarios marked "required" must reach their minimum accuracy, so a change
// that makes them worse fails the test.
// Scenarios marked "known weak" are measured and reported but do not fail
// the test: they record where the decoder still struggles.
//
// Exit status is non-zero if a required scenario fails.
#include "decoder.hpp"
#include "generator.hpp"
#include "morse.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <functional>
#include <random>
#include <string>
#include <vector>

using namespace dcw;

namespace {

int g_failures = 0;
const int kRate = 8000;
const char* kMsg = "CQ CQ DE W1AW K UR RST 599 599 NAME BOB TNX FER CALL 73 SK";

size_t edit_distance(const std::string& a, const std::string& b) {
    std::vector<size_t> prev(b.size() + 1), cur(b.size() + 1);
    for (size_t j = 0; j <= b.size(); ++j) prev[j] = j;
    for (size_t i = 1; i <= a.size(); ++i) {
        cur[0] = i;
        for (size_t j = 1; j <= b.size(); ++j) {
            size_t cost = a[i - 1] == b[j - 1] ? 0 : 1;
            cur[j] = std::min({prev[j] + 1, cur[j - 1] + 1, prev[j - 1] + cost});
        }
        std::swap(prev, cur);
    }
    return prev[b.size()];
}

std::string normalize(const std::string& s) {
    std::string t = upper_ascii(s), o;
    bool space = false;
    for (char c : t) {
        if (std::isspace(static_cast<unsigned char>(c))) { space = !o.empty(); continue; }
        if (space) o.push_back(' ');
        space = false;
        o.push_back(c);
    }
    return o;
}

// Character accuracy in percent: 100 * (1 - edit distance / expected length).
double accuracy(const std::string& expected, const std::string& got) {
    std::string e = normalize(expected), g = normalize(got);
    if (e.empty()) return g.empty() ? 100.0 : 0.0;
    return std::max(0.0, 100.0 * (1.0 - double(edit_distance(e, g)) / double(e.size())));
}

// Accuracy of the best decoded channel against the expected text.
double best_accuracy(const DecodeResult& r, const std::string& expect, std::string& got) {
    if (r.channels.empty()) { got = "(nothing decoded)"; return 0.0; }
    double best = -1;
    for (auto& c : r.channels) {
        double a = accuracy(expect, c.text);
        if (a > best) { best = a; got = c.text; }
    }
    return best;
}

struct Row {
    std::string name, cond;
    double acc = 0;       ///< mean accuracy over the seeds
    double worst = 0;     ///< lowest accuracy over the seeds
    double min_acc = 0;
    bool required = true;
    std::string sample;   ///< decoded text of the first seed
};
std::vector<Row> g_rows;

// ---------------------------------------------------------------- audio helpers

std::vector<float> gen(const std::string& text, double wpm, double tone, double snr, uint64_t seed,
                       double qsb = 0, double qsb_period = 3) {
    GeneratorOptions g;
    g.sample_rate = kRate;
    g.snr_db = snr;
    g.tail_s = 1.0;
    g.seed = seed;
    SignalSpec s;
    s.text = text;
    s.wpm = wpm;
    s.tone_hz = tone;
    s.qsb_depth = qsb;
    s.qsb_period_s = qsb_period;
    g.signals.push_back(s);
    return generate_cw(g).samples;
}

// Add white noise at about the given SNR in 500 Hz (same definition as dcw-gen).
void add_noise(std::vector<float>& x, double snr_db, double sig_amp, uint64_t seed) {
    std::mt19937_64 rng(seed);
    std::normal_distribution<double> nd(0, 1);
    double sigp = sig_amp * sig_amp / 2;
    double noise_total = sigp / std::pow(10, snr_db / 10) * (kRate / 2.0) / 500.0;
    double sd = std::sqrt(noise_total);
    for (auto& v : x) v += float(sd * nd(rng));
}

// Hand-sent timing imperfections.
struct Fist {
    double dit_jitter = 0;   ///< relative standard deviation of dit lengths
    double dah_jitter = 0;
    double gap_jitter = 0;
    double dah_ratio = 3.0;  ///< dah length in dits (standard 3)
    double char_gap = 3.0;   ///< gap between characters, in dits (standard 3)
    double word_gap = 7.0;   ///< gap between words, in dits (standard 7)
    double drift = 0;        ///< slow speed wander, fraction
};

std::vector<float> render_fist(const std::string& text, double wpm, double tone, const Fist& f, uint64_t seed) {
    std::mt19937_64 rng(seed);
    std::normal_distribution<double> nd(0, 1);
    auto jit = [&](double amt) { return std::max(0.3, 1.0 + amt * nd(rng)); };
    std::vector<float> out(size_t(0.5 * kRate), 0.0f);
    double t = 0.5;
    const double dit = 1.2 / wpm;
    auto tone_on = [&](double dur) {
        size_t i0 = size_t(std::lround(t * kRate)), i1 = size_t(std::lround((t + dur) * kRate));
        if (out.size() < i1 + 1) out.resize(i1 + 1, 0.0f);
        const double edge = 0.005;
        for (size_t i = i0; i < i1; ++i) {
            double ts = double(i) / kRate, rel = ts - t, env = 1;
            if (rel < edge) env = 0.5 - 0.5 * std::cos(M_PI * rel / edge);
            else if (dur - rel < edge) env = 0.5 - 0.5 * std::cos(M_PI * (dur - rel) / edge);
            out[i] += float(0.5 * env * std::sin(2 * M_PI * tone * ts));
        }
        t += dur;
    };
    std::string up = upper_ascii(text);
    bool first_char = true;
    for (size_t ci = 0; ci < up.size(); ++ci) {
        char c = up[ci];
        if (c == ' ') { t += dit * f.word_gap * jit(f.gap_jitter); continue; }
        const char* pat = morse_pattern(c);
        if (!pat) continue;
        if (!first_char && up[ci - 1] != ' ') t += dit * f.char_gap * jit(f.gap_jitter);
        first_char = false;
        double d = dit * (1.0 + f.drift * std::sin(ci * 0.7));
        for (const char* p = pat; *p; ++p) {
            if (*p == '.') tone_on(d * jit(f.dit_jitter));
            else tone_on(d * f.dah_ratio * jit(f.dah_jitter));
            if (*(p + 1)) t += d * jit(f.gap_jitter);
        }
    }
    out.resize(out.size() + size_t(1.0 * kRate), 0.0f);
    return out;
}

// Silence the signal periodically: present for on_s seconds, gone for off_s.
void dropouts(std::vector<float>& a, double on_s, double off_s) {
    double period = on_s + off_s;
    for (size_t i = 0; i < a.size(); ++i) {
        double t = double(i) / kRate;
        if (std::fmod(t, period) > on_s) a[i] *= 0.02f;
    }
}

// ---------------------------------------------------------------- running

void run(const std::string& name, const std::string& cond, const std::function<std::vector<float>(uint64_t)>& make,
         double min_acc, bool required, int seeds = 3) {
    Row row;
    row.name = name;
    row.cond = cond;
    row.min_acc = min_acc;
    row.required = required;
    double sum = 0, worst = 1e9;
    for (int k = 0; k < seeds; ++k) {
        auto a = make(uint64_t(11 + 17 * k));
        auto r = decode_cw(a, kRate);
        std::string got;
        double acc = best_accuracy(r, kMsg, got);
        if (k == 0) row.sample = got;
        sum += acc;
        worst = std::min(worst, acc);
    }
    row.acc = sum / seeds;
    row.worst = worst;
    g_rows.push_back(row);
}

// Two stations at once: accuracy of each, matched to the best channel.
void run_two(const std::string& name, const std::string& cond, double tone2, double snr, double amp2,
             double min_acc, bool required, bool short_other = false) {
    const std::string msg2 = short_other ? "TEST DE K2XYZ K 5NN TU" : "TEST TEST DE K2XYZ K2XYZ 5NN 5NN NAME JACK JACK QTH DENVER DENVER TU";
    Row row;
    row.name = name;
    row.cond = cond;
    row.min_acc = min_acc;
    row.required = required;
    double sum = 0, worst = 1e9;
    for (int k = 0; k < 3; ++k) {
        GeneratorOptions g;
        g.sample_rate = kRate;
        g.snr_db = snr;
        g.tail_s = 1.0;
        g.seed = uint64_t(11 + 17 * k);
        SignalSpec s;
        s.text = kMsg;
        s.wpm = 20;
        s.tone_hz = 600;
        g.signals.push_back(s);
        SignalSpec s2;
        s2.text = msg2;
        s2.wpm = 24;
        s2.tone_hz = tone2;
        s2.amplitude = amp2;
        g.signals.push_back(s2);
        auto r = decode_cw(generate_cw(g).samples, kRate);
        std::string g1, g2;
        double a1 = best_accuracy(r, kMsg, g1);
        double a2 = best_accuracy(r, msg2, g2);
        double acc = std::min(a1, a2);  // both stations must be copied
        if (k == 0) row.sample = "station 1: " + g1 + " | station 2: " + g2;
        sum += acc;
        worst = std::min(worst, acc);
    }
    row.acc = sum / 3;
    row.worst = worst;
    g_rows.push_back(row);
}

}  // namespace

int main() {
    std::printf("DoomsdayCW real-world scenario tests\n");
    std::printf("Message: %s\n", kMsg);
    std::printf("Accuracy is the character accuracy of the best decoded channel, averaged over 3 noise seeds.\n\n");

    auto plain = [](double wpm, double tone, double snr, double qsb = 0, double p = 3) {
        return [=](uint64_t seed) { return gen(kMsg, wpm, tone, snr, seed, qsb, p); };
    };

    run("clean", "clean signal, 20 WPM, 600 Hz", plain(20, 600, 99), 100, true, 1);

    // Weak signals.
    run("weak_snr6", "weak: SNR 6 dB, 20 WPM", plain(20, 600, 6), 80, true);
    run("weak_snr3", "very weak: SNR 3 dB, 20 WPM", plain(20, 600, 3), 60, true);
    run("weak_snr0", "extremely weak: SNR 0 dB, 20 WPM", plain(20, 600, 0), 0, false);
    run("weak_snr-1", "below the noise: SNR -1 dB, 20 WPM", plain(20, 600, -1), 0, false);
    run("weak_snr-3", "below the noise: SNR -3 dB, 20 WPM", plain(20, 600, -3), 0, false);

    // Fading.
    run("fading_0.8", "fading (QSB depth 0.8, 3 s cycle), no noise", plain(20, 600, 99, 0.8), 95, true);
    run("fading_0.8_snr10", "fading (QSB depth 0.8, 3 s cycle), SNR 10 dB", plain(20, 600, 10, 0.8), 85, true);
    run("fading_deep", "deep fading to zero (depth 1.0, 4 s cycle), no noise", plain(20, 600, 99, 1.0, 4), 50, true);
    run("fading_deep_snr10", "deep fading to zero (depth 1.0, 4 s cycle), SNR 10 dB", plain(20, 600, 10, 1.0, 4), 0, false);
    run("fading_slow_snr6", "slow deep fading (depth 0.9, 12 s cycle), SNR 6 dB", plain(15, 600, 6, 0.9, 12), 0, false);

    // Signals that come and go (dropouts).
    run("dropout_3s_2s", "comes and goes: 3 s present, 2 s gone, repeating, SNR 10 dB",
        [](uint64_t seed) { auto a = gen(kMsg, 20, 600, 10, seed); dropouts(a, 3.0, 2.0); return a; }, 0, false);
    run("dropout_1.5s_1s", "comes and goes: 1.5 s present, 1 s gone, repeating, SNR 10 dB",
        [](uint64_t seed) { auto a = gen(kMsg, 20, 600, 10, seed); dropouts(a, 1.5, 1.0); return a; }, 0, false);
    run("dropout_2s_1s_snr6", "comes and goes: 2 s present, 1 s gone, repeating, SNR 6 dB",
        [](uint64_t seed) { auto a = gen(kMsg, 20, 600, 6, seed); dropouts(a, 2.0, 1.0); return a; }, 0, false);
    run("fading_deep_snr6", "deep fading to zero (depth 1.0, 4 s cycle), SNR 6 dB",
        plain(20, 600, 6, 1.0, 4), 0, false);

    // Tone pitches.
    for (double tone : {350.0, 500.0, 800.0, 1200.0, 2000.0}) {
        char nm[32], cd[64];
        std::snprintf(nm, sizeof nm, "tone_%.0f", tone);
        std::snprintf(cd, sizeof cd, "tone pitch %.0f Hz, SNR 10 dB", tone);
        run(nm, cd, plain(20, tone, 10), 95, true);
    }

    // Noise and interference.
    run("band_noise", "band noise 300-2700 Hz, SNR 10 dB", [](uint64_t seed) {
        GeneratorOptions g; g.sample_rate = kRate; g.snr_db = 10; g.tail_s = 1.0; g.seed = seed;
        g.noise_type = NoiseType::Band; g.noise_band_lo_hz = 300; g.noise_band_hi_hz = 2700;
        SignalSpec s; s.text = kMsg; s.wpm = 20; s.tone_hz = 600; g.signals.push_back(s);
        return generate_cw(g).samples; }, 90, true);
    run("crashes", "band noise bursts: 120 static crashes per minute, SNR 10 dB", [](uint64_t seed) {
        GeneratorOptions g; g.sample_rate = kRate; g.snr_db = 10; g.tail_s = 1.0; g.seed = seed;
        g.qrm_crashes_per_min = 120;
        SignalSpec s; s.text = kMsg; s.wpm = 20; s.tone_hz = 600; g.signals.push_back(s);
        return generate_cw(g).samples; }, 85, true);
    run("carrier_250hz", "steady interfering carrier 250 Hz away, equal level, SNR 10 dB", [](uint64_t seed) {
        GeneratorOptions g; g.sample_rate = kRate; g.snr_db = 10; g.tail_s = 1.0; g.seed = seed;
        g.qrm_carrier_hz = 850; g.qrm_carrier_amp = 0.5;
        SignalSpec s; s.text = kMsg; s.wpm = 20; s.tone_hz = 600; g.signals.push_back(s);
        return generate_cw(g).samples; }, 90, true);
    run("carrier_150hz", "steady interfering carrier 150 Hz away, equal level, SNR 10 dB", [](uint64_t seed) {
        GeneratorOptions g; g.sample_rate = kRate; g.snr_db = 10; g.tail_s = 1.0; g.seed = seed;
        g.qrm_carrier_hz = 750; g.qrm_carrier_amp = 0.5;
        SignalSpec s; s.text = kMsg; s.wpm = 20; s.tone_hz = 600; g.signals.push_back(s);
        return generate_cw(g).samples; }, 90, true);
    run("carrier_100hz", "steady interfering carrier 100 Hz away, equal level, SNR 10 dB", [](uint64_t seed) {
        GeneratorOptions g; g.sample_rate = kRate; g.snr_db = 10; g.tail_s = 1.0; g.seed = seed;
        g.qrm_carrier_hz = 700; g.qrm_carrier_amp = 0.5;
        SignalSpec s; s.text = kMsg; s.wpm = 20; s.tone_hz = 600; g.signals.push_back(s);
        return generate_cw(g).samples; }, 0, false);

    // Overlapping stations.
    run_two("two_stations_400hz", "two stations 400 Hz apart, same level, SNR 15 dB", 1000, 15, 0.5, 55, true);
    run_two("two_stations_150hz", "two stations 150 Hz apart, same level, SNR 15 dB", 750, 15, 0.5, 65, true);
    run_two("two_stations_150hz_noise", "two stations 150 Hz apart, same level, SNR 6 dB", 750, 6, 0.5, 0, false);
    run_two("two_stations_short_other", "two stations 400 Hz apart, the other sends a short message (10 s of 34 s), SNR 15 dB", 1000, 15, 0.5, 0, false, true);
    run_two("two_stations_weak_other", "two stations 300 Hz apart, other one 12 dB weaker, SNR 15 dB", 900, 15, 0.125, 0, false);

    // Speed changes and speeds.
    run("speed_change", "speed changes 12 -> 25 -> 15 WPM during the message, SNR 10 dB", [](uint64_t seed) {
        GeneratorOptions g; g.sample_rate = kRate; g.snr_db = 10; g.tail_s = 1.0; g.seed = seed;
        SignalSpec s; s.text = kMsg; s.wpm = 12; s.tone_hz = 600;
        s.speed_changes.push_back({20, 25});
        s.speed_changes.push_back({40, 15});
        g.signals.push_back(s);
        return generate_cw(g).samples; }, 90, true);
    run("slow_8wpm", "slow sending: 8 WPM, SNR 10 dB", plain(8, 600, 10), 80, true);
    run("slow_5wpm", "very slow sending: 5 WPM, SNR 10 dB", plain(5, 600, 10), 0, false);
    run("slow_5wpm_clean", "very slow sending: 5 WPM, no noise", plain(5, 600, 99), 95, true, 1);
    run("fast_35wpm", "fast sending: 35 WPM, SNR 10 dB", plain(35, 600, 10), 90, true);
    run("fast_45wpm", "very fast sending: 45 WPM, SNR 10 dB", plain(45, 700, 10), 80, true);

    // Hand-sent timing.
    auto fist = [](double wpm, Fist f, double snr) {
        return [=](uint64_t seed) { auto a = render_fist(kMsg, wpm, 600, f, seed); add_noise(a, snr, 0.5, seed + 100); return a; };
    };
    {
        Fist f; f.dit_jitter = 0.15; f.dah_jitter = 0.15; f.gap_jitter = 0.2;
        run("fist_beginner", "beginner fist: timing uneven by 15-20%, 15 WPM, SNR 15 dB", fist(15, f, 15), 80, false);
    }
    {
        Fist f; f.dit_jitter = 0.3; f.dah_jitter = 0.3; f.gap_jitter = 0.35;
        run("fist_sloppy", "sloppy fist: timing uneven by 30-35%, 12 WPM, SNR 15 dB", fist(12, f, 15), 0, false);
    }
    {
        Fist f; f.dah_ratio = 2.0;
        run("fist_short_dahs", "dahs only 2 times a dit (heavy hand), SNR 15 dB", fist(15, f, 15), 85, false);
    }
    {
        Fist f; f.dah_ratio = 4.5;
        run("fist_long_dahs", "dahs 4.5 times a dit, SNR 15 dB", fist(15, f, 15), 85, false);
    }
    {
        Fist f; f.char_gap = 4.5; f.word_gap = 11;
        run("fist_long_gaps", "stretched spacing between letters and words, SNR 15 dB", fist(15, f, 15), 90, true);
    }
    {
        Fist f; f.word_gap = 4.0;
        run("fist_short_word_gaps", "short gaps between words (4 dits), SNR 15 dB", fist(15, f, 15), 0, false);
    }
    {
        Fist f; f.drift = 0.25;
        run("fist_speed_wander", "sending speed wanders by +/-25% during the message, SNR 15 dB", fist(15, f, 15), 85, true);
    }

    // Table.
    std::printf("%-26s %-66s %7s %7s %8s %s\n", "scenario", "conditions", "mean %", "worst %", "minimum", "result");
    for (const auto& r : g_rows) {
        bool pass = r.acc >= r.min_acc;
        const char* res = r.required ? (pass ? "PASS" : "FAIL") : "known weak";
        if (r.required && !pass) ++g_failures;
        char mn[16];
        if (r.required) std::snprintf(mn, sizeof mn, "%.0f", r.min_acc);
        else std::snprintf(mn, sizeof mn, "-");
        std::printf("%-26s %-66s %7.1f %7.1f %8s %s\n", r.name.c_str(), r.cond.c_str(), r.acc, r.worst, mn, res);
        if (r.acc < 99.5) std::printf("    decoded (first seed): %s\n", r.sample.c_str());
    }

    // Noise only: nothing should be reported.
    {
        int false_hits = 0, files = 0;
        for (int seed = 1; seed <= 20; ++seed) {
            std::vector<float> a(size_t(30 * kRate), 0.0f);
            add_noise(a, 0, 0.5, uint64_t(seed));
            ++files;
            if (!decode_cw(a, kRate).channels.empty()) ++false_hits;
        }
        bool ok = false_hits == 0;
        if (!ok) ++g_failures;
        std::printf("\nNoise only: %d of %d files produced a decoded signal  %s\n", false_hits, files, ok ? "PASS" : "FAIL");
    }

    std::printf("\n%s (%d failure%s)\n", g_failures ? "SCENARIO TESTS FAILED" : "ALL REQUIRED SCENARIOS PASSED",
                g_failures, g_failures == 1 ? "" : "s");
    return g_failures ? 1 : 0;
}
