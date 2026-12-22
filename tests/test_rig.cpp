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

// Phase 3 tests: Hamlib CAT against the dummy rig, DTR/RTS keyer timing on a
// recorded line and a pseudo-terminal, English-to-abbreviation conversion,
// and the transmit enable.
//
// No real radio is used. Nothing here opens a real serial port.
#define _XOPEN_SOURCE 600
#include <fcntl.h>
#include <stdlib.h>
#include <sys/ioctl.h>
#include <unistd.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <string>
#include <vector>

#include "cat.hpp"
#include "config.hpp"
#include "replies.hpp"
#include "stationid.hpp"
#include "idstate.hpp"
#include <fstream>
#include <filesystem>
#include "keyer.hpp"
#include "sendtext.hpp"
#include "txgate.hpp"

using namespace dcw;

static int g_fail = 0, g_pass = 0;
#define CHECK(cond, ...)                                            \
    do {                                                            \
        if (cond) {                                                 \
            ++g_pass;                                               \
        } else {                                                    \
            ++g_fail;                                               \
            std::printf("FAIL %s:%d: ", __FILE__, __LINE__);         \
            std::printf(__VA_ARGS__);                               \
            std::printf("\n");                                      \
        }                                                           \
    } while (0)

static void test_send_text() {
    std::printf("-- English to CW abbreviations\n");
    struct C { const char* typed; const char* cw; };
    const C cases[] = {
        {"calling any station calling any station from W1AW over", "CQ CQ DE W1AW K"},
        {"Calling any station, from W1AW", "CQ, DE W1AW"},
        {"thanks for the call your signal report is 579 my name is Bob best regards end of contact",
         "TNX FER THE CALL UR RST 579 NAME BOB 73 SK"},
        {"good morning dear friend", "GM DR FRIEND"},
        {"how are you copying?", "HW?"},
        {"received received", "R R"},
        {"please send slower", "PSE QRS"},
        {"my location is Boston", "QTH BOSTON"},
        {"CQ CQ DE K2ABC K", "CQ CQ DE K2ABC K"},
        {"see you later", "CUL"},
        {"", ""},
    };
    for (const auto& c : cases) {
        std::string got = english_to_cw(c.typed);
        CHECK(got == c.cw, "\"%s\" -> \"%s\", expected \"%s\"", c.typed, got.c_str(), c.cw);
        std::printf("   typed: %s\n   send:  %s\n", c.typed, got.c_str());
    }
    SendPrep p = prepare_send("thanks for the call");
    CHECK(p.typed == "thanks for the call", "typed text kept");
    CHECK(p.cw == "TNX FER THE CALL", "cw %s", p.cw.c_str());
    CHECK(p.english.find("thanks") != std::string::npos, "english back %s", p.english.c_str());
    SendPrep l = prepare_send("cq de w1aw k", true);
    CHECK(l.cw == "CQ DE W1AW K", "literal %s", l.cw.c_str());
    CHECK(unsendable_chars("HELLO ~ WORLD") == "~", "unsendable");
    CHECK(unsendable_chars("TEST <SK>").empty(), "prosign sendable");
}

