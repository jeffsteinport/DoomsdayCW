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

#include "store.hpp"

#include <sqlite3.h>

#include <chrono>
#include <cstdio>
#include <ctime>
#include <mutex>
#include <stdexcept>

namespace dcw {

namespace {

constexpr const char* kSchema = R"sql(
CREATE TABLE IF NOT EXISTS bursts (
    id             INTEGER PRIMARY KEY AUTOINCREMENT,
    time_utc_ms    INTEGER NOT NULL,
    stream_start_s REAL    NOT NULL DEFAULT 0,
    stream_end_s   REAL    NOT NULL DEFAULT 0,
    tone_hz        REAL    NOT NULL DEFAULT 0,
    wpm            REAL    NOT NULL DEFAULT 0,
    snr_db         REAL    NOT NULL DEFAULT 0,
    source         TEXT    NOT NULL DEFAULT '',
    raw_text       TEXT    NOT NULL,
    llm_status     TEXT    NOT NULL DEFAULT 'pending',
    llm_text       TEXT    NOT NULL DEFAULT '',
    llm_model      TEXT    NOT NULL DEFAULT '',
    llm_seconds    REAL    NOT NULL DEFAULT 0
);
CREATE INDEX IF NOT EXISTS bursts_time ON bursts(time_utc_ms);
CREATE TABLE IF NOT EXISTS meta (
    key   TEXT PRIMARY KEY,
    value TEXT NOT NULL
);
INSERT OR REPLACE INTO meta(key, value) VALUES ('schema_version', '1');
)sql";

[[noreturn]] void fail(sqlite3* db, const std::string& what) {
    std::string msg = what + ": " + (db ? sqlite3_errmsg(db) : "unknown error");
    throw std::runtime_error(msg);
}

void bind_text(sqlite3_stmt* st, int i, const std::string& s) {
    sqlite3_bind_text(st, i, s.c_str(), int(s.size()), SQLITE_TRANSIENT);
}

std::string col_text(sqlite3_stmt* st, int i) {
    const unsigned char* p = sqlite3_column_text(st, i);
    return p ? std::string(reinterpret_cast<const char*>(p)) : std::string();
}

BurstRecord read_row(sqlite3_stmt* st) {
    BurstRecord r;
    r.id = sqlite3_column_int64(st, 0);
    r.time_utc_ms = sqlite3_column_int64(st, 1);
    r.stream_start_s = sqlite3_column_double(st, 2);
    r.stream_end_s = sqlite3_column_double(st, 3);
    r.tone_hz = sqlite3_column_double(st, 4);
    r.wpm = sqlite3_column_double(st, 5);
    r.snr_db = sqlite3_column_double(st, 6);
    r.source = col_text(st, 7);
    r.raw_text = col_text(st, 8);
    r.llm_status = col_text(st, 9);
    r.llm_text = col_text(st, 10);
    r.llm_model = col_text(st, 11);
    r.llm_seconds = sqlite3_column_double(st, 12);
    return r;
}

constexpr const char* kCols =
    "id, time_utc_ms, stream_start_s, stream_end_s, tone_hz, wpm, snr_db, source, raw_text, "
    "llm_status, llm_text, llm_model, llm_seconds";

}  // namespace

struct Store::Impl {
    sqlite3* db = nullptr;
    std::string path;
    mutable std::mutex mu;
};

Store::Store(const std::string& path) : impl_(std::make_unique<Impl>()) {
    impl_->path = path;
    if (sqlite3_open(path.c_str(), &impl_->db) != SQLITE_OK) {
        std::string e = impl_->db ? sqlite3_errmsg(impl_->db) : "out of memory";
        if (impl_->db) sqlite3_close(impl_->db);
        impl_->db = nullptr;
        throw std::runtime_error("cannot open database " + path + ": " + e);
    }
    sqlite3_busy_timeout(impl_->db, 3000);
    char* err = nullptr;
    sqlite3_exec(impl_->db, "PRAGMA journal_mode=WAL;", nullptr, nullptr, nullptr);
    if (sqlite3_exec(impl_->db, kSchema, nullptr, nullptr, &err) != SQLITE_OK) {
        std::string e = err ? err : "error";
        sqlite3_free(err);
        throw std::runtime_error("cannot create schema: " + e);
    }
}

Store::~Store() {
    if (impl_->db) sqlite3_close(impl_->db);
}

const std::string& Store::path() const { return impl_->path; }

int64_t Store::add_burst(const BurstRecord& r) {
    std::lock_guard<std::mutex> lk(impl_->mu);
    std::string sql = "INSERT INTO bursts(time_utc_ms, stream_start_s, stream_end_s, tone_hz, wpm, snr_db, "
                      "source, raw_text, llm_status, llm_text, llm_model, llm_seconds) "
                      "VALUES (?,?,?,?,?,?,?,?,?,?,?,?)";
    sqlite3_stmt* st = nullptr;
    if (sqlite3_prepare_v2(impl_->db, sql.c_str(), -1, &st, nullptr) != SQLITE_OK) fail(impl_->db, "prepare insert");
    sqlite3_bind_int64(st, 1, r.time_utc_ms);
    sqlite3_bind_double(st, 2, r.stream_start_s);
    sqlite3_bind_double(st, 3, r.stream_end_s);
    sqlite3_bind_double(st, 4, r.tone_hz);
    sqlite3_bind_double(st, 5, r.wpm);
    sqlite3_bind_double(st, 6, r.snr_db);
    bind_text(st, 7, r.source);
    bind_text(st, 8, r.raw_text);
    bind_text(st, 9, r.llm_status.empty() ? "pending" : r.llm_status);
    bind_text(st, 10, r.llm_text);
    bind_text(st, 11, r.llm_model);
    sqlite3_bind_double(st, 12, r.llm_seconds);
    int rc = sqlite3_step(st);
    sqlite3_finalize(st);
    if (rc != SQLITE_DONE) fail(impl_->db, "insert burst");
    return sqlite3_last_insert_rowid(impl_->db);
}

