// DoomsdayCW - offline CW (Morse) appliance for ham radio.
// Copyright (C) 2026 Jeff Steinport
//
// This program is free software: you can redistribute it and/or modify
// it under the terms of the GNU General Public License, version 3, as
// published by the Free Software Foundation.
//

// Phase 2 streaming decode tests.
//
// Synthetic CW from the Phase 1 generator is fed to the stream decoder in
// small chunks, as live audio would arrive. Checks that completed bursts match
// the sent text, that several transmissions separated by pauses are split into
// separate bursts, that two simultaneous stations are tracked separately, and
// that the waterfall produces rows with the tone at the right frequency.
#include "generator.hpp"
#include "morse.hpp"
#include "stream.hpp"

#include <algorithm>
#include <cmath>
#include <chrono>
#include <cstdio>
#include <string>
#include <vector>

using namespace dcw;

namespace {

int g_failures = 0;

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
        if (c == ' ' || c == '\n' || c == '\t') { space = !o.empty(); continue; }
        if (space) o.push_back(' ');
        space = false;
        o.push_back(c);
    }
    return o;
}

double accuracy(const std::string& expected, const std::string& got) {
    std::string e = normalize(expected), g = normalize(got);
    if (e.empty()) return g.empty() ? 100.0 : 0.0;
    return std::max(0.0, 100.0 * (1.0 - double(edit_distance(e, g)) / double(e.size())));
}

void check(bool ok, const std::string& what) {
    std::printf("  [%s] %s\n", ok ? "PASS" : "FAIL", what.c_str());
    if (!ok) ++g_failures;
}

struct StreamRun {
    std::vector<Burst> bursts;
    std::vector<std::string> live_snapshots;
    double cpu_s = 0;
    double audio_s = 0;
    size_t wf_rows = 0;
    double wf_peak_hz = 0;
};

StreamRun run_stream(const std::vector<float>& x, int rate, size_t chunk_ms = 100) {
    StreamRun out;
    StreamDecoder sd(rate);
    Waterfall wf(rate);
    std::vector<double> wf_sum;
    size_t chunk = size_t(rate * chunk_ms / 1000);
    auto t0 = std::chrono::steady_clock::now();
    for (size_t i = 0; i < x.size(); i += chunk) {
        size_t n = std::min(chunk, x.size() - i);
        auto u = sd.feed(x.data() + i, n);
        for (auto& b : u.completed) out.bursts.push_back(b);
        for (auto& l : u.live)
            if (out.live_snapshots.empty() || out.live_snapshots.back() != l.text) out.live_snapshots.push_back(l.text);
        std::vector<Waterfall::Row> rows;
        wf.feed(x.data() + i, n, rows);
        for (auto& r : rows) {
            if (wf_sum.empty()) wf_sum.assign(r.db.size(), 0.0);
            for (size_t k = 0; k < r.db.size(); ++k) wf_sum[k] += r.db[k];
            ++out.wf_rows;
        }
    }
    for (auto& b : sd.finish()) out.bursts.push_back(b);
    out.cpu_s = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    out.audio_s = double(x.size()) / rate;
    if (!wf_sum.empty()) {
        size_t best = size_t(std::max_element(wf_sum.begin(), wf_sum.end()) - wf_sum.begin());
        out.wf_peak_hz = (double(best) + 0.5) * wf.bin_hz();
    }
    std::sort(out.bursts.begin(), out.bursts.end(), [](auto& a, auto& b) { return a.start_s < b.start_s; });
    return out;
}

std::vector<float> silence(double s, int rate) { return std::vector<float>(size_t(s * rate), 0.0f); }

void append(std::vector<float>& a, const std::vector<float>& b) { a.insert(a.end(), b.begin(), b.end()); }

// Build audio: message, pause, message, ... on one tone.
std::vector<float> sequence(const std::vector<std::string>& msgs, double wpm, double tone, double snr,
                            double pause_s, int rate = 8000) {
    std::vector<float> x;
    for (size_t i = 0; i < msgs.size(); ++i) {
        GeneratorOptions g;
        g.sample_rate = rate;
        g.snr_db = snr;
        g.seed = 100 + i;
        g.tail_s = 0.3;
        SignalSpec s;
        s.text = msgs[i];
        s.wpm = wpm;
        s.tone_hz = tone;
        g.signals.push_back(s);
        append(x, generate_cw(g).samples);
        append(x, silence(pause_s, rate));
    }
    append(x, silence(4.0, rate));
    return x;
}

}  // namespace