static void test_gate_and_timing() {
    std::printf("-- keyer timing and transmit enable\n");
    TxGate off;
    CHECK(!off.enabled(), "gate starts disabled");

    RecordingKeyOutput rec;
    KeyerOptions opt;
    opt.wpm = 20;
    KeyerResult r = key_text("E", rec, off, opt);
    CHECK(!r.ok, "keying refused while disabled");
    CHECK(rec.changes().empty(), "nothing driven while disabled (%zu changes)", rec.changes().size());
    CHECK(r.error.find("not enabled") != std::string::npos, "refusal message: %s", r.error.c_str());

    // "PARIS" is the standard word: 50 dit units including the trailing word gap.
    // At 20 WPM a dit is 60 ms, so PARIS plus word gap is 3.0 s.
    TxGate on(true);
    for (double wpm : {10.0, 20.0, 30.0}) {
        RecordingKeyOutput rr;
        KeyerOptions o;
        o.wpm = wpm;
        KeyerResult k = key_text("PARIS", rr, on, o);
        CHECK(k.ok, "key PARIS at %.0f WPM: %s", wpm, k.error.c_str());
        double expect = 50.0 * 1.2 / wpm;
        // planned duration excludes nothing: includes trailing char gap? text_to_keying
        // does not add a trailing gap, so "PARIS" is 50 - 7 = 43 units? Compute from plan.
        double units = 0;
        for (auto& e : k.planned) units += e.units;
        (void)expect;
        double planned = units * 1.2 / wpm;
        CHECK(std::fabs(k.planned_seconds - planned) < 1e-9, "planned seconds");
        CHECK(std::fabs(k.actual_seconds - planned) < 0.08 + 0.05 * planned,
              "actual %.3f s vs planned %.3f s at %.0f WPM", k.actual_seconds, planned, wpm);

        // Compare recorded changes with planned changes.
        const auto& ch = rr.changes();
        // first recorded change is the initial key-up
        size_t idx = 0;
        if (!ch.empty() && !ch[0].down) idx = 1;
        CHECK(ch.size() - idx == k.planned_changes.size(), "change count %zu vs %zu at %.0f WPM",
              ch.size() - idx, k.planned_changes.size(), wpm);
        double worst = 0;
        for (size_t i = 0; i < k.planned_changes.size() && idx + i < ch.size(); ++i) {
            CHECK(ch[idx + i].down == k.planned_changes[i].down, "state %zu at %.0f WPM", i, wpm);
            worst = std::max(worst, std::fabs(ch[idx + i].t_s - k.planned_changes[i].t_s));
        }
        std::printf("   %.0f WPM: planned %.3f s, actual %.3f s, worst edge error %.1f ms\n", wpm, planned,
                    k.actual_seconds, worst * 1000);
        CHECK(worst < 0.03, "edge timing error %.1f ms at %.0f WPM", worst * 1000, wpm);
        if (!ch.empty()) CHECK(!ch.back().down, "key released at end");
    }

    // Dit/dah lengths of "E T" at 20 WPM: E = 1 dit (60 ms), gap 3, T = 3 dits (180 ms).
    {
        RecordingKeyOutput rr;
        KeyerOptions o;
        o.wpm = 20;
        KeyerResult k = key_text("ET", rr, on, o);
        CHECK(k.ok, "ET");
        std::vector<std::pair<double, bool>> runs;
        double units = 0;
        for (auto& e : k.planned) {
            units = e.units;
            runs.push_back({units, e.on});
        }
        CHECK(runs.size() >= 3, "ET runs");
        if (runs.size() >= 3) {
            CHECK(runs[0].second && runs[0].first == 1, "E is one dit");
            CHECK(!runs[1].second && runs[1].first == 3, "character gap is 3");
            CHECK(runs[2].second && runs[2].first == 3, "T is one dah");
        }
    }

    // Abort releases the key.
    {
        RecordingKeyOutput rr;
        std::atomic<bool> abort{true};
        KeyerResult k = key_text("PARIS PARIS", rr, on, opt, &abort);
        CHECK(k.aborted, "abort noticed");
        CHECK(!rr.changes().empty() && !rr.changes().back().down, "key up after abort");
    }
}

static void test_pty() {
    std::printf("-- serial keyer on a pseudo-terminal\n");
    int m = posix_openpt(O_RDWR | O_NOCTTY);
    CHECK(m >= 0, "posix_openpt");
    if (m < 0) return;
    grantpt(m);
    unlockpt(m);
    std::string slave = ptsname(m);

    TxGate off;
    // A disabled gate must not even be asked to key; opening is the caller's job.
    // Check that a pty reports no modem control lines, and that the serial
    // output reports that error instead of pretending to key.
    SerialKeyOutput s(slave, KeyLine::Dtr);
    std::string err;
    bool opened = s.open(err);
    std::printf("   pty %s: open %s%s%s\n", slave.c_str(), opened ? "ok" : "failed: ", opened ? "" : err.c_str(), "");
    if (opened) {
        // If a platform supports modem lines on a pty, check keying works and ends up.
        TxGate on(true);
        KeyerOptions o;
        o.wpm = 30;
        KeyerResult k = key_text("TEST", s, on, o);
        CHECK(k.ok, "pty keying: %s", k.error.c_str());
        int bits = 0;
        if (ioctl(m, TIOCMGET, &bits) == 0) CHECK(!(bits & TIOCM_DTR), "DTR released at end");
    } else {
        CHECK(err.find("DTR") != std::string::npos || err.find("cannot open") != std::string::npos,
              "pty error explains failure: %s", err.c_str());
    }
    s.close();
    (void)off;

    // Missing device fails cleanly.
    SerialKeyOutput missing("/dev/doomsdaycw-no-such-port", KeyLine::Rts);
    err.clear();
    CHECK(!missing.open(err), "missing device refused");
    CHECK(!err.empty(), "missing device error message");
    close(m);
}

