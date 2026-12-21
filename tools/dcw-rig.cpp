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

// dcw-rig: Phase 3 radio control and keyboard sending.
//
//   dcw-rig cat      read/set frequency, mode and PTT through Hamlib
//   dcw-rig models   list Hamlib rig models
//   dcw-rig preview  turn typed English into CW abbreviations (never keys)
//   dcw-rig send     key CW text on a serial DTR/RTS line
//
// Sending is off by default. Only --enable-tx lets "send" drive the keying
// line or lets "cat --set-ptt on" switch the radio to transmit.
#include "cat.hpp"
#include "config.hpp"
#include "replies.hpp"
#include "stationid.hpp"
#include "idstate.hpp"
#include "keyer.hpp"
#include "sendtext.hpp"
#include "txgate.hpp"

#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <fstream>
#include <iostream>
#include <string>
#include <vector>
#include <chrono>
#include <algorithm>

using namespace dcw;

namespace {

std::atomic<bool> g_abort{false};
void on_signal(int) { g_abort = true; }

void usage() {
    std::cout <<
R"(dcw-rig - control a radio and send Morse code from typed English

Usage:
  dcw-rig cat [rig options] [actions]
  dcw-rig models [FILTER]
  dcw-rig preview [options] TEXT...
  dcw-rig send [options] TEXT...
  dcw-rig replies [--config FILE] HEARD...
  dcw-rig config [--config FILE]

Radio control talks to the radio over a serial cable. "cat" means that
control link. Sending stays off unless --enable-tx is given.

Rig options (cat):
  --model NAME|NUM   radio model: dummy, ftdx10, or a model number (default dummy)
  --rig-device PATH  serial port for radio control, e.g. /dev/ttyUSB0
  --baud N           serial speed (default: the model's default)

Actions (cat), done in this order:
  --set-freq HZ      set the frequency
  --set-mode MODE    set the mode, e.g. CW, CWR, USB
  --set-ptt on|off   start or stop transmitting; "on" needs --enable-tx
  --status           read and print frequency, mode and transmit state (default)

Station config (preview, send, replies, config):
  --config FILE      config file (default ~/.config/doomsdaycw/config)

Send options:
  --add-id           add "DE <your call sign>" if it is not already in the message
  --literal          TEXT is already CW abbreviations; do not convert English
  --wpm N            sending speed (default 20)
  --key-device PATH  serial port whose DTR or RTS keys the radio
  --key-line dtr|rts which line keys (default dtr)
  --invert-key       key when the line is low instead of high
  --dry-run          do not open any port; record the keying line changes
  --record FILE      write the line changes (seconds, state) to FILE
  --enable-tx        allow sending (without it, send only shows what would be sent)

preview and send always print what was typed and what will be sent.
Ordinary words that have no CW abbreviation are sent spelled out.
replies shows suggested replies to a received message. It never sends.
Sending is disabled unless --enable-tx is given. Nothing is keyed by default.
)";
}

std::string join(const std::vector<std::string>& v, size_t from) {
    std::string s;
    for (size_t i = from; i < v.size(); ++i) {
        if (!s.empty()) s += ' ';
        s += v[i];
    }
    return s;
}

void print_prep(const SendPrep& p, bool literal) {
    std::printf("typed:   %s\n", p.typed.c_str());
    std::printf("send:    %s\n", p.cw.c_str());
    std::printf("english: %s\n", p.english.c_str());
    if (literal) std::printf("(literal: typed text treated as CW abbreviations)\n");
    if (!p.skipped.empty())
        std::printf("note:    cannot send these characters in Morse, they are skipped: %s\n", p.skipped.c_str());
}

void print_station(const StationConfig& c) {
    std::printf("station: call sign %s, name %s, location %s, speed %.0f WPM%s%s\n",
                c.callsign.empty() ? "(not set)" : c.callsign.c_str(),
                c.name.empty() ? "(not set)" : c.name.c_str(), c.qth.empty() ? "(not set)" : c.qth.c_str(),
                c.wpm, c.loaded ? ", config " : ", no config file at ", c.loaded ? c.path.c_str() : default_config_path().c_str());
    for (auto& w : c.warnings) std::printf("config:  %s\n", w.c_str());
}

// Pull --config FILE out of the arguments.
std::string take_config(std::vector<std::string>& a) {
    std::string path = default_config_path();
    for (size_t i = 0; i < a.size(); ++i) {
        if (a[i] == "--config" && i + 1 < a.size()) {
            path = a[i + 1];
            a.erase(a.begin() + long(i), a.begin() + long(i) + 2);
            break;
        }
    }
    return path;
}

int cmd_preview(std::vector<std::string> a) {
    StationConfig cfg = load_config(take_config(a));
    bool literal = false, add_id = false;
    std::vector<std::string> words;
    for (auto& s : a) {
        if (s == "--literal") literal = true;
        else if (s == "--add-id") add_id = true;
        else words.push_back(s);
    }
    if (words.empty()) {
        std::cerr << "dcw-rig preview: no text\n";
        return 2;
    }
    SendPrep p = prepare_send(join(words, 0), literal);
    print_station(cfg);
    print_prep(p, literal);
    IdPlan id = plan_identification(p.cw, cfg.callsign, ends_contact(p.cw), add_id);
    if (id.id_added || !id.note.empty()) {
        std::printf("with id: %s\n", id.cw.c_str());
        std::printf("note:    %s\n", id.note.c_str());
    }
    return 0;
}

int cmd_replies(std::vector<std::string> a) {
    StationConfig cfg = load_config(take_config(a));
    if (a.empty()) {
        std::cerr << "dcw-rig replies: no received text\n";
        return 2;
    }
    std::string heard = join(a, 0);
    ReplyPlan p = suggest_replies(heard, cfg);
    print_station(cfg);
    std::printf("heard:   %s\n", heard.c_str());
    std::printf("about:   %s\n", p.summary.c_str());
    for (auto& r : p.replies) {
        std::printf("reply:   %s\n", r.label.c_str());
        std::printf("  send:    %s\n", r.cw.c_str());
        std::printf("  english: %s\n", r.english.c_str());
    }
    std::printf("custom:  you can always type your own message instead\n");
    return 0;
}

int cmd_config(std::vector<std::string> a) {
    std::string path = take_config(a);
    StationConfig cfg = load_config(path);
    print_station(cfg);
    return 0;
}

int cmd_models(const std::vector<std::string>& a) {
    if (!CatRig::compiled_in()) {
        std::cerr << "dcw-rig: built without Hamlib\n";
        return 1;
    }
    std::string filter = a.empty() ? "" : a[0];
    for (auto& c : filter) c = char(std::tolower((unsigned char)c));
    for (const auto& line : cat_model_list()) {
        std::string low = line;
        for (auto& c : low) c = char(std::tolower((unsigned char)c));
        if (filter.empty() || low.find(filter) != std::string::npos) std::cout << line << "\n";
    }
    return 0;
}

int cmd_cat(const std::vector<std::string>& a) {
    CatOptions opt;
    opt.model = 1;
    bool have_freq = false, have_mode = false, have_ptt = false, ptt_on = false, status = false;
    double freq = 0;
    std::string mode;
    TxGate gate;
    for (size_t i = 0; i < a.size(); ++i) {
        const std::string& s = a[i];
        auto need = [&](const char* what) -> std::string {
            if (i + 1 >= a.size()) {
                std::cerr << "dcw-rig cat: " << what << " needs a value\n";
                std::exit(2);
            }
            return a[++i];
        };
        if (s == "--model") {
            std::string m = need("--model");
            opt.model = cat_model_from_string(m);
            if (opt.model < 0) {
                std::cerr << "dcw-rig cat: unknown model " << m << " (see dcw-rig models)\n";
                return 2;
            }
        } else if (s == "--rig-device") opt.device = need("--rig-device");
        else if (s == "--baud") opt.baud = std::atoi(need("--baud").c_str());
        else if (s == "--set-freq") { freq = std::atof(need("--set-freq").c_str()); have_freq = true; }
        else if (s == "--set-mode") { mode = need("--set-mode"); have_mode = true; }
        else if (s == "--set-ptt") {
            std::string v = need("--set-ptt");
            if (v == "on" || v == "1") ptt_on = true;
            else if (v == "off" || v == "0") ptt_on = false;
            else { std::cerr << "dcw-rig cat: --set-ptt expects on or off\n"; return 2; }
            have_ptt = true;
        } else if (s == "--status") status = true;
        else if (s == "--enable-tx") gate.enable();
        else if (s == "-h" || s == "--help") { usage(); return 0; }
        else { std::cerr << "dcw-rig cat: unknown option " << s << "\n"; return 2; }
    }
    if (!have_freq && !have_mode && !have_ptt) status = true;

    std::printf("sending: %s\n", gate.enabled() ? "ENABLED (--enable-tx)" : "disabled");
    if (load_config(default_config_path()).tx_lockout) gate.set_lockout(true);
    if (gate.lockout()) std::printf("transmit lockout: ON\n");
    if (have_ptt && ptt_on && !gate.allowed()) {
        std::cerr << gate.refusal("PTT on") << "\n";
        return 3;
    }

    CatRig rig;
    std::string err;
    if (!rig.open(opt, err)) {
        std::cerr << "dcw-rig cat: " << err << "\n";
        return 1;
    }
    std::printf("rig:     %s\n", rig.model_name().c_str());
    int rc_out = 0;
    auto report = [&](const char* what, const CatResult& r) {
        if (!r.ok) {
            std::cerr << "dcw-rig cat: " << what << " failed: " << r.error << "\n";
            rc_out = 1;
        }
    };
    if (have_freq) {
        report("set frequency", rig.set_freq(freq));
    }
    if (have_mode) {
        report("set mode", rig.set_mode(mode));
    }
    if (have_ptt) {
        CatResult r = rig.set_ptt(ptt_on, gate);
        report("set PTT", r);
        if (r.ok) std::printf("ptt set: %s\n", ptt_on ? "on" : "off");
    }
    if (status || rc_out == 0) {
        double hz = 0;
        CatResult r = rig.get_freq(hz);
        if (r.ok) std::printf("freq:    %.0f Hz\n", hz);
        else report("get frequency", r);
        std::string m;
        long pb = 0;
        r = rig.get_mode(m, pb);
        if (r.ok) std::printf("mode:    %s (passband %ld Hz)\n", m.c_str(), pb);
        else report("get mode", r);
        bool on = false;
        r = rig.get_ptt(on);
        if (r.ok) std::printf("ptt:     %s\n", on ? "on" : "off");
        else std::printf("ptt:     unknown (%s)\n", r.error.c_str());
    }
    rig.close();
    return rc_out;
}

int cmd_send(std::vector<std::string> a) {
    StationConfig cfg = load_config(take_config(a));
    bool literal = false, dry = false, invert = false, add_id = false, wpm_set = false;
    double wpm = cfg.wpm;
    std::string device, record;
    KeyLine line = KeyLine::Dtr;
    TxGate gate;
    std::vector<std::string> words;
    for (size_t i = 0; i < a.size(); ++i) {
        const std::string& s = a[i];
        auto need = [&](const char* what) -> std::string {
            if (i + 1 >= a.size()) {
                std::cerr << "dcw-rig send: " << what << " needs a value\n";
                std::exit(2);
            }
            return a[++i];
        };
        if (s == "--literal") literal = true;
        else if (s == "--dry-run") dry = true;
        else if (s == "--invert-key") invert = true;
        else if (s == "--wpm") { wpm = std::atof(need("--wpm").c_str()); wpm_set = true; }
        else if (s == "--add-id") add_id = true;
        else if (s == "--key-device") device = need("--key-device");
        else if (s == "--record") record = need("--record");
        else if (s == "--key-line") {
            std::string v = need("--key-line");
            if (v == "dtr") line = KeyLine::Dtr;
            else if (v == "rts") line = KeyLine::Rts;
            else { std::cerr << "dcw-rig send: --key-line expects dtr or rts\n"; return 2; }
        } else if (s == "--enable-tx") gate.enable();
        else if (s == "-h" || s == "--help") { usage(); return 0; }
        else if (s.rfind("--", 0) == 0) { std::cerr << "dcw-rig send: unknown option " << s << "\n"; return 2; }
        else words.push_back(s);
    }
    if (words.empty()) {
        std::cerr << "dcw-rig send: no text\n";
        return 2;
    }
    if (wpm < 3 || wpm > 60) {
        std::cerr << "dcw-rig send: --wpm must be between 3 and 60\n";
        return 2;
    }
    SendPrep p = prepare_send(join(words, 0), literal);
    print_station(cfg);
    print_prep(p, literal);
    // Shared 10-minute identification timer (same file dcw-station uses).
    const std::string cfg_path = cfg.path.empty() ? default_config_path() : cfg.path;
    const std::string id_file = id_state_path(cfg_path);
    auto wall_ms = []() -> int64_t {
        return std::chrono::duration_cast<std::chrono::milliseconds>(
                   std::chrono::system_clock::now().time_since_epoch()).count();
    };
    IdentificationTracker ids;
    {
        SavedIdState st = load_id_state(id_file, cfg.callsign);
        if (st.valid) {
            double since = double(wall_ms() - st.ref_utc_ms) / 1000.0;
            ids.restore(st.in_contact, since < 0 ? 0 : since, 0);
        }
    }
    bool due = ids.due(0);
    IdPlan id = plan_identification(p.cw, cfg.callsign, ends_contact(p.cw), add_id || due);
    if (due && id.id_added && !ends_contact(p.cw))
        id.note = "Identification DE " + cfg.callsign + " added because 10 minutes have passed since this station last identified.";
    if (due && cfg.callsign.empty())
        id.note = "Identification is due, but your call sign is not set in the config file, so none was added.";
    if (id.id_added) {
        p.cw = id.cw;
        std::printf("with id: %s\n", p.cw.c_str());
    }
    if (!id.note.empty()) std::printf("note:    %s\n", id.note.c_str());
    std::printf("speed:   %.0f WPM%s\n", wpm, wpm_set ? "" : " (default from config or 20)");
    std::printf("sending: %s\n", gate.enabled() ? "ENABLED (--enable-tx)" : "disabled");

    KeyerOptions kopt;
    kopt.wpm = wpm;

    if (cfg.tx_lockout) gate.set_lockout(true);
    if (gate.lockout()) std::printf("transmit lockout: ON (nothing will be sent)\n");
    if (!gate.allowed()) {
        // Show the planned keying, but do not open or drive anything.
        RecordingKeyOutput rec;
        KeyerResult r = key_text(p.cw, rec, TxGate(true), [&] { KeyerOptions o = kopt; o.realtime = false; return o; }());
        std::printf("planned: %.2f s of keying, %zu line changes (not sent)\n", r.planned_seconds,
                    r.planned_changes.size());
        if (gate.lockout()) std::printf("not sent: the transmit lockout is on\n");
        else std::printf("not sent: sending is not enabled (add --enable-tx to allow it)\n");
        if (!record.empty()) {
            std::ofstream f(record);
            for (auto& c : r.planned_changes) f << c.t_s << " " << (c.down ? "down" : "up") << "\n";
        }
        return 0;
    }

    std::unique_ptr<KeyOutput> out;
    std::unique_ptr<SerialKeyOutput> serial;
    RecordingKeyOutput rec;
    if (dry || device.empty()) {
        if (device.empty() && !dry) {
            std::cerr << "dcw-rig send: no --key-device given, doing a dry run (nothing is keyed)\n";
        }
        kopt.realtime = true;
        out.reset();
    } else {
        serial = std::make_unique<SerialKeyOutput>(device, line, invert);
        std::string err;
        if (!serial->open(err)) {
            std::cerr << "dcw-rig send: " << err << "\n";
            return 1;
        }
    }
    KeyOutput& o = serial ? static_cast<KeyOutput&>(*serial) : static_cast<KeyOutput&>(rec);
    std::printf("keying:  %s\n", o.describe().c_str());
    std::signal(SIGINT, on_signal);
    std::signal(SIGTERM, on_signal);
    KeyerResult r = key_text(p.cw, o, gate, kopt, &g_abort);
    if (serial) serial->close();
    if (!r.ok) {
        std::cerr << "dcw-rig send: " << r.error << "\n";
        return r.aborted ? 4 : 1;
    }
    std::printf("sent:    %.2f s (planned %.2f s)\n", r.actual_seconds, r.planned_seconds);
    if (serial) {
        // Only a real keying of the serial port counts as a transmission.
        ids.note_sent(0, contains_id(p.cw, cfg.callsign), ends_contact(p.cw));
        double since = ids.since_ref_s(0);
        save_id_state(id_file, cfg.callsign, ids.in_contact(), wall_ms() - int64_t(std::max(0.0, since) * 1000.0));
    }
    if (!record.empty()) {
        std::ofstream f(record);
        if (!serial) {
            for (auto& c : rec.changes()) f << c.t_s << " " << (c.down ? "down" : "up") << "\n";
        } else {
            for (auto& c : r.planned_changes) f << c.t_s << " " << (c.down ? "down" : "up") << " (planned)\n";
        }
    }
    return 0;
}

}  // namespace

int main(int argc, char** argv) {
    std::vector<std::string> a(argv + 1, argv + argc);
    if (a.empty() || a[0] == "-h" || a[0] == "--help") {
        usage();
        return a.empty() ? 2 : 0;
    }
    std::string cmd = a[0];
    a.erase(a.begin());
    if (cmd == "preview") return cmd_preview(a);
    if (cmd == "replies") return cmd_replies(a);
    if (cmd == "config") return cmd_config(a);
    if (cmd == "models") return cmd_models(a);
    if (cmd == "cat") return cmd_cat(a);
    if (cmd == "send") return cmd_send(a);
    std::cerr << "dcw-rig: unknown command " << cmd << "\n";
    usage();
    return 2;
}
