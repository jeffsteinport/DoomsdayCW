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

// dcw-station: Phase 2 offline test bench.
//
// Takes audio from a WAV file played back in real time, or from an ALSA
// capture device, decodes CW as the audio arrives, shows a live waterfall and
// the decoded text in a local web UI, logs completed bursts to SQLite, and
// (when a local model file is present) runs llama.cpp in-process to clean up
// and translate completed bursts. The raw decoded CW is always kept and shown.
//
// Nothing in this program transmits or keys a radio.
#include "generator.hpp"
#include "http_server.hpp"
#include "llm.hpp"
#include "store.hpp"
#include "stream.hpp"
#include "wav.hpp"
#include "web_index.hpp"

#ifdef DCW_WITH_ALSA
#include <alsa/asoundlib.h>
#endif

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <iostream>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

using namespace dcw;

namespace {

std::atomic<bool> g_stop{false};
void on_signal(int) { g_stop = true; }

struct Options {
    std::string wav;
    std::string alsa;
    bool demo = false;
    bool loop = false;
    bool fast = false;
    bool realtime_fast_limit = false;
    std::string bind = "0.0.0.0";
    int port = 8073;
    std::string db = "doomsdaycw.sqlite";
    std::string model;
    bool no_llm = false;
    int threads = 0;
    bool exit_after = false;
    double demo_seconds = 0;
    DecoderOptions dec;
};

void usage() {
    std::cout <<
R"(dcw-station - DoomsdayCW Phase 2 offline test bench

Usage: dcw-station [source] [options]

Sources (pick one):
  --wav FILE        play a WAV file back in real time and decode it live
  --alsa [DEVICE]   capture from an ALSA device (default "default")
  --demo            generate synthetic CW continuously (no radio, no file)

Options:
  --loop            repeat the WAV file
  --fast            play the WAV as fast as possible (for testing)
  --port N          web UI port (default 8073)
  --bind ADDR       bind address (default 0.0.0.0, reachable from the LAN)
  --db FILE         SQLite log (default doomsdaycw.sqlite, ":memory:" allowed)
  --model FILE      GGUF model for cleanup/translation (default: search models/)
  --no-llm          do not use a language model
  --threads N       threads for the language model
  --exit-after      exit when the WAV file (or demo) ends and the model is idle
  --min-freq HZ     lowest tone to search for (default 200)
  --max-freq HZ     highest tone to search for (default 3000)
  -h, --help        show this help

Open http://<this computer>:8073/ in a browser on the PC or on a phone on the
same network. This program never transmits.
)";
}

// Base64 encoder for waterfall rows.
std::string base64(const std::vector<uint8_t>& in) {
    static const char* tbl = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string o;
    o.reserve((in.size() + 2) / 3 * 4);
    size_t i = 0;
    for (; i + 2 < in.size(); i += 3) {
        uint32_t v = (uint32_t(in[i]) << 16) | (uint32_t(in[i + 1]) << 8) | in[i + 2];
        o += tbl[(v >> 18) & 63]; o += tbl[(v >> 12) & 63]; o += tbl[(v >> 6) & 63]; o += tbl[v & 63];
    }
    if (i < in.size()) {
        uint32_t v = uint32_t(in[i]) << 16;
        bool two = i + 1 < in.size();
        if (two) v |= uint32_t(in[i + 1]) << 8;
        o += tbl[(v >> 18) & 63];
        o += tbl[(v >> 12) & 63];
        o += two ? tbl[(v >> 6) & 63] : '=';
        o += '=';
    }
    return o;
}

struct Event {
    uint64_t seq;
    std::string sse;  // complete "event: ...\ndata: ...\n\n"
};

// Shared state between the audio thread, the LLM thread and web clients.
struct Hub {
    std::mutex mu;
    std::deque<Event> events;
    uint64_t next_seq = 1;
    std::string live_json = "[]";
    std::string status_json = "{}";
    int wf_bins = 256;
    double wf_max_hz = 3000;

