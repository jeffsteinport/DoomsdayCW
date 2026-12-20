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
#include "idstate.hpp"

#include <cstdio>
#include <filesystem>
#include <fstream>
#include <sstream>

namespace dcw {

std::string id_state_path(const std::string& config_path) { return config_path + ".id-state"; }

SavedIdState load_id_state(const std::string& path, const std::string& callsign) {
    SavedIdState s;
    std::ifstream f(path);
    if (!f) return s;
    std::string line;
    bool have_ref = false;
    while (std::getline(f, line)) {
        auto eq = line.find('=');
        if (eq == std::string::npos) continue;
        std::string k = line.substr(0, eq), v = line.substr(eq + 1);
        auto trim = [](std::string& x) {
            while (!x.empty() && (x.front() == ' ' || x.front() == '\r')) x.erase(x.begin());
            while (!x.empty() && (x.back() == ' ' || x.back() == '\r')) x.pop_back();
        };
        trim(k);
        trim(v);
        if (k == "callsign") s.callsign = v;
        else if (k == "in_contact") s.in_contact = v == "1";
        else if (k == "ref_utc_ms") {
            try { s.ref_utc_ms = std::stoll(v); have_ref = true; } catch (...) {}
        }
    }
    s.valid = have_ref && s.callsign == callsign;
    return s;
}

bool save_id_state(const std::string& path, const std::string& callsign, bool in_contact, int64_t ref_utc_ms) {
    try {
        std::filesystem::path p(path);
        if (p.has_parent_path()) std::filesystem::create_directories(p.parent_path());
        std::string tmp = path + ".tmp";
        {
            std::ofstream f(tmp, std::ios::trunc);
            if (!f) return false;
            f << "callsign=" << callsign << "\n";
            f << "in_contact=" << (in_contact ? 1 : 0) << "\n";
            f << "ref_utc_ms=" << ref_utc_ms << "\n";
        }
        std::filesystem::rename(tmp, p);
        return true;
    } catch (...) {
        return false;
    }
}

}  // namespace dcw