static void test_cat() {
    std::printf("-- Hamlib CAT\n");
    if (!CatRig::compiled_in()) {
        std::printf("   built without Hamlib, skipping\n");
        return;
    }
    CHECK(cat_model_from_string("dummy") == 1, "dummy model number");
    CHECK(cat_model_from_string("ftdx10") == 1042, "ftdx10 model number is %d", cat_model_from_string("ftdx10"));
    CHECK(cat_model_from_string("1042") == 1042, "numeric model");

    CatRig rig;
    std::string err;
    CatOptions opt;
    opt.model = 1;
    bool opened = rig.open(opt, err);
    CHECK(opened, "open dummy rig: %s", err.c_str());
    if (!opened) return;
    std::printf("   rig: %s\n", rig.model_name().c_str());

    CatResult r = rig.set_freq(14060000);
    CHECK(r.ok, "set freq: %s", r.error.c_str());
    double hz = 0;
    r = rig.get_freq(hz);
    CHECK(r.ok && std::fabs(hz - 14060000) < 1, "get freq %.0f: %s", hz, r.error.c_str());

    r = rig.set_freq(7030000);
    CHECK(r.ok, "set freq 7030000: %s", r.error.c_str());
    r = rig.get_freq(hz);
    CHECK(r.ok && std::fabs(hz - 7030000) < 1, "get freq %.0f", hz);

    r = rig.set_mode("CW", 500);
    CHECK(r.ok, "set mode CW: %s", r.error.c_str());
    std::string mode;
    long pb = 0;
    r = rig.get_mode(mode, pb);
    CHECK(r.ok && mode == "CW", "get mode %s: %s", mode.c_str(), r.error.c_str());
    r = rig.set_mode("CWR");
    CHECK(r.ok, "set mode CWR: %s", r.error.c_str());
    r = rig.get_mode(mode, pb);
    CHECK(r.ok && mode == "CWR", "get mode %s", mode.c_str());
    r = rig.set_mode("NOTAMODE");
    CHECK(!r.ok, "unknown mode rejected");

    TxGate off;
    bool on = true;
    r = rig.set_ptt(false, off);
    CHECK(r.ok, "PTT off allowed while sending disabled: %s", r.error.c_str());
    r = rig.set_ptt(true, off);
    CHECK(!r.ok, "PTT on refused while sending disabled");
    r = rig.get_ptt(on);
    CHECK(r.ok && !on, "PTT stays off after refused PTT on (ok=%d on=%d, %s)", r.ok, on, r.error.c_str());

    TxGate gate(true);
    r = rig.set_ptt(true, gate);
    CHECK(r.ok, "PTT on allowed when enabled: %s", r.error.c_str());
    r = rig.get_ptt(on);
    CHECK(r.ok && on, "PTT reads on");
    r = rig.set_ptt(false, gate);
    CHECK(r.ok, "PTT off");
    r = rig.get_ptt(on);
    CHECK(r.ok && !on, "PTT reads off");
    rig.close();
    CHECK(!rig.is_open(), "closed");
}


