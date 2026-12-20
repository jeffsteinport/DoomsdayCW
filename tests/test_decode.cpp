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

// Automated Phase 1 tests.
//
// Generates known CW messages at several speeds, with and without noise,
// fading (QSB) and interference (QRM), decodes them, and reports character
// accuracy. Also checks WAV round-trip, multi-signal decoding and speed
// change tracking.
//
// Exit status is non-zero if any required check fails.
// Options: --wav-dir DIR   also write the generated WAV files to DIR
#include "decoder.hpp"
#include "generator.hpp"
#include "morse.hpp"
#include "wav.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <string>
#include <vector>

using namespace dcw;

namespace {

int g_failures = 0;
std::string g_wav_dir;

// Levenshtein edit distance.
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
    std::string t = upper_ascii(s);
    std::string o;
    bool space = false;
    for (char c : t) {
        if (c == ' ' || c == '\n' || c == '\t') { space = !o.empty(); continue; }
        if (space) o.push_back(' ');
        space = false;
        o.push_back(c);
    }
    return o;
}

// Character accuracy in percent: 100 * (1 - edit_distance / expected_length).
double accuracy(const std::string& expected, const std::string& got) {
    std::string e = normalize(expected), g = normalize(got);
    if (e.empty()) return g.empty() ? 100.0 : 0.0;
    double d = static_cast<double>(edit_distance(e, g));
    return std::max(0.0, 100.0 * (1.0 - d / static_cast<double>(e.size())));
}

// Decode, optionally through a WAV file round trip.
DecodeResult decode_generated(const GeneratedAudio& g, const std::string& name) {
    if (!g_wav_dir.empty()) {
        std::string path = g_wav_dir + "/" + name + ".wav";
        write_wav(path, g.samples, g.sample_rate);
        Audio a = read_wav(path);
        return decode_cw(a.samples, a.sample_rate);
    }
    return decode_cw(g.samples, g.sample_rate);
}

// Best accuracy of any decoded channel against the expected text, and that
// channel's index.
struct Match { double acc = 0; int idx = -1; };
Match best_match(const DecodeResult& r, const std::string& expected) {
    Match m;
    for (size_t i = 0; i < r.channels.size(); ++i) {
        double a = accuracy(expected, r.channels[i].text);
        if (m.idx < 0 || a > m.acc) { m.acc = a; m.idx = static_cast<int>(i); }
    }
    return m;
}

struct Row {
    std::string name;
    double wpm;
    double acc;
    double est_wpm;
    double tone_err;
    int channels;
    bool required;
    bool pass;
};

std::vector<Row> rows;

void run_case(const std::string& name, GeneratorOptions opt, double required_acc, bool required = true) {
    GeneratedAudio g = generate_cw(opt);
    DecodeResult r = decode_generated(g, name);
    const auto& sig = opt.signals.front();
    Match m = best_match(r, sig.text);
    Row row;
    row.name = name;
    row.wpm = sig.wpm;
    row.acc = m.acc;
    row.est_wpm = m.idx >= 0 ? r.channels[m.idx].wpm : 0;
    row.tone_err = m.idx >= 0 ? std::fabs(r.channels[m.idx].tone_hz - sig.tone_hz) : -1;
    row.channels = static_cast<int>(r.channels.size());
    row.required = required;
    bool wpm_ok = m.idx >= 0 && std::fabs(row.est_wpm - sig.wpm) <= 0.10 * sig.wpm;
    bool tone_ok = m.idx >= 0 && row.tone_err <= 15.0;
    row.pass = m.acc >= required_acc && wpm_ok && tone_ok && r.channels.size() == 1;
    if (required && !row.pass) ++g_failures;
    rows.push_back(row);
    if (m.idx >= 0 && normalize(r.channels[m.idx].text) != normalize(sig.text))
        std::printf("    [%s] decoded: \"%s\"\n", name.c_str(), r.channels[m.idx].text.c_str());
    if (r.channels.size() != 1)
        for (auto& c : r.channels)
            std::printf("    [%s] channel %.1f Hz: \"%s\"\n", name.c_str(), c.tone_hz, c.text.c_str());
}

void check(bool ok, const std::string& what) {
    std::printf("  %-60s %s\n", what.c_str(), ok ? "PASS" : "FAIL");
    if (!ok) ++g_failures;
}

const char* kMsg = "CQ CQ DE W1AW K TEST 599 599 TU";

GeneratorOptions base(double wpm, double tone = 600.0) {
    GeneratorOptions o;
    SignalSpec s;
    s.text = kMsg;
    s.wpm = wpm;
    s.tone_hz = tone;
    o.signals = {s};
    return o;
}

}  // namespace

