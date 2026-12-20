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
// SQLite log of decoded bursts (Phase 2).
//
// Every completed burst is stored with its raw decoded text. The language
// model result, if any, is stored in separate columns; the raw text is never
// modified.
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace dcw {

struct BurstRecord {
    int64_t id = 0;
    int64_t time_utc_ms = 0;    ///< wall-clock time the burst ended (ms since epoch, UTC)
    double stream_start_s = 0;  ///< start within the audio stream
    double stream_end_s = 0;
    double tone_hz = 0;
    double wpm = 0;
    double snr_db = 0;
    std::string source;         ///< e.g. "wav:file.wav" or "alsa:default"
    std::string raw_text;       ///< raw decoded CW, always kept
    std::string llm_status;     ///< pending | done | unavailable | error | skipped
    std::string llm_text;       ///< model output (cleaned / translated), may be empty
    std::string llm_model;      ///< model file name used
    double llm_seconds = 0;     ///< time the model took
};

class Store {
public:
    /// Open or create the database. Use ":memory:" for a temporary database.
    /// Throws std::runtime_error on failure.
    explicit Store(const std::string& path);
    ~Store();
    Store(const Store&) = delete;
    Store& operator=(const Store&) = delete;

    /// Insert a burst; returns its id.
    int64_t add_burst(const BurstRecord& rec);

    /// Store the model result for a burst.
    void set_llm(int64_t id, const std::string& status, const std::string& text,
                 const std::string& model, double seconds);

    /// Mark bursts left "pending" (e.g. after a restart) as skipped.
    void reset_pending();

    /// Most recent bursts, oldest first.
    std::vector<BurstRecord> recent(int limit) const;
    bool get(int64_t id, BurstRecord& out) const;
    int64_t count() const;

    const std::string& path() const;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

/// JSON text for one record (UTF-8, escaped).
std::string burst_to_json(const BurstRecord& r);
std::string json_escape(const std::string& s);

/// Current wall-clock time, ms since the Unix epoch.
int64_t now_utc_ms();
/// "YYYY-MM-DD HH:MM:SS" in local time.
std::string local_time_string(int64_t utc_ms);

}  // namespace dcw
