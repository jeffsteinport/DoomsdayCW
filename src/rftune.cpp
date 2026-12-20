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

#include "rftune.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <string>

namespace dcw {

namespace {
std::string upper_mode(std::string mode) {
    for (char& c : mode) c = char(std::toupper(static_cast<unsigned char>(c)));
    return mode;
}

double usable_pitch(double pitch_hz) {
    if (pitch_hz >= 300.0 && pitch_hz <= 1200.0) return pitch_hz;
    return kDefaultCwPitchHz;
}
}  // namespace

bool is_cw_mode(const std::string& mode) {
    std::string m = upper_mode(mode);
    return m == "CW" || m == "CWR";
}

double audio_to_rf_hz(double dial_hz, const std::string& mode, double pitch_hz, double audio_hz) {
    std::string m = upper_mode(mode);
    if (m == "CWR" || m == "LSB") {
        if (m == "CWR") return dial_hz - (audio_hz - usable_pitch(pitch_hz));
        return dial_hz - audio_hz;
    }
    if (m == "CW") return dial_hz + (audio_hz - usable_pitch(pitch_hz));
    return dial_hz + audio_hz;
}

double click_to_dial_hz(double dial_hz, const std::string& mode, double pitch_hz, double audio_hz) {
    // Put the clicked signal on the listening tone: the new dial is the
    // radio frequency of that signal.
    return audio_to_rf_hz(dial_hz, mode, pitch_hz, audio_hz);
}

double rf_to_audio_hz(double dial_hz, const std::string& mode, double pitch_hz, double rf_hz) {
    std::string m = upper_mode(mode);
    if (m == "CWR") return usable_pitch(pitch_hz) - (rf_hz - dial_hz);
    if (m == "CW") return usable_pitch(pitch_hz) + (rf_hz - dial_hz);
    if (m == "LSB") return dial_hz - rf_hz;
    return rf_hz - dial_hz;
}

double parse_freq_hz(const std::string& text) {
    std::string s;
    for (unsigned char c : text) {
        if (c == ',' ) s.push_back('.');
        else if (!std::isspace(c)) s.push_back(char(std::tolower(c)));
    }
    if (s.empty()) return 0;
    std::string unit;
    auto take_unit = [&](const char* u) {
        size_t n = std::char_traits<char>::length(u);
        if (s.size() > n && s.compare(s.size() - n, n, u) == 0) {
            unit = u;
            s.resize(s.size() - n);
            return true;
        }
        return false;
    };
    if (!take_unit("mhz") && !take_unit("khz")) take_unit("hz");
    char* end = nullptr;
    double n = std::strtod(s.c_str(), &end);
    if (!end || end == s.c_str() || *end != '\0' || !(n > 0) || !std::isfinite(n)) return 0;
    if (unit == "mhz") return n * 1e6;
    if (unit == "khz") return n * 1e3;
    if (unit == "hz") return n;
    if (n < 1000.0) return n * 1e6;
    if (n < 100000.0) return n * 1e3;
    return n;
}

SurveyPlan make_survey_plan(double from_hz, double to_hz, double step_hz) {
    SurveyPlan p;
    if (!(from_hz > 0) || !(to_hz > 0)) {
        p.error = "choose a frequency range to look around";
        return p;
    }
    if (to_hz < from_hz) std::swap(from_hz, to_hz);
    if (step_hz <= 0) step_hz = 500;
    step_hz = std::clamp(step_hz, 200.0, 5000.0);
    p.from_hz = from_hz;
    p.to_hz = to_hz;
    p.step_hz = step_hz;
    for (double f = from_hz; f <= to_hz + 0.5; f += step_hz) {
        p.freqs.push_back(f);
        if (p.freqs.size() > 250) {
            p.freqs.clear();
            p.error = "that range is too wide for one look-around; pick a smaller piece of the band";
            return p;
        }
    }
    if (p.freqs.empty() || p.freqs.back() < to_hz - 1.0) p.freqs.push_back(to_hz);
    if (p.freqs.size() < 2) {
        p.error = "the look-around range is too small";
        p.freqs.clear();
    }
    return p;
}

const std::vector<BandSpot>& cw_band_spots() {
    static const std::vector<BandSpot> spots = {
        {"80 m", 3550000, 3500000, 3600000},
        {"40 m", 7030000, 7000000, 7125000},
        {"30 m", 10110000, 10100000, 10150000},
        {"20 m", 14060000, 14000000, 14070000},
        {"17 m", 18080000, 18068000, 18110000},
        {"15 m", 21060000, 21000000, 21070000},
        {"12 m", 24910000, 24890000, 24930000},
        {"10 m", 28060000, 28000000, 28070000},
    };
    return spots;
}

}  // namespace dcw
