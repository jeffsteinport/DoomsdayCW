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

#pragma once
// Streaming (live) CW decoder and waterfall for Phase 2.
//
// Audio is fed in chunks as it arrives (WAV played back in real time, ALSA
// capture, ...). The stream decoder keeps a rolling buffer and, a few times a
// second, runs the Phase 1 multi-channel decoder on it. Each tracked tone has
// a "live" partial text that grows while the station sends. When a tone has
// been silent for a few seconds (measured from its own envelope, scaled by
// its speed), its transmission is closed and reported as a completed burst
// with the raw decoded text, tone, speed and stream timestamps.
//
// The waterfall produces spectrum rows (dB) for the web UI.
//
// The text is always the raw decoder output; nothing here rewrites it.
#include "decoder.hpp"

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace dcw {

struct StreamOptions {
    DecoderOptions decoder;
    double update_interval_s = 0.5;   ///< how often the rolling buffer is decoded
    double burst_gap_s = 3.0;         ///< minimum silence (s) that ends a burst
    double burst_gap_dits = 12.0;     ///< ... or this many dits, whichever is longer
    double max_window_s = 90.0;       ///< longest audio kept for one burst
    double overlap_s = 1.0;           ///< audio kept before a burst starts
};

/// Text in progress on one tone (not yet a completed burst).
struct LiveChannel {
    int id = 0;                ///< stable id while the tone is tracked
    double tone_hz = 0;
    double wpm = 0;
    double snr_db = 0;
    double start_s = 0;        ///< stream time the burst started
    std::string text;          ///< raw partial text so far
    std::string marked;        ///< partial text with '?' after uncertain characters
    bool sending = false;      ///< tone currently keyed
};

/// A completed transmission on one tone.
struct Burst {
    int id = 0;                ///< live channel id it came from
    double tone_hz = 0;
    double wpm = 0;
    double snr_db = 0;
    double start_s = 0;        ///< stream time of the first element
    double end_s = 0;          ///< stream time of the end of the last element
    std::string raw_text;      ///< raw decoded CW
    std::string marked_text;   ///< raw text with '?' after characters whose timing was uncertain
};

struct StreamUpdate {
    std::vector<LiveChannel> live;     ///< current partial text per tracked tone
    std::vector<Burst> completed;      ///< bursts closed since the last update
    bool changed = false;              ///< live text changed or bursts completed
    double now_s = 0;                  ///< stream time of the newest sample
};

class StreamDecoder {
public:
    explicit StreamDecoder(int sample_rate, const StreamOptions& opt = {});
    ~StreamDecoder();
    StreamDecoder(const StreamDecoder&) = delete;
    StreamDecoder& operator=(const StreamDecoder&) = delete;

    /// Add samples. Returns live text and any bursts completed.
    StreamUpdate feed(const float* samples, size_t n);
    StreamUpdate feed(const std::vector<float>& samples) { return feed(samples.data(), samples.size()); }

    /// Sample rate the decoder works at internally. Input above 12 kHz is
    /// low-pass filtered and resampled to 8 kHz first (the Phase 1 decoder's
    /// cost grows with the square of the sample rate).
    int processing_rate() const;

    StreamUpdate feed_native(const float* samples, size_t n);

    /// End of input: close every open burst.
    std::vector<Burst> finish();

    int sample_rate() const;
    double now_s() const;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

struct WaterfallOptions {
    double max_freq_hz = 3000.0;
    double rows_per_s = 20.0;
    double window_s = 0.043;   ///< analysis window length
    int bins = 256;            ///< output bins from 0 to max_freq_hz
};

/// Streaming spectrum rows for the waterfall display.
class Waterfall {
public:
    explicit Waterfall(int sample_rate, const WaterfallOptions& opt = {});
    ~Waterfall();

    struct Row {
        double t_s = 0;                 ///< stream time of the row centre
        std::vector<float> db;          ///< power in dB, one value per bin
    };

    /// Add samples; appends completed rows to rows_out.
    void feed(const float* samples, size_t n, std::vector<Row>& rows_out);

    int bins() const;
    double bin_hz() const;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

}  // namespace dcw