void Store::set_llm(int64_t id, const std::string& status, const std::string& text,
                    const std::string& model, double seconds) {
    std::lock_guard<std::mutex> lk(impl_->mu);
    sqlite3_stmt* st = nullptr;
    const char* sql = "UPDATE bursts SET llm_status=?, llm_text=?, llm_model=?, llm_seconds=? WHERE id=?";
    if (sqlite3_prepare_v2(impl_->db, sql, -1, &st, nullptr) != SQLITE_OK) fail(impl_->db, "prepare update");
    bind_text(st, 1, status);
    bind_text(st, 2, text);
    bind_text(st, 3, model);
    sqlite3_bind_double(st, 4, seconds);
    sqlite3_bind_int64(st, 5, id);
    int rc = sqlite3_step(st);
    sqlite3_finalize(st);
    if (rc != SQLITE_DONE) fail(impl_->db, "update llm");
}

void Store::reset_pending() {
    std::lock_guard<std::mutex> lk(impl_->mu);
    sqlite3_exec(impl_->db, "UPDATE bursts SET llm_status='skipped' WHERE llm_status='pending'", nullptr,
                 nullptr, nullptr);
}

std::vector<BurstRecord> Store::recent(int limit) const {
    std::lock_guard<std::mutex> lk(impl_->mu);
    std::string sql = std::string("SELECT ") + kCols + " FROM (SELECT * FROM bursts ORDER BY id DESC LIMIT ?) ORDER BY id ASC";
    sqlite3_stmt* st = nullptr;
    if (sqlite3_prepare_v2(impl_->db, sql.c_str(), -1, &st, nullptr) != SQLITE_OK) fail(impl_->db, "prepare select");
    sqlite3_bind_int(st, 1, limit);
    std::vector<BurstRecord> out;
    while (sqlite3_step(st) == SQLITE_ROW) out.push_back(read_row(st));
    sqlite3_finalize(st);
    return out;
}

bool Store::get(int64_t id, BurstRecord& out) const {
    std::lock_guard<std::mutex> lk(impl_->mu);
    std::string sql = std::string("SELECT ") + kCols + " FROM bursts WHERE id=?";
    sqlite3_stmt* st = nullptr;
    if (sqlite3_prepare_v2(impl_->db, sql.c_str(), -1, &st, nullptr) != SQLITE_OK) fail(impl_->db, "prepare get");
    sqlite3_bind_int64(st, 1, id);
    bool ok = sqlite3_step(st) == SQLITE_ROW;
    if (ok) out = read_row(st);
    sqlite3_finalize(st);
    return ok;
}

int64_t Store::count() const {
    std::lock_guard<std::mutex> lk(impl_->mu);
    sqlite3_stmt* st = nullptr;
    sqlite3_prepare_v2(impl_->db, "SELECT COUNT(*) FROM bursts", -1, &st, nullptr);
    int64_t n = 0;
    if (st && sqlite3_step(st) == SQLITE_ROW) n = sqlite3_column_int64(st, 0);
    sqlite3_finalize(st);
    return n;
}

std::string json_escape(const std::string& s) {
    std::string o;
    o.reserve(s.size() + 8);
    for (unsigned char c : s) {
        switch (c) {
            case '"': o += "\\\""; break;
            case '\\': o += "\\\\"; break;
            case '\n': o += "\\n"; break;
            case '\r': o += "\\r"; break;
            case '\t': o += "\\t"; break;
            default:
                if (c < 0x20) {
                    char b[8];
                    std::snprintf(b, sizeof b, "\\u%04x", c);
                    o += b;
                } else {
                    o += char(c);
                }
        }
    }
    return o;
}

std::string burst_to_json(const BurstRecord& r) {
    char b[512];
    std::snprintf(b, sizeof b,
                  "{\"id\":%lld,\"time_utc_ms\":%lld,\"time_local\":\"%s\",\"stream_start_s\":%.2f,"
                  "\"stream_end_s\":%.2f,\"tone_hz\":%.1f,\"wpm\":%.1f,\"snr_db\":%.1f,",
                  (long long)r.id, (long long)r.time_utc_ms, local_time_string(r.time_utc_ms).c_str(),
                  r.stream_start_s, r.stream_end_s, r.tone_hz, r.wpm, r.snr_db);
    std::string o = b;
    o += "\"source\":\"" + json_escape(r.source) + "\",";
    o += "\"raw_text\":\"" + json_escape(r.raw_text) + "\",";
    o += "\"llm_status\":\"" + json_escape(r.llm_status) + "\",";
    o += "\"llm_text\":\"" + json_escape(r.llm_text) + "\",";
    o += "\"llm_model\":\"" + json_escape(r.llm_model) + "\",";
    std::snprintf(b, sizeof b, "\"llm_seconds\":%.2f}", r.llm_seconds);
    o += b;
    return o;
}

int64_t now_utc_ms() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(
               std::chrono::system_clock::now().time_since_epoch())
        .count();
}

std::string local_time_string(int64_t utc_ms) {
    std::time_t t = std::time_t(utc_ms / 1000);
    std::tm tm{};
    localtime_r(&t, &tm);
    char b[32];
    std::strftime(b, sizeof b, "%Y-%m-%d %H:%M:%S", &tm);
    return b;
}

}  // namespace dcw
