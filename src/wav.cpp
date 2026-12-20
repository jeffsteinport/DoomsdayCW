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

#include "wav.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <fstream>
#include <stdexcept>

namespace dcw {

namespace {
uint32_t rd32(const unsigned char* p) {
    return uint32_t(p[0]) | (uint32_t(p[1]) << 8) | (uint32_t(p[2]) << 16) | (uint32_t(p[3]) << 24);
}
uint16_t rd16(const unsigned char* p) { return uint16_t(p[0] | (p[1] << 8)); }
void wr32(std::ostream& o, uint32_t v) {
    unsigned char b[4] = {static_cast<unsigned char>(v), static_cast<unsigned char>(v >> 8),
                          static_cast<unsigned char>(v >> 16), static_cast<unsigned char>(v >> 24)};
    o.write(reinterpret_cast<char*>(b), 4);
}
void wr16(std::ostream& o, uint16_t v) {
    unsigned char b[2] = {static_cast<unsigned char>(v), static_cast<unsigned char>(v >> 8)};
    o.write(reinterpret_cast<char*>(b), 2);
}
}  // namespace

Audio read_wav(const std::string& path) {
    std::ifstream f(path, std::ios::binary);
    if (!f) throw std::runtime_error("cannot open " + path);
    std::vector<unsigned char> buf((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
    if (buf.size() < 12 || std::memcmp(buf.data(), "RIFF", 4) != 0 || std::memcmp(buf.data() + 8, "WAVE", 4) != 0)
        throw std::runtime_error(path + ": not a RIFF/WAVE file");

    int format = 0, channels = 0, bits = 0, rate = 0;
    const unsigned char* data = nullptr;
    size_t data_len = 0;
    size_t pos = 12;
    while (pos + 8 <= buf.size()) {
        const unsigned char* h = buf.data() + pos;
        uint32_t len = rd32(h + 4);
        size_t body = pos + 8;
        size_t avail = std::min<size_t>(len, buf.size() - body);
        if (std::memcmp(h, "fmt ", 4) == 0 && avail >= 16) {
            format = rd16(buf.data() + body);
            channels = rd16(buf.data() + body + 2);
            rate = static_cast<int>(rd32(buf.data() + body + 4));
            bits = rd16(buf.data() + body + 14);
            if (format == 0xFFFE && avail >= 26)  // WAVE_FORMAT_EXTENSIBLE: sub-format GUID starts at byte 24
                format = rd16(buf.data() + body + 24);
        } else if (std::memcmp(h, "data", 4) == 0) {
            data = buf.data() + body;
            data_len = avail;
        }
        pos = body + len + (len & 1);  // chunks are word-aligned
    }
    if (!data || channels <= 0 || rate <= 0) throw std::runtime_error(path + ": missing fmt or data chunk");

    const int bytes = bits / 8;
    if (bytes <= 0) throw std::runtime_error(path + ": bad bit depth");
    const size_t frames = data_len / (static_cast<size_t>(bytes) * channels);
    Audio a;
    a.sample_rate = rate;
    a.samples.resize(frames);
    for (size_t i = 0; i < frames; ++i) {
        double sum = 0;
        for (int c = 0; c < channels; ++c) {
            const unsigned char* p = data + (i * channels + c) * bytes;
            double v = 0;
            if (format == 1) {
                switch (bits) {
                    case 8: v = (int(p[0]) - 128) / 128.0; break;
                    case 16: v = static_cast<int16_t>(rd16(p)) / 32768.0; break;
                    case 24: {
                        int32_t x = int32_t(p[0]) | (int32_t(p[1]) << 8) | (int32_t(p[2]) << 16);
                        if (x & 0x800000) x -= 0x1000000;
                        v = x / 8388608.0;
                        break;
                    }
                    case 32: v = static_cast<int32_t>(rd32(p)) / 2147483648.0; break;
                    default: throw std::runtime_error(path + ": unsupported PCM bit depth");
                }
            } else if (format == 3 && bits == 32) {
                float x;
                uint32_t u = rd32(p);
                std::memcpy(&x, &u, 4);
                v = x;
            } else {
                throw std::runtime_error(path + ": unsupported WAV format (need PCM or 32-bit float)");
            }
            sum += v;
        }
        a.samples[i] = static_cast<float>(sum / channels);
    }
    return a;
}

void write_wav(const std::string& path, const std::vector<float>& samples, int sample_rate) {
    std::ofstream o(path, std::ios::binary);
    if (!o) throw std::runtime_error("cannot write " + path);
    const uint32_t data_bytes = static_cast<uint32_t>(samples.size() * 2);
    o.write("RIFF", 4);
    wr32(o, 36 + data_bytes);
    o.write("WAVE", 4);
    o.write("fmt ", 4);
    wr32(o, 16);
    wr16(o, 1);  // PCM
    wr16(o, 1);  // mono
    wr32(o, static_cast<uint32_t>(sample_rate));
    wr32(o, static_cast<uint32_t>(sample_rate * 2));
    wr16(o, 2);
    wr16(o, 16);
    o.write("data", 4);
    wr32(o, data_bytes);
    for (float s : samples) {
        double v = std::clamp(static_cast<double>(s), -1.0, 1.0);
        wr16(o, static_cast<uint16_t>(static_cast<int16_t>(std::lround(v * 32767.0))));
    }
}

}  // namespace dcw
