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

#include "keyer.hpp"

#include <fcntl.h>
#include <sys/ioctl.h>
#include <termios.h>
#include <unistd.h>

#include <cerrno>
#include <chrono>
#include <cstring>
#include <thread>

namespace dcw {

namespace {
double now_s() {
    return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
}
}  // namespace

bool RecordingKeyOutput::set(bool down, std::string&) {
    if (!started_) start_clock();
    changes_.push_back({now_s() - t0_, down});
    return true;
}

void RecordingKeyOutput::start_clock() {
    t0_ = now_s();
    started_ = true;
}

SerialKeyOutput::SerialKeyOutput(std::string device, KeyLine line, bool invert)
    : device_(std::move(device)), line_(line), invert_(invert) {}

SerialKeyOutput::~SerialKeyOutput() { close(); }

std::string SerialKeyOutput::describe() const {
    return device_ + " " + (line_ == KeyLine::Dtr ? "DTR" : "RTS") + (invert_ ? " (inverted)" : "");
}

bool SerialKeyOutput::open(std::string& err) {
    close();
    fd_ = ::open(device_.c_str(), O_RDWR | O_NOCTTY | O_NONBLOCK);
    if (fd_ < 0) {
        err = "cannot open " + device_ + ": " + std::strerror(errno);
        return false;
    }
    // Put the key up straight away (opening a serial port raises DTR and RTS).
    if (!set(false, err)) {
        close();
        return false;
    }
    return true;
}

void SerialKeyOutput::close() {
    if (fd_ >= 0) {
        std::string ignored;
        set(false, ignored);
        ::close(fd_);
        fd_ = -1;
    }
}

bool SerialKeyOutput::set(bool down, std::string& err) {
    if (fd_ < 0) {
        err = "serial port not open";
        return false;
    }
    int bit = line_ == KeyLine::Dtr ? TIOCM_DTR : TIOCM_RTS;
    bool high = invert_ ? !down : down;
    int rc = ::ioctl(fd_, high ? TIOCMBIS : TIOCMBIC, &bit);
    if (rc < 0) {
        err = std::string("cannot drive ") + (line_ == KeyLine::Dtr ? "DTR" : "RTS") + " on " + device_ +
              ": " + std::strerror(errno) + " (this device has no modem control lines?)";
        return false;
    }
    return true;
}

std::vector<KeyEvent> plan_keying(const std::string& cw_text) {
    return text_to_keying(cw_text);
}

KeyerResult key_text(const std::string& cw_text, KeyOutput& out, const TxGate& gate,
                     const KeyerOptions& opt, const std::atomic<bool>* abort_flag) {
    KeyerResult r;
    r.planned = plan_keying(cw_text);
    double dit = 1.2 / (opt.wpm > 0 ? opt.wpm : 20);
    double t = 0;
    bool state = false;
    for (const auto& e : r.planned) {
        if (e.on != state) {
            r.planned_changes.push_back({t, e.on});
            state = e.on;
        }
        t += e.units * dit;
    }
    if (state) r.planned_changes.push_back({t, false});
    r.planned_seconds = t;

    if (!gate.allowed()) {
        r.error = gate.refusal("keying");
        return r;
    }
    if (r.planned.empty()) {
        r.error = "nothing to send";
        return r;
    }

    std::string err;
    auto t_start = std::chrono::steady_clock::now();
    auto wait_until = [&](double sec) {
        if (!opt.realtime) return;
        auto target = t_start + std::chrono::duration_cast<std::chrono::steady_clock::duration>(
                                    std::chrono::duration<double>(sec));
        std::this_thread::sleep_until(target);
    };

    if (!out.set(false, err)) {
        r.error = err;
        return r;
    }
    double elapsed = 0;
    for (const auto& e : r.planned) {
        if (abort_flag && abort_flag->load()) {
            r.aborted = true;
            break;
        }
        if (!out.set(e.on, err)) {
            std::string ignored;
            out.set(false, ignored);
            r.error = err;
            return r;
        }
        elapsed += e.units * dit;
        // While an element is held, wake up now and then to notice an abort.
        double next = elapsed;
        if (abort_flag && opt.realtime) {
            double slice_end = elapsed - e.units * dit;
            while (slice_end + 0.02 < next && !abort_flag->load()) {
                slice_end += 0.02;
                wait_until(slice_end);
            }
            if (abort_flag->load()) {
                r.aborted = true;
                break;
            }
        }
        wait_until(next);
    }
    if (!out.set(false, err)) {
        r.error = err;
        return r;
    }
    r.actual_seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - t_start).count();
    r.ok = !r.aborted;
    if (r.aborted) r.error = "sending aborted, key released";
    return r;
}

}  // namespace dcw
