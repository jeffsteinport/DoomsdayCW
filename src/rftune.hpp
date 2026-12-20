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
// Radio-frequency mapping for the listen waterfall and click-to-tune.
//
// USB receive audio is only the slice the radio is listening to now, typically
// about 0 to 3000 Hz. In CW that audio tone sits beside the dial frequency:
// a station on the dial is heard at the CW pitch. These helpers convert
// between an audio tone and the radio frequency of that signal, and they
// compute the dial setting that puts a clicked signal on the listening tone.
#include <string>
#include <vector>

namespace dcw {

constexpr double kDefaultCwPitchHz = 700.0;
constexpr double kListenAudioMaxHz = 3000.0;

/// True for CW and CWR (Hamlib spellings).
bool is_cw_mode(const std::string& mode);

/// Radio frequency of a signal heard at `audio_hz`.
/// CW:  dial + (audio - pitch)
/// CWR: dial - (audio - pitch)
/// USB: dial + audio
/// LSB: dial - audio
/// Other modes use the USB convention.
double audio_to_rf_hz(double dial_hz, const std::string& mode, double pitch_hz, double audio_hz);

/// Dial frequency that puts the signal now heard at `audio_hz` onto the
/// listening tone (CW pitch in CW/CWR, or 0 Hz / the dial in USB/LSB).
double click_to_dial_hz(double dial_hz, const std::string& mode, double pitch_hz, double audio_hz);

/// Audio tone of a station at `rf_hz` for the current dial. May fall outside
/// the listen slice.
double rf_to_audio_hz(double dial_hz, const std::string& mode, double pitch_hz, double rf_hz);

/// Parse a frequency typed as MHz (14.060), kHz (14060) or Hz (14060000).
/// Returns 0 if the text is not a usable frequency.
double parse_freq_hz(const std::string& text);

struct SurveyPlan {
    double from_hz = 0;
    double to_hz = 0;
    double step_hz = 500;
    std::vector<double> freqs;
    std::string error;
};

/// Build the list of dial frequencies for a receive-only look-around.
/// `step_hz` is clamped to 200..5000. At most 250 steps.
SurveyPlan make_survey_plan(double from_hz, double to_hz, double step_hz);

/// Typical CW watering-hole frequencies used as beginner band buttons (Hz).
struct BandSpot {
    const char* name;
    double cw_hz;
    double look_from_hz;
    double look_to_hz;
};
const std::vector<BandSpot>& cw_band_spots();

}  // namespace dcw