int main(int argc, char** argv) {
    for (int i = 1; i < argc; ++i) {
        std::string a = argv[i];
        if (a == "--wav-dir" && i + 1 < argc) g_wav_dir = argv[++i];
    }
    if (!g_wav_dir.empty()) std::filesystem::create_directories(g_wav_dir);

    std::printf("DoomsdayCW Phase 1 decoder tests\n\n");

    // --- Morse table sanity ---
    {
        bool ok = true;
        for (char c : std::string("ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789.,?/")) {
            const char* p = morse_pattern(c);
            if (!p || morse_text(p) != std::string(1, c)) ok = false;
        }
        check(ok, "Morse table round trip A-Z 0-9 punctuation");
        auto k = text_to_keying("E");
        check(k.size() == 1 && k[0].on && k[0].units == 1, "Keying of 'E' is one dit");
    }

    // --- WAV round trip ---
    {
        std::vector<float> s(1000);
        for (size_t i = 0; i < s.size(); ++i) s[i] = 0.5f * std::sin(0.1f * i);
        std::string path = (g_wav_dir.empty() ? std::filesystem::temp_directory_path().string() : g_wav_dir) +
                           "/dcw_roundtrip.wav";
        write_wav(path, s, 8000);
        Audio a = read_wav(path);
        double err = 0;
        for (size_t i = 0; i < s.size(); ++i) err = std::max(err, std::fabs(double(a.samples[i] - s[i])));
        check(a.sample_rate == 8000 && a.samples.size() == s.size() && err < 1e-4, "WAV write/read round trip");
        std::filesystem::remove(path);
    }

    // --- Single-signal accuracy table ---
    const std::vector<double> speeds = {8, 15, 25, 40};
    for (double w : speeds) run_case("clean_" + std::to_string(int(w)) + "wpm", base(w), 100.0);
    for (double w : speeds) {
        auto o = base(w, 750); o.snr_db = 10; run_case("snr10_" + std::to_string(int(w)) + "wpm", o, 95.0);
    }
    for (double w : speeds) {
        auto o = base(w, 500); o.snr_db = 6; run_case("snr6_" + std::to_string(int(w)) + "wpm", o, 85.0);
    }
    for (double w : speeds) {  // informational: below the design range
        auto o = base(w); o.snr_db = 3; run_case("snr3_" + std::to_string(int(w)) + "wpm", o, 0.0, false);
    }
    for (double w : speeds) {
        auto o = base(w); o.signals[0].qsb_depth = 0.8; o.signals[0].qsb_period_s = 4;
        run_case("qsb0.8_" + std::to_string(int(w)) + "wpm", o, 100.0);
    }
    for (double w : {15.0, 25.0}) {
        auto o = base(w); o.signals[0].qsb_depth = 0.6; o.signals[0].qsb_period_s = 3; o.snr_db = 10;
        run_case("qsb0.6+snr10_" + std::to_string(int(w)) + "wpm", o, 90.0);
    }
    {
        auto o = base(20); o.snr_db = 10; o.noise_type = NoiseType::Band;
        run_case("bandnoise_snr10_20wpm", o, 95.0);
    }
    {
        auto o = base(20); o.qrm_carrier_hz = 1200; o.qrm_carrier_amp = 0.3;
        run_case("qrm_carrier_20wpm", o, 100.0);
    }
    {
        auto o = base(20); o.snr_db = 10; o.qrm_crashes_per_min = 60;
        run_case("qrm_crashes_snr10_20wpm", o, 90.0);
    }
    {
        auto o = base(25, 650); o.sample_rate = 48000;
        run_case("rate48k_clean_25wpm", o, 100.0);
    }
    {
        auto o = base(25, 650); o.sample_rate = 48000; o.snr_db = 10;
        run_case("rate48k_snr10_25wpm", o, 95.0);
    }
    {
        auto o = base(20, 800); o.sample_rate = 44100; o.signals[0].qsb_depth = 0.5; o.snr_db = 8;
        run_case("rate44k_qsb+snr8_20wpm", o, 90.0);
    }
    {
        auto o = base(30, 600); o.sample_rate = 16000;
        run_case("rate16k_clean_30wpm", o, 100.0);
    }

    std::printf("\n%-26s %5s %8s %8s %9s %5s %8s %s\n", "case", "wpm", "acc %", "est wpm",
                "tone err", "chans", "required", "result");
    for (const auto& r : rows) {
        std::printf("%-26s %5.0f %8.1f %8.1f %8.1fH %5d %8s %s\n", r.name.c_str(), r.wpm, r.acc,
                    r.est_wpm, r.tone_err, r.channels, r.required ? "yes" : "no",
                    r.required ? (r.pass ? "PASS" : "FAIL") : "info");
    }

    // --- Multi-signal ---
    std::printf("\nMulti-signal (two stations in the passband):\n");
    {
        auto o = base(20, 600);
        SignalSpec s2;
        s2.text = "TEST DE K2XYZ K 5NN 5NN";
        s2.tone_hz = 1000;
        s2.wpm = 28;
        s2.start_s = 0.8;
        o.signals.push_back(s2);
        auto g = generate_cw(o);
        auto r = decode_generated(g, "two_signals_clean");
        Match a = best_match(r, o.signals[0].text), b = best_match(r, s2.text);
        std::printf("    channels found: %zu\n", r.channels.size());
        for (auto& c : r.channels)
            std::printf("    %.1f Hz %.1f WPM: \"%s\"\n", c.tone_hz, c.wpm, c.text.c_str());
        std::printf("    accuracy: signal 1 %.1f %%, signal 2 %.1f %%\n", a.acc, b.acc);
        check(r.channels.size() == 2 && a.acc >= 100 && b.acc >= 100 && a.idx != b.idx,
              "Two clean signals at 600 Hz / 1000 Hz decoded separately");
    }
    {
        auto o = base(18, 550);
        o.snr_db = 10;
        SignalSpec s2;
        s2.text = "TEST DE K2XYZ K 5NN 5NN";
        s2.tone_hz = 850;
        s2.wpm = 22;
        s2.amplitude = 0.25;
        s2.start_s = 1.0;
        o.signals.push_back(s2);
        auto g = generate_cw(o);
        auto r = decode_generated(g, "two_signals_snr10");
        Match a = best_match(r, o.signals[0].text), b = best_match(r, s2.text);
        std::printf("    channels found: %zu\n", r.channels.size());
        for (auto& c : r.channels)
            std::printf("    %.1f Hz %.1f WPM: \"%s\"\n", c.tone_hz, c.wpm, c.text.c_str());
        std::printf("    accuracy: signal 1 %.1f %%, signal 2 %.1f %%\n", a.acc, b.acc);
        std::printf("    (informational: separating simultaneous signals in noise is limited)\n");
        (void)a; (void)b;
    }

    // --- Speed change ---
    std::printf("\nSpeed change tracking:\n");
    {
        auto o = base(15, 600);
        std::string t1 = kMsg;
        o.signals[0].text = t1 + " VVV CQ DE W1AW K";
        o.signals[0].speed_changes = {{t1.size() + 1, 28}};
        auto g = generate_cw(o);
        auto r = decode_generated(g, "speed_change_15_to_28");
        Match m = best_match(r, o.signals[0].text);
        bool tracked = false;
        if (m.idx >= 0) {
            const auto& segs = r.channels[m.idx].segments;
            std::printf("    decoded: \"%s\"\n", r.channels[m.idx].text.c_str());
            for (auto& s : segs) std::printf("    segment %.1f-%.1f s: %.1f WPM\n", s.start_s, s.end_s, s.wpm);
            if (segs.size() >= 2)
                tracked = std::fabs(segs.front().wpm - 15) < 1.5 && std::fabs(segs.back().wpm - 28) < 2.8;
        }
        std::printf("    accuracy: %.1f %%\n", m.acc);
        check(m.acc >= 98 && tracked, "Speed change 15 -> 28 WPM decoded and tracked");
    }
    {
        auto o = base(28, 700);
        std::string t1 = kMsg;
        o.signals[0].text = t1 + " VVV CQ DE W1AW K";
        o.signals[0].speed_changes = {{t1.size() + 1, 15}};
        auto g = generate_cw(o);
        auto r = decode_generated(g, "speed_change_28_to_15");
        Match m = best_match(r, o.signals[0].text);
        bool tracked = false;
        if (m.idx >= 0) {
            const auto& segs = r.channels[m.idx].segments;
            std::printf("    decoded: \"%s\"\n", r.channels[m.idx].text.c_str());
            for (auto& s : segs) std::printf("    segment %.1f-%.1f s: %.1f WPM\n", s.start_s, s.end_s, s.wpm);
            if (segs.size() >= 2)
                tracked = std::fabs(segs.front().wpm - 28) < 2.8 && std::fabs(segs.back().wpm - 15) < 1.5;
        }
        std::printf("    accuracy: %.1f %%\n", m.acc);
        check(m.acc >= 98 && tracked, "Speed change 28 -> 15 WPM decoded and tracked");
    }

    // --- Noise only: must not invent signals ---
    {
        auto o = base(20);
        o.signals[0].amplitude = 0.0;
        o.snr_db = -20;
        auto g = generate_cw(o);
        auto r = decode_cw(g.samples, g.sample_rate);
        check(r.channels.empty(), "Noise only: no signals reported");
    }

    std::printf("\n%s (%d failure%s)\n", g_failures ? "TESTS FAILED" : "ALL REQUIRED TESTS PASSED",
                g_failures, g_failures == 1 ? "" : "s");
    return g_failures ? 1 : 0;
}
