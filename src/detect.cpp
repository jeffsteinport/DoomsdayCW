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

#include "detect.hpp"
#include "cat.hpp"

#include <algorithm>
#include <filesystem>
#include <fcntl.h>
#include <sys/ioctl.h>
#include <poll.h>
#include <termios.h>
#include <unistd.h>
#include <chrono>

#ifdef DCW_WITH_HAMLIB
#include <hamlib/rig.h>
#endif

namespace dcw {

namespace fs = std::filesystem;

std::vector<std::string> find_serial_ports() {
    std::vector<std::string> out;
    std::error_code ec;
    if (fs::is_directory("/dev/serial/by-id", ec)) {
        for (auto& e : fs::directory_iterator("/dev/serial/by-id", ec)) out.push_back(e.path().string());
    }
    std::vector<std::string> plain;
    for (auto& e : fs::directory_iterator("/dev", ec)) {
        std::string n = e.path().filename().string();
        if (n.rfind("ttyUSB", 0) == 0 || n.rfind("ttyACM", 0) == 0) plain.push_back(e.path().string());
    }
    std::sort(plain.begin(), plain.end());
    // Prefer by-id names; add plain names whose target is not already listed.
    for (auto& p : plain) {
        bool dup = false;
        for (auto& b : out) {
            std::error_code e2;
            if (fs::equivalent(p, b, e2)) dup = true;
        }
        if (!dup) out.push_back(p);
    }
    return out;
}

namespace {

speed_t baud_speed(int b) {
    switch (b) {
        case 4800: return B4800;
        case 9600: return B9600;
        case 19200: return B19200;
        case 57600: return B57600;
        case 115200: return B115200;
        default: return B38400;
    }
}

// Quick listen: send read-only ID/frequency queries (Yaesu/Kenwood text and
// Icom CI-V) and see whether anything at all comes back within half a second.
// A silent port/speed is skipped, so detection does not spend Hamlib's long
// open sequence on every model and speed of a port with nothing attached.
bool port_answers(const std::string& dev, int baud) {
    int fd = ::open(dev.c_str(), O_RDWR | O_NOCTTY | O_NONBLOCK);
    if (fd < 0) return false;
    termios t{};
    if (tcgetattr(fd, &t) != 0) { ::close(fd); return false; }
    cfmakeraw(&t);
    cfsetispeed(&t, baud_speed(baud));
    cfsetospeed(&t, baud_speed(baud));
    t.c_cflag |= CLOCAL | CREAD;
    t.c_cflag &= ~CRTSCTS;
    tcsetattr(fd, TCSANOW, &t);
    int bits = TIOCM_DTR | TIOCM_RTS;
    ioctl(fd, TIOCMBIS, &bits);  // some USB adapters need these asserted to talk
    tcflush(fd, TCIOFLUSH);
    static const std::string queries[] = {
        std::string("ID;"), std::string("FA;"),
        std::string("\xFE\xFE\x00\xE0\x03\xFD", 6),  // CI-V read frequency, broadcast address
    };
    bool got = false;
    for (const auto& q : queries) {
        if (::write(fd, q.data(), q.size()) < 0) break;
        auto end = std::chrono::steady_clock::now() + std::chrono::milliseconds(500);
        while (std::chrono::steady_clock::now() < end) {
            pollfd p{fd, POLLIN, 0};
            if (poll(&p, 1, 50) > 0 && (p.revents & POLLIN)) {
                char b[256];
                ssize_t n = ::read(fd, b, sizeof b);
                if (n > 0) { got = true; break; }
            }
        }
        if (got) break;
    }
    ::close(fd);
    return got;
}


// Model IDs reported by Yaesu "new CAT" radios in answer to ID; (from the
// Yaesu CAT manuals; the FTDX10 manual gives P1 = 0761).
struct YaesuId { const char* id; int model; };
const YaesuId kYaesuIds[] = {
    {"ID0241", 1027}, {"ID0244", 1046}, {"ID0310", 1028}, {"ID0135", 1036},
    {"ID0570", 1035}, {"ID0670", 1035}, {"ID0251", 1029}, {"ID0252", 1029},
    {"ID0583", 1034}, {"ID0761", 1042}, {"ID0101", 1030}, {"ID0102", 1030},
    {"ID0103", 1030}, {"ID0362", 1032}, {"ID0462", 1037}, {"ID0681", 1040},
    {"ID0682", 1044}, {"ID0800", 1049},
};

int yaesu_id_model(const std::string& info) {
    if (info.rfind("ID", 0) != 0 || info.size() < 6) return 0;
    for (auto& y : kYaesuIds)
        if (info.compare(0, 6, y.id) == 0) return y.model;
    return 0;
}

std::string model_label(int model) {
    for (auto& mi : cat_models())
        if (mi.model == model) return mi.mfg + " " + mi.name;
    return "model " + std::to_string(model);
}

// One read-only probe: open, read the frequency, read the ID if the radio
// gives one, close. Never sets anything.
bool probe(const std::string& port, int model, int baud, DetectMatch& out) {
    CatRig rig;
    CatOptions co;
    co.model = model;
    co.device = port;
    co.baud = baud;
    co.short_wait = true;
    std::string err;
    if (!rig.open(co, err)) return false;
    rig.set_reply_wait(400, 0);
    double hz = 0;
    CatResult g = rig.get_freq(hz);
    std::string info = g.ok ? rig.get_info() : std::string();
    rig.close();
    if (!g.ok || !(hz > 0)) return false;
    out.port = port;
    out.model = model;
    out.baud = baud;
    out.freq_hz = hz;
    out.model_name = model_label(model);
    out.id = info;
    return true;
}

}  // namespace

DetectResult detect_radios(const DetectOptions& opt) {
    DetectResult r;
    r.ports_tried = opt.ports.empty() ? find_serial_ports() : opt.ports;
    if (!CatRig::compiled_in()) {
        r.message = "This build has no Hamlib support, so radios cannot be detected.";
        return r;
    }
    if (r.ports_tried.empty()) {
        r.message = "No serial ports found (looked for /dev/ttyUSB*, /dev/ttyACM* and /dev/serial/by-id). "
                    "Connect the radio by USB and try again.";
        return r;
    }
    // Likely models: the FTdx10 first, then other radios that share its CAT
    // language, then common Kenwood, Elecraft and Icom radios.
    std::vector<int> models = opt.models;
    const bool user_models = !models.empty();
    if (models.empty()) models = {1042, 1049, 1040, 1044, 1035, 1036, 1034, 1037, 2031, 2029, 2045, 3073};
    std::vector<int> bauds = opt.bauds;
    if (bauds.empty()) bauds = {0, 38400, 19200, 9600, 4800};

    for (const auto& port : r.ports_tried) {
        std::vector<DetectMatch> found;
        int found_baud = -1;
        std::vector<int> live_bauds;
        for (int baud : bauds) {
            // baud 0 means the model default; listen at the common 38400 first.
            if (port_answers(port, baud > 0 ? baud : 38400)) live_bauds.push_back(baud);
        }
        if (live_bauds.empty()) continue;
        bool identified = false;
        for (int model : models) {
            if (identified) break;
            std::vector<int> try_bauds = found_baud >= 0 ? std::vector<int>{found_baud} : live_bauds;
            for (int baud : try_bauds) {
                ++r.attempts;
                DetectMatch m;
                if (probe(port, model, baud, m)) {
                    if (found_baud < 0) found_baud = baud;
                    found.push_back(m);
                    // A Yaesu ID names the model, so no more models are needed.
                    if (!user_models && yaesu_id_model(m.id) > 0) identified = true;
                    break;
                }
            }
        }
        if (found.empty()) continue;
        // If the radio reported a Yaesu model ID, use it to name the radio.
        std::string id;
        for (auto& m : found)
            if (m.id.rfind("ID", 0) == 0 && m.id.size() >= 6) { id = m.id.substr(0, 6); break; }
        int id_model = 0;
        for (auto& y : kYaesuIds)
            if (id == y.id) id_model = y.model;
        if (id_model > 0 && !user_models) {
            DetectMatch m = found[0];
            for (auto& f : found) if (f.model == id_model) m = f;
            if (m.model != id_model) {
                ++r.attempts;
                DetectMatch m2;
                if (probe(port, id_model, m.baud, m2)) m = m2;
                else { m.model = id_model; m.model_name = model_label(id_model); }
            }
            m.id = id;
            m.id_confirmed = true;
            r.matches.push_back(m);
            continue;
        }
        for (auto& m : found) m.id = id;
        // Several models of the same CAT family can answer the same radio.
        // Keep them all as candidates for the operator to confirm.
        for (auto& m : found) r.matches.push_back(m);
    }

    if (r.matches.empty()) {
        r.message = "No radio answered on ";
        for (size_t i = 0; i < r.ports_tried.size(); ++i) r.message += (i ? ", " : "") + r.ports_tried[i];
        r.message += ". Check the cable, that the radio is on, and its CAT settings, or choose the model by hand.";
    } else if (r.matches.size() == 1) {
        const auto& m = r.matches[0];
        r.message = "Found " + m.model_name + " on " + m.port +
                    (m.id_confirmed ? " (the radio identified itself as " + m.id + ")" : "") +
                    ". Confirm to use it.";
    } else {
        r.message = "More than one match is possible. Choose which radio to use.";
    }
    return r;
}

}  // namespace dcw