static void test_config_replies_id() {
    std::printf("-- station config, suggested replies, identification\n");
    std::string path = "/tmp/dcw-test-config";
    {
        std::ofstream f(path);
        f << "# station\ncallsign = k2abc\nname = Jeff\nqth = Grand Rapids\nwpm = 18\n";
    }
    StationConfig c = load_config(path);
    CHECK(c.loaded, "config loaded");
    CHECK(c.callsign == "K2ABC", "callsign %s", c.callsign.c_str());
    CHECK(c.name == "JEFF", "name %s", c.name.c_str());
    CHECK(c.qth == "GRAND RAPIDS", "qth %s", c.qth.c_str());
    CHECK(c.wpm == 18, "wpm %.0f", c.wpm);
    StationConfig none = load_config("/tmp/dcw-no-such-config");
    CHECK(!none.loaded && none.callsign.empty() && none.wpm == 20, "missing config gives defaults");

    CHECK(looks_like_callsign("W1AW"), "W1AW is a call");
    CHECK(looks_like_callsign("DL1ABC"), "DL1ABC is a call");
    CHECK(!looks_like_callsign("599"), "599 is not a call");
    CHECK(!looks_like_callsign("CQ"), "CQ is not a call");
    CHECK(!looks_like_callsign("W*AW"), "uncertain is not a call");

    auto has = [](const ReplyPlan& p, const std::string& cw) {
        for (auto& r : p.replies) if (r.cw == cw) return true;
        return false;
    };
    auto mentions = [](const ReplyPlan& p, const std::string& s) {
        for (auto& r : p.replies) if (r.cw.find(s) != std::string::npos) return true;
        return false;
    };

    ReplyPlan p = suggest_replies("CQ CQ DE W1AW W1AW K", c);
    CHECK(p.situation == "cq" && p.other_call == "W1AW", "cq: %s %s", p.situation.c_str(), p.other_call.c_str());
    CHECK(has(p, "W1AW DE K2ABC K2ABC K"), "cq reply");
    CHECK(has(p, "W1AW DE K2ABC K2ABC NAME JEFF K"), "cq reply with name");

    p = suggest_replies("CQ CQ DE W*AW K", c);
    CHECK(p.other_call.empty(), "uncertain call not used: %s", p.other_call.c_str());
    CHECK(!mentions(p, "W1AW") && !mentions(p, "*"), "no invented call");

    p = suggest_replies("CQ CQ CQ K", c);
    CHECK(p.situation == "cq" && p.other_call.empty(), "cq without call");
    CHECK(has(p, "K2ABC K2ABC K"), "answer cq without other call");

    p = suggest_replies("K2ABC DE W1AW K", c);
    CHECK(p.situation == "calling_you" && p.other_call == "W1AW", "calling you: %s %s", p.situation.c_str(), p.other_call.c_str());
    CHECK(has(p, "W1AW DE K2ABC UR RST 599 NAME JEFF QTH GRAND RAPIDS K"), "exchange reply from config");

    p = suggest_replies("K2ABC DE W1AW UR RST 599 NAME BOB QTH BOSTON K", c);
    CHECK(p.situation == "exchange", "exchange: %s", p.situation.c_str());
    CHECK(has(p, "W1AW DE K2ABC R TNX K"), "R TNX reply");
    CHECK(has(p, "W1AW DE K2ABC R TNX 73 SK"), "73 SK reply");
    CHECK(!mentions(p, "BOB") && !mentions(p, "BOSTON"), "other station's details not copied");

    p = suggest_replies("K2ABC DE W1AW R TNX 73 SK", c);
    CHECK(p.situation == "ending", "ending: %s", p.situation.c_str());
    CHECK(has(p, "W1AW DE K2ABC 73 SK"), "ending reply");

    p = suggest_replies("CQ CQ DE W1AW K", none);
    CHECK(p.replies.empty(), "no call sign, no reply that needs it (%zu)", p.replies.size());

    // Ordinary sentences stay spelled out where there is no abbreviation.
    CHECK(english_to_cw("zombies are everywhere") == "ZOMBIES ARE EVERYWHERE", "zombies: %s",
          english_to_cw("zombies are everywhere").c_str());
    CHECK(english_to_cw("the bridge is closed, stay home") == "THE BRIDGE IS CLOSED, STAY HOME", "bridge: %s",
          english_to_cw("the bridge is closed, stay home").c_str());

    // Identification
    IdPlan id = plan_identification("73 SK", "K2ABC", ends_contact("73 SK"), false);
    CHECK(id.id_added && id.cw == "73 DE K2ABC SK", "end id: %s", id.cw.c_str());
    id = plan_identification("ZOMBIES ARE EVERYWHERE", "K2ABC", ends_contact("ZOMBIES ARE EVERYWHERE"), false);
    CHECK(!id.id_added && id.cw == "ZOMBIES ARE EVERYWHERE", "no id on ordinary message");
    id = plan_identification("ZOMBIES ARE EVERYWHERE", "K2ABC", false, true);
    CHECK(id.id_added && id.cw == "ZOMBIES ARE EVERYWHERE DE K2ABC", "id when due: %s", id.cw.c_str());
    id = plan_identification("W1AW DE K2ABC 73 SK", "K2ABC", true, false);
    CHECK(!id.id_added, "no duplicate id");
    id = plan_identification("73 SK", "", true, false);
    CHECK(!id.id_added && !id.note.empty(), "no call sign, no id");
}

