#include <cctype>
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

#include "config.hpp"
#include "morse.hpp"

#include <cstdlib>
#include <fstream>
#include <filesystem>
#include <sstream>

namespace dcw {

namespace {
std::string trim(const std::string& s) {
    size_t a = s.find_first_not_of(" \t\r\n");
    if (a == std::string::npos) return "";
    size_t b = s.find_last_not_of(" \t\r\n");
    return s.substr(a, b - a + 1);
}
std::string collapse(const std::string& s) {
    std::istringstream in(s);
    std::string w, out;
    while (in >> w) {
        if (!out.empty()) out += ' ';
        out += w;
    }
    return out;
}
}  // namespace

std::string default_config_path() {
    if (const char* x = std::getenv("XDG_CONFIG_HOME"))
        if (*x) return std::string(x) + "/doomsdaycw/config";
    if (const char* h = std::getenv("HOME"))
        if (*h) return std::string(h) + "/.config/doomsdaycw/config";
    return "doomsdaycw.conf";
}

StationConfig load_config(const std::string& path) {
    StationConfig c;
    std::ifstream f(path);
    if (!f) return c;
    c.path = path;
    c.loaded = true;
    std::string line;
    int n = 0;
    while (std::getline(f, line)) {
        ++n;
        std::string t = trim(line);
        if (t.empty() || t[0] == '#') continue;
        size_t eq = t.find('=');
        if (eq == std::string::npos) {
            c.warnings.push_back("line " + std::to_string(n) + ": expected name = value");
            continue;
        }
        std::string key = trim(t.substr(0, eq));
        std::string val = collapse(trim(t.substr(eq + 1)));
        for (auto& ch : key) ch = char(std::tolower((unsigned char)ch));
        if (key == "callsign" || key == "call" || key == "call_sign") {
            c.callsign = upper_ascii(val);
            std::string clean;
            for (char ch : c.callsign)
                if (std::isalnum((unsigned char)ch) || ch == '/') clean.push_back(ch);
            c.callsign = clean;
        } else if (key == "name") {
            c.name = upper_ascii(val);
        } else if (key == "qth" || key == "location") {
            c.qth = upper_ascii(val);
        } else if (key == "rig_model" || key == "rig") {
            c.rig_model = val;
        } else if (key == "rig_device" || key == "rig_port") {
            c.rig_device = val;
        } else if (key == "rig_baud") {
            c.rig_baud = std::atoi(val.c_str());
        } else if (key == "key_device" || key == "key_port") {
            c.key_device = val;
        } else if (key == "key_line") {
            std::string v = val;
            for (auto& ch : v) ch = char(std::tolower((unsigned char)ch));
            if (v == "dtr" || v == "rts") c.key_line = v;
            else c.warnings.push_back("line " + std::to_string(n) + ": key_line must be dtr or rts");
        } else if (key == "tx_lockout" || key == "lockout") {
            std::string v = val;
            for (auto& ch : v) ch = char(std::tolower((unsigned char)ch));
            c.tx_lockout = (v == "1" || v == "yes" || v == "true" || v == "on");
        } else if (key == "invert_key") {
            std::string v = val;
            for (auto& ch : v) ch = char(std::tolower((unsigned char)ch));
            c.invert_key = (v == "1" || v == "yes" || v == "true" || v == "on");
        } else if (key == "timezone" || key == "tz" || key == "time_zone") {
            c.timezone = val;
        } else if (key == "wpm" || key == "speed") {
            double v = std::atof(val.c_str());
            if (v >= 3 && v <= 60) c.wpm = v;
            else c.warnings.push_back("line " + std::to_string(n) + ": wpm must be between 3 and 60");
        } else {
            c.warnings.push_back("line " + std::to_string(n) + ": unknown setting " + key);
        }
    }
    return c;
}


bool save_config_values(const std::string& path, const std::vector<std::pair<std::string, std::string>>& kv,
                        std::string& err) {
    namespace fs = std::filesystem;
    std::vector<std::string> lines;
    {
        std::ifstream in(path);
        std::string l;
        while (std::getline(in, l)) lines.push_back(l);
    }
    auto key_of = [](const std::string& l) {
        std::string t = trim(l);
        if (t.empty() || t[0] == '#') return std::string();
        size_t eq = t.find('=');
        if (eq == std::string::npos) return std::string();
        std::string k = trim(t.substr(0, eq));
        for (auto& c : k) c = char(std::tolower((unsigned char)c));
        return k;
    };
    for (const auto& [k0, v] : kv) {
        std::string k = k0;
        for (auto& c : k) c = char(std::tolower((unsigned char)c));
        bool done = false;
        for (auto& l : lines) {
            if (key_of(l) == k) {
                l = k + " = " + v;
                done = true;
                break;
            }
        }
        if (!done) lines.push_back(k + " = " + v);
    }
    std::error_code ec;
    fs::create_directories(fs::path(path).parent_path(), ec);
    std::string tmp = path + ".tmp";
    {
        std::ofstream out(tmp);
        if (!out) {
            err = "cannot write " + tmp;
            return false;
        }
        for (auto& l : lines) out << l << "\n";
    }
    fs::rename(tmp, path, ec);
    if (ec) {
        err = "cannot replace " + path + ": " + ec.message();
        return false;
    }
    return true;
}

}  // namespace dcw
