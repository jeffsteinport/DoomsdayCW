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

// Click-to-tune mapping, look-around plan, and simulated-band audio.
#include "bandsim.hpp"
#include "rftune.hpp"

#include <cmath>
#include <cstdio>
#include <vector>

using namespace dcw;

static int g_fail = 0, g_pass = 0;
#define CHECK(cond, ...)                                            \
    do {                                                            \
        if (cond) {                                                 \
            ++g_pass;                                               \
        } else {                                                    \
            ++g_fail;                                               \
            std::printf("FAIL %s:%d: ", __FILE__, __LINE__);         \
            std::printf(__VA_ARGS__);                               \
            std::printf("\n");                                      \
        }                                                           \
    } while (0)

int main() {
    std::printf("Tune mapping and simulated band\n");

    CHECK(std::fabs(audio_to_rf_hz(14060000, "CW", 700, 700) - 14060000) < 0.1,
          "CW pitch is the dial frequency");
    CHECK(std::fabs(click_to_dial_hz(14060000, "CW", 700, 1200) - 14060500) < 0.1,
          "clicking 1200 Hz in CW moves the dial up 500 Hz");
    CHECK(std::fabs(click_to_dial_hz(14060000, "CWR", 700, 1200) - 14059500) < 0.1,
          "clicking 1200 Hz in CWR moves the dial down 500 Hz");
    CHECK(std::fabs(rf_to_audio_hz(14060000, "CW", 700, 14060500) - 1200) < 0.1,
          "a station 500 Hz above the dial is heard at 1200 Hz in CW");
    CHECK(std::fabs(click_to_dial_hz(14060000, "CW", 0, 1200) - 14060500) < 0.1,
          "unknown pitch falls back to 700 Hz");

    CHECK(std::fabs(parse_freq_hz("14.060") - 14060000) < 1, "parse MHz");
    CHECK(std::fabs(parse_freq_hz("14060000") - 14060000) < 1, "parse Hz");
    CHECK(parse_freq_hz("nope") == 0, "reject junk frequency");

    SurveyPlan plan = make_survey_plan(14000000, 14010000, 500);
    CHECK(plan.error.empty() && plan.freqs.size() >= 20, "20 kHz look-around has steps");
    CHECK(std::fabs(plan.freqs.front() - 14000000) < 1, "look-around starts at the low edge");
    SurveyPlan wide = make_survey_plan(14000000, 14400000, 500);
    CHECK(!wide.error.empty(), "too-wide look-around is refused");

    BandSim sim(8000);
    sim.set_radio(14060000, "CW", 700);
    std::vector<float> buf(8000);
    sim.fill(buf.data(), buf.size());
    // Station on 14.060 should put energy near 700 Hz. Measure Goertzel-like power.
    auto power_at = [&](double hz) {
        double re = 0, im = 0;
        for (size_t i = 0; i < buf.size(); ++i) {
            double a = 2 * M_PI * hz * double(i) / 8000.0;
            re += buf[i] * std::cos(a);
            im += buf[i] * std::sin(a);
        }
        return re * re + im * im;
    };
    double p700 = power_at(700);
    double p1800 = power_at(1800);
    CHECK(p700 > 20 * p1800, "on 14.060 the 14.060 station is near 700 Hz (p700 %.3g p1800 %.3g)", p700, p1800);

    sim.set_radio(14059500, "CW", 700);
    sim.fill(buf.data(), buf.size());
    double p1200 = power_at(1200);
    double p700b = power_at(700);
    CHECK(p1200 > 8 * p700b, "after tuning 500 Hz down, the 14.060 station moves to 1200 Hz (p1200 %.3g p700 %.3g)",
          p1200, p700b);

    sim.set_radio(14040000, "CW", 700);
    sim.fill(buf.data(), buf.size());
    CHECK(power_at(700) > 20 * power_at(1800), "tuning to 14.040 hears the station on that frequency");

    std::printf("%s (%d passed, %d failed)\n", g_fail ? "FAILED" : "All tune tests passed", g_pass, g_fail);
    return g_fail ? 1 : 0;
}
