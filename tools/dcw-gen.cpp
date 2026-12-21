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

// dcw-gen: write synthetic CW audio to a WAV file.
#include "generator.hpp"
#include "wav.hpp"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <string>

namespace {

void usage() {
    std::cout <<
R"(dcw-gen - make a WAV recording of Morse code (CW) for testing

Usage: dcw-gen -o OUT.wav [options]

Writes a WAV file you can decode with dcw-decode or play into dcw-station
with --wav. No radio is needed.

Signal options (apply to the main signal):
  -t, --text TEXT        message to send (default "CQ CQ DE TEST")
  -w, --wpm WPM          sending speed (default 20)
      --tone HZ          audio tone frequency (default 600)
      --amp A            peak amplitude 0..1 (default 0.5)
      --rise MS          keying edge rise/fall time (default 5)
      --start S          silence before the signal starts, seconds (default 0.5)
      --speed-change C:WPM  change speed from character index C (repeatable)

Channel / band conditions:
  -r, --rate HZ          sample rate (default 8000)
      --snr DB           signal+noise to noise ratio in 500 Hz (default: no noise)
      --noise-band LO:HI band-limit the noise to LO..HI Hz (default: white)
      --qsb DEPTH        fading depth 0..1 (default 0)
      --qsb-period S     fading cycle length in seconds (default 3)
      --qrm-carrier HZ[:AMP]  add a steady interfering carrier (default amp 0.3)
      --qrm-crashes N    add about N random static crashes per minute
      --seed N           random seed (default 1)

Extra signals (a second station in the passband), repeatable:
      --add TEXT@TONE[:WPM[:AMP]]   e.g. --add "TEST DE K2XYZ K@1100:18"

  -h, --help             show this help

Example:
  dcw-gen -o sample.wav -t "CQ CQ DE W1AW K" -w 15 --tone 650 --snr 6 --qsb 0.5
)";
}

bool split(const std::string& s, char sep, std::vector<std::string>& out) {
    out.clear();
    size_t p = 0;
    while (true) {
        size_t q = s.find(sep, p);
        out.push_back(s.substr(p, q == std::string::npos ? q : q - p));
        if (q == std::string::npos) break;
        p = q + 1;
    }
    return true;
}

[[noreturn]] void fail(const std::string& msg) {
    std::cerr << "dcw-gen: " << msg << "\n";
    std::exit(2);
}

}  // namespace

int main(int argc, char** argv) {
    dcw::GeneratorOptions opt;
    dcw::SignalSpec main_sig;
    std::string out_path;
    std::vector<std::string> parts;

    for (int i = 1; i < argc; ++i) {
        std::string a = argv[i];
        auto next = [&]() -> std::string {
            if (i + 1 >= argc) fail("missing value for " + a);
            return argv[++i];
        };
        if (a == "-h" || a == "--help") { usage(); return 0; }
        else if (a == "-o" || a == "--out") out_path = next();
        else if (a == "-t" || a == "--text") main_sig.text = next();
        else if (a == "-w" || a == "--wpm") main_sig.wpm = std::stod(next());
        else if (a == "--tone") main_sig.tone_hz = std::stod(next());
        else if (a == "--amp") main_sig.amplitude = std::stod(next());
        else if (a == "--rise") main_sig.rise_ms = std::stod(next());
        else if (a == "--start") main_sig.start_s = std::stod(next());
        else if (a == "--speed-change") {
            std::string v = next();
            split(v, ':', parts);
            if (parts.size() != 2) fail("--speed-change expects CHAR_INDEX:WPM");
            main_sig.speed_changes.push_back({static_cast<size_t>(std::stoul(parts[0])), std::stod(parts[1])});
        }
        else if (a == "-r" || a == "--rate") opt.sample_rate = std::stoi(next());
        else if (a == "--snr") opt.snr_db = std::stod(next());
        else if (a == "--noise-band") {
            split(next(), ':', parts);
            if (parts.size() != 2) fail("--noise-band expects LO:HI");
            opt.noise_type = dcw::NoiseType::Band;
            opt.noise_band_lo_hz = std::stod(parts[0]);
            opt.noise_band_hi_hz = std::stod(parts[1]);
        }
        else if (a == "--qsb") main_sig.qsb_depth = std::stod(next());
        else if (a == "--qsb-period") main_sig.qsb_period_s = std::stod(next());
        else if (a == "--qrm-carrier") {
            split(next(), ':', parts);
            opt.qrm_carrier_hz = std::stod(parts[0]);
            opt.qrm_carrier_amp = parts.size() > 1 ? std::stod(parts[1]) : 0.3;
        }
        else if (a == "--qrm-crashes") opt.qrm_crashes_per_min = std::stoi(next());
        else if (a == "--seed") opt.seed = std::stoull(next());
        else if (a == "--add") {
            // TEXT@TONE[:WPM[:AMP]] -- split from the right so text may contain ':'
            std::string v = next();
            size_t at = v.rfind('@');
            if (at == std::string::npos) fail("--add expects TEXT@TONE[:WPM[:AMP]]");
            dcw::SignalSpec s;
            s.text = v.substr(0, at);
            split(v.substr(at + 1), ':', parts);
            s.tone_hz = std::stod(parts[0]);
            if (parts.size() > 1) s.wpm = std::stod(parts[1]);
            if (parts.size() > 2) s.amplitude = std::stod(parts[2]);
            s.start_s = 0.8;
            opt.signals.push_back(s);
        }
        else fail("unknown option " + a);
    }
    if (out_path.empty()) { usage(); return 2; }

    opt.signals.insert(opt.signals.begin(), main_sig);
    try {
        auto g = dcw::generate_cw(opt);
        dcw::write_wav(out_path, g.samples, g.sample_rate);
        std::printf("wrote %s: %.2f s, %d Hz, %zu signal(s)\n", out_path.c_str(),
                    double(g.samples.size()) / g.sample_rate, g.sample_rate, g.signals.size());
        for (size_t i = 0; i < g.signals.size(); ++i)
            std::printf("  signal %zu: %.1f Hz, %.1f WPM, %.2f..%.2f s: \"%s\"\n", i + 1,
                        g.signals[i].tone_hz, opt.signals[i].wpm, g.signals[i].start_s,
                        g.signals[i].end_s, opt.signals[i].text.c_str());
    } catch (const std::exception& e) {
        std::cerr << "dcw-gen: " << e.what() << "\n";
        return 1;
    }
    return 0;
}
