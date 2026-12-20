// DoomsdayCW - offline CW (Morse) appliance for ham radio.
// Copyright (C) 2026 Jeff Steinport
//
// This program is free software: you can redistribute it and/or modify
// it under the terms of the GNU General Public License, version 3, as
// published by the Free Software Foundation.
//

// Phase 2 storage tests: SQLite burst log.
#include "store.hpp"

#include <sqlite3.h>

#include <cmath>
#include <cstdio>
#include <filesystem>
#include <string>

using namespace dcw;

namespace {
int g_failures = 0;
void check(bool ok, const std::string& what) {
    std::printf("  [%s] %s\n", ok ? "PASS" : "FAIL", what.c_str());
    if (!ok) ++g_failures;
}
}  // namespace

int main() {
    std::printf("Storage tests (SQLite %s)\n", sqlite3_libversion());
    namespace fs = std::filesystem;
    fs::path dir = fs::temp_directory_path() / "dcw-store-tests";
    fs::remove_all(dir);
    fs::create_directories(dir);
    std::string path = (dir / "log.sqlite").string();

    int64_t id1 = 0, id2 = 0;
    {
        Store s(path);
        check(s.count() == 0, "new database is empty");
        BurstRecord a;
        a.time_utc_ms = 1797700000000LL;
        a.stream_start_s = 0.5;
        a.stream_end_s = 9.56;
        a.tone_hz = 650.3;
        a.wpm = 20.0;
        a.snr_db = 28.1;
        a.source = "wav:test.wav";
        a.raw_text = "CQ CQ DE W1AW K \"quoted\" <tag>";
        id1 = s.add_burst(a);
        BurstRecord b = a;
        b.raw_text = "R R TNX 73 SK";
        b.tone_hz = 1100;
        b.wpm = 25;
        b.llm_status = "unavailable";
        id2 = s.add_burst(b);
        check(id1 > 0 && id2 > id1 && s.count() == 2, "two bursts inserted with increasing ids");

        BurstRecord r;
        check(s.get(id1, r) && r.raw_text == a.raw_text && r.llm_status == "pending",
              "raw text stored exactly, model status starts as pending");
        check(std::fabs(r.tone_hz - 650.3) < 1e-9 && std::fabs(r.wpm - 20.0) < 1e-9 &&
                  r.time_utc_ms == a.time_utc_ms && r.source == "wav:test.wav",
              "timestamp, tone, WPM and source stored");

        s.set_llm(id1, "done", "CLEAN: CQ CQ DE W1AW K\nENGLISH: CQ CQ from W1AW K", "test-model.gguf", 1.25);
        check(s.get(id1, r) && r.llm_status == "done" && r.llm_text.find("ENGLISH") != std::string::npos &&
                  r.raw_text == a.raw_text && r.llm_model == "test-model.gguf",
              "model output stored beside the unchanged raw text");
        std::string js = burst_to_json(r);
        check(js.find("\\\"quoted\\\"") != std::string::npos && js.find("\"raw_text\"") != std::string::npos,
              "JSON export escapes the text");
    }
    {
        Store s(path);
        check(s.count() == 2, "data persists after reopening the database");
        s.reset_pending();
        auto recs = s.recent(10);
        check(recs.size() == 2 && recs[0].id == id1 && recs[1].id == id2 && recs[1].llm_status == "unavailable",
              "recent() returns bursts oldest first with their model status");
    }
    {
        Store s(":memory:");
        BurstRecord a;
        a.raw_text = "TEST";
        a.time_utc_ms = now_utc_ms();
        s.add_burst(a);
        check(s.count() == 1, "in-memory database works");
    }
    {
        Store s((dir / "contact.sqlite").string());
        ContactEntry e;
        e.direction = "tx";
        e.status = "held";
        e.typed = "hello";
        e.text = "HELLO";
        int64_t id = s.add_contact(e);
        check(s.update_contact(id, "sent", "HELLO", "HELLO", "Sent by the keyer."), "held contact line can be updated to sent");
        auto v = s.recent_contacts(10);
        check(v.size() == 1 && v[0].status == "sent" && v[0].note == "Sent by the keyer.", "one line per message after the update");
        check(!s.update_contact(9999, "sent", "", "", ""), "updating a missing line reports false");
        ContactEntry q;
        q.direction = "tx";
        q.status = "queued";
        s.add_contact(q);
        ContactEntry h;
        h.direction = "tx";
        h.status = "held";
        s.add_contact(h);
        ContactEntry rx;
        rx.direction = "rx";
        rx.status = "held";
        s.add_contact(rx);
        check(s.mark_unsent_pending() == 2, "held and queued messages from an earlier run are marked not sent");
        v = s.recent_contacts(10);
        check(v.size() == 4 && v[1].status == "not_sent" && v[2].status == "not_sent" && v[3].status == "held",
              "received entries are not changed");
        s.set_meta("k", "v1");
        s.set_meta("k", "v2");
        check(s.get_meta("k") == "v2" && s.get_meta("missing").empty(), "meta values can be saved and replaced");
        RelayItem ri;
        ri.text = "CQ DE W1AW K";
        ri.burst_id = 3;
        int64_t rid = s.add_relay(ri);
        check(s.relay_items("stored", 10).size() == 1, "relay item stored");
        s.set_relay_status(rid, "forwarded", "done");
        check(s.relay_items("stored", 10).empty() && s.recent_relay(10).size() == 1 &&
                  s.recent_relay(10)[0].status == "forwarded", "relay item status updated");
    }
    fs::remove_all(dir);
    std::printf("%s (%d failure%s)\n", g_failures ? "FAILED" : "All storage tests passed", g_failures,
                g_failures == 1 ? "" : "s");
    return g_failures ? 1 : 0;
}