int main() {
    const std::string msg = "CQ CQ DE W1AW K TEST 599 599 TU";
    std::printf("Streaming decode tests (audio fed in 100 ms chunks)\n\n");

    std::printf("Single transmission, clean and noisy\n");
    for (double wpm : {8.0, 15.0, 25.0, 40.0}) {
        for (double snr : {99.0, 10.0, 6.0}) {
            auto x = sequence({msg}, wpm, 650, snr, 0.0);
            auto r = run_stream(x, 8000);
            std::string got = r.bursts.empty() ? "" : r.bursts[0].raw_text;
            double acc = accuracy(msg, got);
            char b[256];
            std::snprintf(b, sizeof b, "%4.0f WPM %s: %zu burst(s), accuracy %.1f%%, closed at %.1f s of %.1f s, cpu %.2f s  -> \"%s\"",
                          wpm, snr > 90 ? "clean " : (std::to_string(int(snr)) + " dB").c_str(), r.bursts.size(), acc,
                          r.bursts.empty() ? 0.0 : r.bursts[0].end_s, r.audio_s, r.cpu_s, got.c_str());
            double need = snr > 90 ? 95.0 : (snr >= 10 ? 90.0 : 80.0);
            check(r.bursts.size() == 1 && acc >= need, b);
        }
    }

    std::printf("\nThree transmissions separated by pauses on one tone\n");
    {
        std::vector<std::string> msgs = {"CQ CQ DE W1AW K", "W1AW DE K2ABC K", "R R TNX 73 SK"};
        auto x = sequence(msgs, 20, 700, 99, 5.0);
        auto r = run_stream(x, 8000);
        for (auto& b : r.bursts)
            std::printf("    burst %.2f-%.2f s %.0f Hz %.1f WPM: %s\n", b.start_s, b.end_s, b.tone_hz, b.wpm, b.raw_text.c_str());
        bool ok = r.bursts.size() == msgs.size();
        for (size_t i = 0; ok && i < msgs.size(); ++i) ok = accuracy(msgs[i], r.bursts[i].raw_text) >= 95.0;
        check(ok, "three bursts, each matching its message");
        check(r.live_snapshots.size() > 5, "live partial text updated while sending (" +
                                               std::to_string(r.live_snapshots.size()) + " changes)");
    }

    std::printf("\nTwo simultaneous stations at different tones\n");
    {
        GeneratorOptions g;
        g.sample_rate = 8000;
        SignalSpec a; a.text = "CQ CQ DE W1AW K"; a.wpm = 18; a.tone_hz = 600;
        SignalSpec b; b.text = "TEST DE K2XYZ K"; b.wpm = 25; b.tone_hz = 1100; b.start_s = 2.0;
        g.signals = {a, b};
        g.tail_s = 5.0;
        auto x = generate_cw(g).samples;
        auto r = run_stream(x, 8000);
        for (auto& bb : r.bursts)
            std::printf("    burst %.2f-%.2f s %.0f Hz %.1f WPM: %s\n", bb.start_s, bb.end_s, bb.tone_hz, bb.wpm, bb.raw_text.c_str());
        bool fa = false, fb = false;
        for (auto& bb : r.bursts) {
            if (std::fabs(bb.tone_hz - 600) < 40 && accuracy(a.text, bb.raw_text) >= 95) fa = true;
            if (std::fabs(bb.tone_hz - 1100) < 40 && accuracy(b.text, bb.raw_text) >= 95) fb = true;
        }
        check(fa && fb && r.bursts.size() == 2, "both stations reported as separate bursts");
    }

    std::printf("\nChunk size independence and 48 kHz input\n");
    {
        auto x = sequence({msg}, 22, 650, 99, 0.0);
        auto r1 = run_stream(x, 8000, 10);
        auto r2 = run_stream(x, 8000, 1000);
        std::string g1 = r1.bursts.empty() ? "" : r1.bursts[0].raw_text;
        std::string g2 = r2.bursts.empty() ? "" : r2.bursts[0].raw_text;
        check(r1.bursts.size() == 1 && r2.bursts.size() == 1 && accuracy(msg, g1) >= 95 && g1 == g2,
              "10 ms and 1000 ms chunks give the same burst: \"" + g1 + "\"");
        auto y = sequence({msg}, 22, 650, 99, 0.0, 48000);
        auto r3 = run_stream(y, 48000);
        std::string g3 = r3.bursts.empty() ? "" : r3.bursts[0].raw_text;
        check(r3.bursts.size() == 1 && accuracy(msg, g3) >= 95, "48 kHz stream: \"" + g3 + "\"");
    }

    std::printf("\nWaterfall\n");
    {
        auto x = sequence({"TEST TEST"}, 20, 800, 99, 0.0);
        auto r = run_stream(x, 8000);
        char b[200];
        std::snprintf(b, sizeof b, "%zu rows for %.1f s (%.1f rows/s), strongest bin at %.0f Hz (tone 800 Hz)",
                      r.wf_rows, r.audio_s, r.wf_rows / r.audio_s, r.wf_peak_hz);
        check(r.wf_rows > 0.9 * 20 * r.audio_s && std::fabs(r.wf_peak_hz - 800) < 25, b);
        std::printf("  processing time for stream decode + waterfall: %.2f s CPU for %.1f s audio\n", r.cpu_s, r.audio_s);
    }

    std::printf("\n%s (%d failure%s)\n", g_failures ? "FAILED" : "All streaming tests passed", g_failures,
                g_failures == 1 ? "" : "s");
    return g_failures ? 1 : 0;
}
