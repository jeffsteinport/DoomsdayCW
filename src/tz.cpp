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

#include "tz.hpp"

#include <cstdlib>
#include <ctime>
#include <filesystem>
#include <mutex>

namespace dcw {

namespace {
std::mutex g_mu;
std::string g_zone;  // empty = system

std::string fmt(int64_t utc_ms, bool utc) {
    std::time_t t = std::time_t(utc_ms / 1000);
    std::tm tm{};
    char b[64];
    if (utc) {
        gmtime_r(&t, &tm);
        std::strftime(b, sizeof b, "%Y-%m-%d %H:%M:%S UTC", &tm);
        return b;
    }
    std::lock_guard<std::mutex> lk(g_mu);
    if (g_zone.empty()) {
        localtime_r(&t, &tm);
    } else {
        const char* old = std::getenv("TZ");
        std::string saved = old ? old : "";
        bool had = old != nullptr;
        setenv("TZ", g_zone.c_str(), 1);
        tzset();
        localtime_r(&t, &tm);
        if (had) setenv("TZ", saved.c_str(), 1);
        else unsetenv("TZ");
        tzset();
    }
    std::strftime(b, sizeof b, "%Y-%m-%d %H:%M:%S %Z", &tm);
    return b;
}
}  // namespace

bool set_display_timezone(const std::string& zone, std::string& err) {
    if (zone.empty()) {
        std::lock_guard<std::mutex> lk(g_mu);
        g_zone.clear();
        return true;
    }
    if (zone.find("..") != std::string::npos || zone.front() == '/') {
        err = "invalid time zone " + zone;
        return false;
    }
    std::error_code ec;
    bool known = std::filesystem::exists("/usr/share/zoneinfo/" + zone, ec);
    bool posix = zone.find_first_of("0123456789") != std::string::npos;
    if (!known && !posix) {
        err = "unknown time zone " + zone + " (use a name such as America/Detroit)";
        return false;
    }
    std::lock_guard<std::mutex> lk(g_mu);
    g_zone = zone;
    return true;
}

std::string display_timezone() {
    std::lock_guard<std::mutex> lk(g_mu);
    if (!g_zone.empty()) return g_zone;
    if (const char* tz = std::getenv("TZ"))
        if (*tz) return tz;
    std::error_code ec;
    auto p = std::filesystem::read_symlink("/etc/localtime", ec);
    if (!ec) {
        std::string s = p.string();
        auto k = s.find("zoneinfo/");
        if (k != std::string::npos) return s.substr(k + 9);
    }
    return "system local time";
}

std::string zone_time_string(int64_t utc_ms) { return fmt(utc_ms, false); }
std::string utc_time_string(int64_t utc_ms) { return fmt(utc_ms, true); }

}  // namespace dcw
