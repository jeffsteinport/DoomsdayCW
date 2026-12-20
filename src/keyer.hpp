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
// Serial CW keyer (Phase 3): Morse timing driven onto the DTR or RTS line of
// a serial port, through a simple transistor or opto-isolator keying
// interface.
//
// The keyer only drives a line when the TxGate is enabled. When it opens a
// serial port it first drives both DTR and RTS to the unkeyed state, because
// Linux raises them when a port is opened.
#include <atomic>
#include <memory>
#include <string>
#include <vector>

#include "morse.hpp"
#include "txgate.hpp"

namespace dcw {

enum class KeyLine { Dtr, Rts };

/// Something that can be keyed on or off. Implementations: a serial port
/// (DTR or RTS) and a recorder used by tests and dry runs.
class KeyOutput {
public:
    virtual ~KeyOutput() = default;
    /// Drive the key. Returns false on error.
    virtual bool set(bool down, std::string& err) = 0;
    virtual std::string describe() const = 0;
};

struct LineChange {
    double t_s;   ///< seconds since the start of the transmission
    bool down;
};

/// Records every change with its time. Never touches hardware.
class RecordingKeyOutput : public KeyOutput {
public:
    bool set(bool down, std::string& err) override;
    std::string describe() const override { return "recorded line (no hardware)"; }
    const std::vector<LineChange>& changes() const { return changes_; }
    void start_clock();

private:
    std::vector<LineChange> changes_;
    double t0_ = 0;
    bool started_ = false;
};

/// DTR or RTS of a serial port.
class SerialKeyOutput : public KeyOutput {
public:
    SerialKeyOutput(std::string device, KeyLine line, bool invert = false);
    ~SerialKeyOutput() override;
    /// Open the port and put both DTR and RTS in the unkeyed state.
    bool open(std::string& err);
    void close();
    bool set(bool down, std::string& err) override;
    std::string describe() const override;

private:
    std::string device_;
    KeyLine line_;
    bool invert_;
    int fd_ = -1;
};

struct KeyerOptions {
    double wpm = 20;         ///< sending speed, dit = 1.2 / wpm seconds
    bool realtime = true;    ///< false: do not wait (recorded dry runs)
};

struct KeyerResult {
    bool ok = false;
    bool aborted = false;
    std::string error;
    std::vector<KeyEvent> planned;       ///< planned keying, in dit units
    std::vector<LineChange> planned_changes;  ///< planned line changes, seconds
    double planned_seconds = 0;
    double actual_seconds = 0;
};

/// Plan the keying for a CW text (standard spacing).
std::vector<KeyEvent> plan_keying(const std::string& cw_text);

/// Key a CW text on an output. Refused (nothing opened or driven) unless the
/// gate is enabled. abort_flag, if given, is checked between elements; when it
/// becomes true the key is released and the result is marked aborted.
/// The key is always released at the end.
KeyerResult key_text(const std::string& cw_text, KeyOutput& out, const TxGate& gate,
                     const KeyerOptions& opt, const std::atomic<bool>* abort_flag = nullptr);

}  // namespace dcw