    void push(const std::string& type, const std::string& data) {
        std::lock_guard<std::mutex> lk(mu);
        push_locked(type, data);
    }
    void push_locked(const std::string& type, const std::string& data) {
        events.push_back({next_seq++, "event: " + type + "\ndata: " + data + "\n\n"});
        while (events.size() > 1500) events.pop_front();
    }
};

std::string live_to_json(const std::vector<LiveChannel>& live) {
    std::string o = "[";
    for (size_t i = 0; i < live.size(); ++i) {
        const auto& l = live[i];
        char b[256];
        std::snprintf(b, sizeof b, "%s{\"id\":%d,\"tone_hz\":%.1f,\"wpm\":%.1f,\"snr_db\":%.1f,\"start_s\":%.2f,\"sending\":%s,\"text\":\"",
                      i ? "," : "", l.id, l.tone_hz, l.wpm, l.snr_db, l.start_s, l.sending ? "true" : "false");
        o += b;
        o += json_escape(l.text) + "\"}";
    }
    return o + "]";
}

// ---------------------------------------------------------------------------
// Audio sources
// ---------------------------------------------------------------------------
class Source {
public:
    virtual ~Source() = default;
    virtual int sample_rate() const = 0;
    /// Read up to n samples. Returns samples read, 0 at end, -1 on error.
    virtual long read(float* out, size_t n) = 0;
    virtual std::string name() const = 0;
    virtual bool realtime() const = 0;
};

class WavSource : public Source {
public:
    WavSource(const std::string& path, bool loop, bool fast) : path_(path), loop_(loop), fast_(fast) {
        audio_ = read_wav(path);
    }
    int sample_rate() const override { return audio_.sample_rate; }
    long read(float* out, size_t n) override {
        size_t got = 0;
        while (got < n) {
            if (pos_ >= audio_.samples.size()) {
                if (loop_) { pos_ = 0; if (audio_.samples.empty()) break; continue; }
                break;
            }
            size_t take = std::min(n - got, audio_.samples.size() - pos_);
            std::copy(audio_.samples.begin() + long(pos_), audio_.samples.begin() + long(pos_ + take), out + got);
            pos_ += take;
            got += take;
        }
        return long(got);
    }
    std::string name() const override { return "wav:" + path_; }
    bool realtime() const override { return !fast_; }
private:
    std::string path_;
    bool loop_, fast_;
    Audio audio_;
    size_t pos_ = 0;
};

// Synthetic band activity: cycles through messages at different speeds/tones.
class DemoSource : public Source {
public:
    DemoSource() { make_next(); }
    int sample_rate() const override { return 8000; }
    long read(float* out, size_t n) override {
        size_t got = 0;
        while (got < n) {
            if (pos_ >= buf_.size()) make_next();
            size_t take = std::min(n - got, buf_.size() - pos_);
            std::copy(buf_.begin() + long(pos_), buf_.begin() + long(pos_ + take), out + got);
            pos_ += take;
            got += take;
        }
        return long(got);
    }
    std::string name() const override { return "demo:synthetic"; }
    bool realtime() const override { return true; }
private:
    void make_next() {
        static const char* msgs[] = {
            "CQ CQ DE W1AW W1AW K",
            "W1AW DE K2ABC K2ABC GM DR OM TNX FER CALL UR RST 579 579 NAME BOB BOB QTH BOSTON HW?",
            "K2ABC DE W1AW R R TNX BOB UR RST 589 589 NAME HIRAM QTH NEWINGTON BT 73 SK",
            "CQ DX CQ DX DE DL1ABC DL1ABC PSE K",
            "TEST TEST DE G4XYZ G4XYZ",
        };
        static const double wpms[] = {20, 15, 25, 18, 30};
        static const double tones[] = {650, 700, 600, 800, 550};
        size_t k = idx_++ % 5;
        GeneratorOptions g;
        g.sample_rate = 8000;
        g.seed = idx_;
        g.snr_db = 15;
        g.tail_s = 5.0;
        SignalSpec s;
        s.text = msgs[k];
        s.wpm = wpms[k];
        s.tone_hz = tones[k];
        g.signals.push_back(s);
        buf_ = generate_cw(g).samples;
        pos_ = 0;
    }
    std::vector<float> buf_;
    size_t pos_ = 0;
    size_t idx_ = 0;
};

