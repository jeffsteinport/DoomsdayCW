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

// dcw-decode: decode CW from a WAV file and print the raw decoded text for
// every CW signal found in the passband.
#include "decoder.hpp"
#include "wav.hpp"

#include <cstdio>
#include <cstdlib>
#include <iostream>
#include <string>

namespace {

void usage() {
    std::cout <<
R"(dcw-decode - decode Morse code (CW) from a WAV recording

Usage: dcw-decode FILE.wav [options]

Reads a WAV file and prints the raw decoded text for every Morse signal
found. Nothing is rewritten or corrected. For live listening, use
dcw-station instead.

  --min-freq HZ     lowest tone to search for (default 200)
  --max-freq HZ     highest tone to search for (default 3000)
  --max-channels N  maximum simultaneous signals (default 6)
  --speed-track     also print the speed of each part of the message
  -h, --help        show this help

Output: one block per detected signal, with tone pitch, estimated speed
in words per minute, and the raw decoded text.
)";
}

}  // namespace

int main(int argc, char** argv) {
    std::string path;
    dcw::DecoderOptions opt;
    bool speed_track = false;
    for (int i = 1; i < argc; ++i) {
        std::string a = argv[i];
        auto next = [&]() -> std::string {
            if (i + 1 >= argc) { std::cerr << "missing value for " << a << "\n"; std::exit(2); }
            return argv[++i];
        };
        if (a == "-h" || a == "--help") { usage(); return 0; }
        else if (a == "--min-freq") opt.min_freq_hz = std::stod(next());
        else if (a == "--max-freq") opt.max_freq_hz = std::stod(next());
        else if (a == "--max-channels") opt.max_channels = std::stoi(next());
        else if (a == "--speed-track") speed_track = true;
        else if (!a.empty() && a[0] == '-') { std::cerr << "unknown option " << a << "\n"; return 2; }
        else path = a;
    }
    if (path.empty()) { usage(); return 2; }

    try {
        dcw::Audio a = dcw::read_wav(path);
        auto r = dcw::decode_cw(a.samples, a.sample_rate, opt);
        std::printf("%s: %.2f s, %d Hz, %zu CW signal(s) found\n", path.c_str(), r.duration_s,
                    a.sample_rate, r.channels.size());
        int n = 0;
        for (const auto& c : r.channels) {
            std::printf("\n[signal %d] tone %.1f Hz, %.1f WPM, contrast %.1f dB\n", ++n, c.tone_hz,
                        c.wpm, c.snr_db);
            std::printf("raw: %s\n", c.text.c_str());
            if (speed_track && c.segments.size() > 1) {
                for (const auto& s : c.segments)
                    std::printf("  %6.2f-%6.2f s  %5.1f WPM  %s\n", s.start_s, s.end_s, s.wpm,
                                s.text.c_str());
            }
        }
    } catch (const std::exception& e) {
        std::cerr << "dcw-decode: " << e.what() << "\n";
        return 1;
    }
    return 0;
}
