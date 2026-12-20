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
// Multi-channel CW decoder.
//
// Pipeline:
//   1. Short-time FFT (spectrogram) of the audio.
//   2. Channel detection: find tones that switch on and off in the CW audio
//      range (a steady carrier does not count).
//   3. For each channel: build an envelope, track signal/noise levels (which
//      follow QSB), slice it into key-down / key-up runs.
//   4. Turn runs into dots, dashes and gaps with an adaptive dit-length
//      estimate that follows speed changes, then look up Morse characters.
//
// The decoded text is always the raw decoder output; nothing here rewrites it.
#include <string>
#include <vector>

namespace dcw {

struct DecoderOptions {
    double min_freq_hz = 200.0;    ///< search range for CW tones
    double max_freq_hz = 3000.0;
    int max_channels = 6;          ///< maximum simultaneous signals to track
    double channel_separation_hz = 120.0;  ///< closer tones are treated as one
    double detect_threshold_db = 3.5;      ///< channel activity above noise floor
    double squelch_db = 6.0;       ///< minimum on/off contrast to accept a channel
};

/// A stretch of decoded text sent at roughly one speed.
struct SpeedSegment {
    double start_s;
    double end_s;
    double wpm;
    std::string text;
};

struct DecodedChannel {
    double tone_hz = 0;        ///< estimated tone frequency
    double wpm = 0;            ///< overall estimated speed (median dit)
    double snr_db = 0;         ///< estimated on/off contrast
    std::string text;          ///< raw decoded CW text
    std::string marked_text;   ///< same text, with '?' after characters whose timing was uncertain
    std::vector<SpeedSegment> segments;  ///< speed-tracked pieces, in time order
};

struct DecodeResult {
    std::vector<DecodedChannel> channels;  ///< sorted by tone frequency
    double duration_s = 0;
};

/// Decode mono audio samples.
DecodeResult decode_cw(const std::vector<float>& samples, int sample_rate,
                       const DecoderOptions& opt = {});

}  // namespace dcw