#ifdef DCW_WITH_ALSA
class AlsaSource : public Source {
public:
    explicit AlsaSource(const std::string& dev) : dev_(dev.empty() ? "default" : dev) {
        int err = snd_pcm_open(&pcm_, dev_.c_str(), SND_PCM_STREAM_CAPTURE, 0);
        if (err < 0) throw std::runtime_error("cannot open ALSA capture device " + dev_ + ": " + snd_strerror(err));
        unsigned rate = 48000;
        err = snd_pcm_set_params(pcm_, SND_PCM_FORMAT_S16_LE, SND_PCM_ACCESS_RW_INTERLEAVED, 1, rate, 1, 200000);
        if (err < 0) {
            rate = 44100;
            err = snd_pcm_set_params(pcm_, SND_PCM_FORMAT_S16_LE, SND_PCM_ACCESS_RW_INTERLEAVED, 1, rate, 1, 200000);
        }
        if (err < 0) {
            rate = 8000;
            err = snd_pcm_set_params(pcm_, SND_PCM_FORMAT_S16_LE, SND_PCM_ACCESS_RW_INTERLEAVED, 1, rate, 1, 200000);
        }
        if (err < 0) throw std::runtime_error(std::string("cannot configure ALSA capture: ") + snd_strerror(err));
        in_rate_ = int(rate);
        ratio_ = double(in_rate_) / out_rate_;
    }
    ~AlsaSource() override { if (pcm_) snd_pcm_close(pcm_); }
    int sample_rate() const override { return out_rate_; }
    long read(float* out, size_t n) override {
        size_t got = 0;
        while (got < n) {
            // Linear-interpolation resampler from in_rate_ to out_rate_.
            while (need_more()) {
                if (!fill()) return got ? long(got) : -1;
            }
            double idx = frac_;
            size_t i0 = size_t(idx);
            double f = idx - double(i0);
            float a = in_[i0], b = i0 + 1 < in_.size() ? in_[i0 + 1] : a;
            out[got++] = float(a + (b - a) * f);
            frac_ += ratio_;
            size_t drop = size_t(frac_);
            if (drop > 0) {
                in_.erase(in_.begin(), in_.begin() + long(std::min(drop, in_.size())));
                frac_ -= double(drop);
            }
        }
        return long(got);
    }
    std::string name() const override { return "alsa:" + dev_; }
    bool realtime() const override { return true; }
private:
    bool need_more() const { return size_t(frac_) + 1 >= in_.size(); }
    bool fill() {
        std::vector<int16_t> tmp(size_t(in_rate_ / 20));
        snd_pcm_sframes_t n = snd_pcm_readi(pcm_, tmp.data(), tmp.size());
        if (n < 0) {
            n = snd_pcm_recover(pcm_, int(n), 1);
            if (n < 0) return false;
            return true;
        }
        for (snd_pcm_sframes_t i = 0; i < n; ++i) in_.push_back(float(tmp[size_t(i)]) / 32768.0f);
        return true;
    }
    std::string dev_;
    snd_pcm_t* pcm_ = nullptr;
    int in_rate_ = 48000;
    int out_rate_ = 8000;
    double ratio_ = 6.0;
    std::vector<float> in_{0.0f};
    double frac_ = 0;
};
#endif

}  // namespace