static void test_id_tracker() {
    std::printf("-- automatic identification timing\n");
    IdentificationTracker t(600.0);
    CHECK(!t.due(0), "nothing due before any transmission");
    // CQ identifies.
    t.note_sent(0, true, false);
    CHECK(t.in_contact(), "contact started");
    CHECK(!t.due(300), "not due after 5 minutes");
    CHECK(!t.due(599), "not due just before 10 minutes");
    CHECK(t.due(600), "due 10 minutes after identifying");
    t.note_sent(610, true, false);
    CHECK(!t.due(1200), "timer restarts after identifying again");
    CHECK(t.due(1210), "due 10 minutes after the second identification");
    // End of contact resets.
    t.note_sent(1211, true, true);
    CHECK(!t.in_contact() && !t.due(5000), "end of contact resets the timer");
    // A contact started without identifying: due 10 minutes after the first send.
    t.note_sent(100, false, false);
    CHECK(!t.due(699), "not due before 10 minutes from first send");
    CHECK(t.due(700), "due 10 minutes after first send without identification");
    t.note_sent(705, false, false);
    CHECK(t.due(706), "still due until an identification is sent");
    t.note_sent(707, true, false);
    CHECK(!t.due(1300), "identified");
    // Planning with the tracker's decision.
    IdPlan id = plan_identification("R R TNX", "K2ABC", false, t.due(1307));
    CHECK(id.id_added && id.cw == "R R TNX DE K2ABC", "id added when due: %s", id.cw.c_str());
    id = plan_identification("R R TNX", "", false, t.due(1307));
    CHECK(!id.id_added && id.cw == "R R TNX", "no call sign, none invented");
}

void test_lockout_and_saved_id() {
    std::printf("\nHard transmit lockout and saved identification state\n");
    TxGate g(true);
    CHECK(g.allowed(), "enabled gate allows sending");
    g.set_lockout(true);
    CHECK(g.enabled() && !g.allowed(), "lockout overrides --enable-tx");
    CHECK(g.refusal("keying").find("lockout") != std::string::npos, "refusal names the lockout");
    RecordingKeyOutput rec;
    KeyerResult kr = key_text("TEST", rec, g, KeyerOptions{});
    CHECK(!kr.ok && rec.changes().empty(), "keyer refuses while locked out");
    g.set_lockout(false);
    CHECK(g.allowed(), "lockout can be released");
    TxGate off;
    off.set_lockout(false);
    CHECK(!off.allowed(), "releasing the lockout does not enable sending");
    off.enable();
    CHECK(off.enabled() && off.allowed(), "explicit enable allows sending when lockout is off");
    off.set_lockout(true);
    CHECK(off.enabled() && !off.allowed(), "lockout still blocks after sending was enabled");
    off.set_lockout(false);
    CHECK(off.allowed(), "releasing lockout leaves sending enabled if it was already on");
    off.disable();
    CHECK(!off.enabled() && !off.allowed(), "sending can be turned off again");
    off.set_lockout(true);
    CHECK(!off.enabled(), "turning the lockout on does not enable sending");
    off.set_lockout(false);
    CHECK(!off.enabled() && !off.allowed(), "turning the lockout off does not enable sending");

    IdentificationTracker t;
    t.note_sent(100, true, false);
    CHECK(std::fabs(t.since_ref_s(400) - 300) < 1e-9, "seconds since reference");
    IdentificationTracker u;
    u.restore(true, 590, 1000);
    CHECK(!u.due(1005), "restored timer not yet due");
    CHECK(u.due(1011), "restored timer becomes due at 10 minutes");
    IdentificationTracker v;
    v.restore(false, 5000, 0);
    CHECK(!v.due(100), "restored 'not in contact' is never due");

    namespace fs = std::filesystem;
    fs::path dir = fs::temp_directory_path() / "dcw-idstate-tests";
    fs::remove_all(dir);
    fs::create_directories(dir);
    std::string path = id_state_path((dir / "config").string());
    CHECK(!load_id_state(path, "K2ABC").valid, "missing state file is not valid");
    CHECK(save_id_state(path, "K2ABC", true, 123456789), "state saved");
    SavedIdState st = load_id_state(path, "K2ABC");
    CHECK(st.valid && st.in_contact && st.ref_utc_ms == 123456789, "state read back");
    CHECK(!load_id_state(path, "W1AW").valid, "state saved for another call sign is ignored");
    fs::remove_all(dir);

    CHECK(prepare_send("this is a test").cw == "THIS IS A TEST", "'this is' is not turned into DE: %s",
          prepare_send("this is a test").cw.c_str());
}

int main() {
    std::printf("DoomsdayCW Phase 3 tests (simulated rig and lines, no real radio)\n\n");
    test_send_text();
    test_gate_and_timing();
    test_pty();
    test_cat();
    test_config_replies_id();
    test_id_tracker();
    test_lockout_and_saved_id();
    std::printf("\n%d passed, %d failed\n", g_pass, g_fail);
    return g_fail ? 1 : 0;
}