int main(int argc, char** argv) {
    Options o;
    for (int i = 1; i < argc; ++i) {
        std::string a = argv[i];
        auto next = [&]() -> std::string {
            if (i + 1 >= argc) { std::cerr << "missing value for " << a << "\n"; std::exit(2); }
            return argv[++i];
        };
        if (a == "-h" || a == "--help") { usage(); return 0; }
        else if (a == "--wav") o.wav = next();
        else if (a == "--alsa") {
            o.alsa = "default";
            if (i + 1 < argc && argv[i + 1][0] != '-') o.alsa = argv[++i];
        }
        else if (a == "--demo") o.demo = true;
        else if (a == "--loop") o.loop = true;
        else if (a == "--fast") o.fast = true;
        else if (a == "--port") o.port = std::stoi(next());
        else if (a == "--bind") o.bind = next();
        else if (a == "--db") o.db = next();
        else if (a == "--model") o.model = next();
        else if (a == "--no-llm") o.no_llm = true;
        else if (a == "--threads") o.threads = std::stoi(next());
        else if (a == "--exit-after") o.exit_after = true;
        else if (a == "--min-freq") o.dec.min_freq_hz = std::stod(next());
        else if (a == "--max-freq") o.dec.max_freq_hz = std::stod(next());
        else { std::cerr << "unknown option " << a << "\n"; usage(); return 2; }
    }
    int sources = int(!o.wav.empty()) + int(!o.alsa.empty()) + int(o.demo);
    if (sources != 1) {
        std::cerr << "choose one source: --wav FILE, --alsa [DEVICE] or --demo\n";
        return 2;
    }

    std::signal(SIGINT, on_signal);
    std::signal(SIGTERM, on_signal);

    std::unique_ptr<Source> src;
    try {
        if (!o.wav.empty()) src = std::make_unique<WavSource>(o.wav, o.loop, o.fast);
        else if (o.demo) src = std::make_unique<DemoSource>();
        else {
#ifdef DCW_WITH_ALSA
            src = std::make_unique<AlsaSource>(o.alsa);
#else
            std::cerr << "this build has no ALSA support\n";
            return 1;
#endif
        }
    } catch (const std::exception& e) {
        std::cerr << "dcw-station: " << e.what() << "\n";
        return 1;
    }

    std::unique_ptr<Store> store;
    try {
        store = std::make_unique<Store>(o.db);
        store->reset_pending();
    } catch (const std::exception& e) {
        std::cerr << "dcw-station: " << e.what() << "\n";
        return 1;
    }

    LlmOptions lopt;
    lopt.model_path = o.model;
    lopt.threads = o.threads;
    LlmWorker llm(lopt);

    Hub hub;
    const int rate = src->sample_rate();
    const std::string source_name = src->name();
    std::atomic<int> llm_pending{0};
    std::atomic<bool> audio_done{false};

    auto status_json = [&]() {
        std::string s = "{";
        s += "\"source\":\"" + json_escape(source_name) + "\",";
        s += "\"sample_rate\":" + std::to_string(rate) + ",";
        s += "\"llm_compiled\":" + std::string(LlmWorker::compiled_in() ? "true" : "false") + ",";
        s += "\"llm_available\":" + std::string(llm.available() ? "true" : "false") + ",";
        s += "\"llm_status\":\"" + json_escape(o.no_llm ? "disabled (--no-llm)" : llm.status()) + "\",";
        s += "\"llm_model\":\"" + json_escape(llm.model_name()) + "\",";
        s += "\"llm_pending\":" + std::to_string(llm_pending.load()) + ",";
        s += "\"audio_done\":" + std::string(audio_done ? "true" : "false") + ",";
        s += "\"db\":\"" + json_escape(store->path()) + "\",";
        s += "\"bursts\":" + std::to_string(store->count()) + ",";
        s += "\"wf_bins\":" + std::to_string(hub.wf_bins) + ",";
        s += "\"wf_max_hz\":" + std::to_string(int(hub.wf_max_hz));
        return s + "}";
    };

    if (!o.no_llm) {
        llm.start([&](int64_t id, const LlmResult& r) {
            try {
                store->set_llm(id, r.status, r.status == "done" ? r.text : "", llm.model_name(), r.seconds);
                BurstRecord rec;
                if (store->get(id, rec)) hub.push("burst", burst_to_json(rec));
            } catch (const std::exception& e) {
                std::cerr << "dcw-station: " << e.what() << "\n";
            }
            --llm_pending;
            hub.push("status", status_json());
            if (r.status == "done")
                std::printf("  model (%.1f s) for burst %lld:\n%s\n", r.seconds, (long long)id, r.text.c_str());
            std::fflush(stdout);
        });
    }

    // Web server.
    HttpServer http;
    http.route("/", [](const HttpRequest&) {
        HttpResponse r;
        r.content_type = "text/html; charset=utf-8";
        r.body = kWebIndex;
        return r;
    });
    http.route("/index.html", [](const HttpRequest&) {
        HttpResponse r;
        r.content_type = "text/html; charset=utf-8";
        r.body = kWebIndex;
        return r;
    });
    http.route("/api/status", [&](const HttpRequest&) { return HttpResponse::json(status_json()); });
    http.route("/api/bursts", [&](const HttpRequest& req) {
        int limit = 200;
        auto it = req.params.find("limit");
        if (it != req.params.end()) limit = std::clamp(std::atoi(it->second.c_str()), 1, 5000);
        std::string s = "[";
        auto recs = store->recent(limit);
        for (size_t i = 0; i < recs.size(); ++i) s += (i ? "," : "") + burst_to_json(recs[i]);
        return HttpResponse::json(s + "]");
    });
    http.route("/api/live", [&](const HttpRequest&) {
        std::lock_guard<std::mutex> lk(hub.mu);
        return HttpResponse::json(hub.live_json);
    });
    http.sse_route("/events", [&](uint64_t& cursor, std::string& out) {
        std::lock_guard<std::mutex> lk(hub.mu);
        if (cursor == 0) {
            // New client: send status, live text and recent waterfall history.
            out += "event: status\ndata: " + status_json() + "\n\n";
            out += "event: live\ndata: " + hub.live_json + "\n\n";
            size_t sent = 0;
            for (auto it = hub.events.rbegin(); it != hub.events.rend() && sent < 300; ++it) {
                if (it->sse.rfind("event: wf", 0) == 0) ++sent;
            }
            // send the last ~300 wf rows in order
            std::vector<const Event*> rows;
            for (auto it = hub.events.rbegin(); it != hub.events.rend() && rows.size() < 300; ++it)
                if (it->sse.rfind("event: wf", 0) == 0) rows.push_back(&*it);
            for (auto it = rows.rbegin(); it != rows.rend(); ++it) out += (*it)->sse;
            cursor = hub.next_seq;
            return true;
        }
        for (auto& e : hub.events)
            if (e.seq >= cursor) out += e.sse;
        cursor = hub.next_seq;
        return true;
    });
    try {
        http.start(o.bind, o.port);
    } catch (const std::exception& e) {
        std::cerr << "dcw-station: " << e.what() << "\n";
        return 1;
    }
    std::printf("DoomsdayCW station (Phase 2 test bench)\n");
    std::printf("source: %s, %d Hz\n", source_name.c_str(), rate);
    std::printf("database: %s\n", store->path().c_str());
    std::printf("web UI: http://localhost:%d/", http.port());
    if (o.bind == "0.0.0.0") std::printf("  (from a phone on the LAN: http://<this computer's LAN IP>:%d/)", http.port());
    std::printf("\n");
    std::fflush(stdout);

    // Audio processing loop.
    StreamOptions sopt;
    sopt.decoder = o.dec;
    StreamDecoder dec(rate, sopt);
    WaterfallOptions wopt;
    Waterfall wf(rate, wopt);
    hub.wf_bins = wf.bins();

    auto record_burst = [&](const Burst& b) {
        BurstRecord r;
        double ago = std::max(0.0, dec.now_s() - b.end_s);
        r.time_utc_ms = now_utc_ms() - int64_t(ago * 1000);
        r.stream_start_s = b.start_s;
        r.stream_end_s = b.end_s;
        r.tone_hz = b.tone_hz;
        r.wpm = b.wpm;
        r.snr_db = b.snr_db;
        r.source = source_name;
        r.raw_text = b.raw_text;
        r.llm_status = o.no_llm ? "skipped" : "pending";
        r.id = store->add_burst(r);
        store->get(r.id, r);
        hub.push("burst", burst_to_json(r));
        std::printf("[%s] burst %lld: %.0f Hz, %.1f WPM, %.2f-%.2f s\n  raw: %s\n",
                    local_time_string(r.time_utc_ms).c_str(), (long long)r.id, b.tone_hz, b.wpm,
                    b.start_s, b.end_s, b.raw_text.c_str());
        std::fflush(stdout);
        if (!o.no_llm) {
            ++llm_pending;
            llm.submit(r.id, r.raw_text);
        }
    };

    const size_t chunk = size_t(std::max(1, rate / 20));  // 50 ms
    std::vector<float> buf(chunk);
    auto t_start = std::chrono::steady_clock::now();
    int64_t delivered = 0;
    std::string last_live;
    while (!g_stop) {
        if (src->realtime()) {
            // Pace to the wall clock.
            double due = double(delivered) / rate;
            auto target = t_start + std::chrono::duration_cast<std::chrono::steady_clock::duration>(
                                        std::chrono::duration<double>(due));
            std::this_thread::sleep_until(target);
        }
        long n = src->read(buf.data(), chunk);
        if (n <= 0) break;
        delivered += n;
        std::vector<Waterfall::Row> rows;
        wf.feed(buf.data(), size_t(n), rows);
        for (auto& row : rows) {
            // Auto contrast: map from just above the row's noise floor (30th
            // percentile) to 45 dB above it.
            std::vector<float> sorted(row.db.begin(), row.db.end());
            std::nth_element(sorted.begin(), sorted.begin() + long(sorted.size() * 3 / 10), sorted.end());
            double floor_db = sorted[sorted.size() * 3 / 10];
            // On very clean audio the noise floor is far below the tone, and
            // the tone's spectral skirts would saturate a wide band. Keep the
            // displayed range within about 48 dB of the strongest bin.
            double peak_db = *std::max_element(row.db.begin(), row.db.end());
            floor_db = std::max(floor_db, peak_db - 48.0);
            std::vector<uint8_t> q(row.db.size());
            for (size_t i = 0; i < row.db.size(); ++i) {
                double v = (row.db[i] - floor_db - 3.0) * (255.0 / 45.0);
                q[i] = uint8_t(std::clamp(v, 0.0, 255.0));
            }
            char b[64];
            std::snprintf(b, sizeof b, "{\"t\":%.2f,\"d\":\"", row.t_s);
                        hub.push("wf", std::string(b) + base64(q) + "\"}");
        }
        StreamUpdate u = dec.feed(buf.data(), size_t(n));
        for (auto& b : u.completed) record_burst(b);
        std::string lj = live_to_json(u.live);
        if (lj != last_live) {
            last_live = lj;
            std::lock_guard<std::mutex> lk(hub.mu);
            hub.live_json = lj;
            hub.push_locked("live", lj);
        }
    }
    audio_done = true;
    for (auto& b : dec.finish()) record_burst(b);
    {
        std::lock_guard<std::mutex> lk(hub.mu);
        hub.live_json = "[]";
        hub.push_locked("live", "[]");
    }
    hub.push("status", status_json());
    std::printf("audio source finished (%.1f s)\n", dec.now_s());
    std::fflush(stdout);

    if (!o.exit_after) {
        // Keep serving the web UI until interrupted.
        while (!g_stop) std::this_thread::sleep_for(std::chrono::milliseconds(200));
    } else {
        // Wait for queued model jobs, with a generous limit.
        auto t0 = std::chrono::steady_clock::now();
        while (!g_stop && llm_pending.load() > 0 &&
               std::chrono::steady_clock::now() - t0 < std::chrono::minutes(30))
            std::this_thread::sleep_for(std::chrono::milliseconds(200));
    }

    http.stop();
    llm.stop();
    std::printf("stopped\n");
    return 0;
}
