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
// Phase 3 adds radio control and sending. Nothing is keyed unless the
// operator enables sending, from the web page or with --enable-tx. A message
// prepared on the web page can then be sent through the DTR/RTS keyer, held
// while another station is sending, and identified automatically with the
// configured call sign. Sending stays off until that explicit action.
#include "bandsim.hpp"
#include "cat.hpp"
#include "config.hpp"
#include "detect.hpp"
#include "keyer.hpp"
#include "rftune.hpp"
#include "tz.hpp"
#include "generator.hpp"
#include "replies.hpp"
#include "sendtext.hpp"
#include "stationid.hpp"
#include "idstate.hpp"
#include "txgate.hpp"
#include "http_server.hpp"
#include "llm.hpp"
#include "morse.hpp"
#include "store.hpp"
#include "stream.hpp"
#include "wav.hpp"
#include "web_index.hpp"

#ifdef DCW_WITH_ALSA
#include <alsa/asoundlib.h>
#endif

#include <algorithm>
#include <fstream>
#include <sstream>
#include <cctype>
#include <filesystem>
#include <atomic>
#include <chrono>
#include <cmath>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <iostream>
#include <map>
#include <mutex>
#include <condition_variable>
#include <optional>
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
    bool sim_band = false;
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
    std::string config;
    bool enable_tx = false;
    std::string rig_model, rig_device;
    int rig_baud = 0;
    std::string audio_dir;
    std::string key_device, key_line;
    bool invert_key = false, invert_key_set = false;
    double id_interval = 600;
    bool tx_lockout = false;
    bool relay = false;
    std::string hop_freqs;
    double hop_interval = 300;
    DecoderOptions dec;
};

void usage() {
    std::cout <<
R"(dcw-station - listen to Morse code (CW) and show the decoded text

Usage: dcw-station [source] [options]

This program decodes Morse code as the audio arrives and serves a web page.
After it starts, open http://localhost:8073/ in a browser. The raw decoded
text is always shown. A plain-English reading of common abbreviations is
shown beside it.

Sources (pick one):
  --wav FILE        play a WAV file back in real time and decode it live
  --alsa [DEVICE]   listen to a sound card or radio USB audio (default "default")
  --demo            practise with built-in sample Morse; no radio needed
  --sim-band        simulated 20 m Morse band; tones follow the radio dial

Options:
  --loop            repeat the WAV file
  --fast            play the WAV as fast as possible (for testing)
  --port N          web page port (default 8073)
  --bind ADDR       bind address (default 0.0.0.0, reachable from the local network)
  --db FILE         log file (default doomsdaycw.sqlite, ":memory:" allowed)
  --model FILE      optional model file for an extra cleanup line (default: search models/)
  --no-llm          do not use the optional model file
  --threads N       threads for the optional model
  --config FILE     station config (default ~/.config/doomsdaycw/config)
  --rig-model NAME  radio model, e.g. ftdx10 or dummy (overrides config)
  --rig-device PATH radio control serial port (overrides config)
  --rig-baud N      radio control serial speed (overrides config)
  --audio-dir DIR   where received message audio is saved (default <db name>-audio)
  --enable-tx       allow sending at start (off by default). The web page can also turn sending on or off
  --tx-lockout      hard transmit lockout: nothing is sent even if sending is enabled
  --relay           store received messages and forward them later (off by default)
  --hop-freqs LIST  listen on these frequencies in turn, e.g. 7030000,14060000
  --hop-interval S  seconds on each frequency when hopping (default 300)
  --key-device PATH serial port whose DTR or RTS keys the radio (overrides config)
  --key-line dtr|rts which line keys (default dtr, or config)
  --invert-key      key when the line is low instead of high
  --exit-after      exit when the WAV file (or demo) ends
  --min-freq HZ     lowest tone to search for (default 200)
  --max-freq HZ     highest tone to search for (default 3000)
  -h, --help        show this help

Open http://localhost:8073/ on this computer, or http://<this computer>:8073/
from a phone on the same network. Nothing is sent unless sending is turned on
from the web page or the program is started with --enable-tx.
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
        o += json_escape(l.text) + "\",\"marked\":\"" + json_escape(l.marked.empty() ? l.text : l.marked) + "\"}";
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

// Shared receive picture of the radio, used by the simulated band and by
// click-to-tune. Updated whenever CAT reads or sets the dial.
struct RadioHear {
    std::mutex mu;
    double dial_hz = 14060000;
    double pitch_hz = kDefaultCwPitchHz;
    std::string mode = "CW";
    void set(double dial, const std::string& md, double pitch) {
        std::lock_guard<std::mutex> lk(mu);
        if (dial > 0) dial_hz = dial;
        if (!md.empty()) mode = md;
        if (pitch >= 300.0 && pitch <= 1200.0) pitch_hz = pitch;
    }
    void copy(double& dial, std::string& md, double& pitch) {
        std::lock_guard<std::mutex> lk(mu);
        dial = dial_hz;
        md = mode;
        pitch = pitch_hz;
    }
};

class BandSimSource : public Source {
public:
    explicit BandSimSource(RadioHear* hear) : hear_(hear) {}
    int sample_rate() const override { return sim_.sample_rate(); }
    long read(float* out, size_t n) override {
        double dial = 0, pitch = 0;
        std::string mode;
        hear_->copy(dial, mode, pitch);
        sim_.set_radio(dial, mode, pitch);
        sim_.fill(out, n);
        return long(n);
    }
    std::string name() const override { return "sim-band:20m-cw"; }
    bool realtime() const override { return true; }
private:
    RadioHear* hear_;
    BandSim sim_;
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
        else if (a == "--sim-band") o.sim_band = true;
        else if (a == "--loop") o.loop = true;
        else if (a == "--fast") o.fast = true;
        else if (a == "--port") o.port = std::stoi(next());
        else if (a == "--bind") o.bind = next();
        else if (a == "--db") o.db = next();
        else if (a == "--model") o.model = next();
        else if (a == "--no-llm") o.no_llm = true;
        else if (a == "--threads") o.threads = std::stoi(next());
        else if (a == "--config") o.config = next();
        else if (a == "--enable-tx") o.enable_tx = true;
        else if (a == "--rig-model") o.rig_model = next();
        else if (a == "--rig-device") o.rig_device = next();
        else if (a == "--rig-baud") o.rig_baud = std::stoi(next());
        else if (a == "--audio-dir") o.audio_dir = next();
        else if (a == "--key-device") o.key_device = next();
        else if (a == "--key-line") o.key_line = next();
        else if (a == "--invert-key") { o.invert_key = true; o.invert_key_set = true; }
        else if (a == "--id-interval") o.id_interval = std::stod(next());
        else if (a == "--tx-lockout") o.tx_lockout = true;
        else if (a == "--relay") o.relay = true;
        else if (a == "--hop-freqs") o.hop_freqs = next();
        else if (a == "--hop-interval") o.hop_interval = std::stod(next());
        else if (a == "--exit-after") o.exit_after = true;
        else if (a == "--min-freq") o.dec.min_freq_hz = std::stod(next());
        else if (a == "--max-freq") o.dec.max_freq_hz = std::stod(next());
        else { std::cerr << "unknown option " << a << "\n"; usage(); return 2; }
    }
    int sources = int(!o.wav.empty()) + int(!o.alsa.empty()) + int(o.demo) + int(o.sim_band);
    if (sources != 1) {
        std::cerr << "choose one source: --wav FILE, --alsa [DEVICE], --demo or --sim-band\n";
        return 2;
    }

    std::signal(SIGINT, on_signal);
    std::signal(SIGTERM, on_signal);

    RadioHear hear;
    std::unique_ptr<Source> src;
    try {
        if (!o.wav.empty()) src = std::make_unique<WavSource>(o.wav, o.loop, o.fast);
        else if (o.demo) src = std::make_unique<DemoSource>();
        else if (o.sim_band) src = std::make_unique<BandSimSource>(&hear);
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
        store->mark_unsent_pending();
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
        s += "\"wf_max_hz\":" + std::to_string(int(hub.wf_max_hz)) + ",";
        s += "\"sim_band\":" + std::string(o.sim_band ? "true" : "false") + ",";
        s += "\"listen_span_hz\":" + std::to_string(int(kListenAudioMaxHz));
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


    // ------------------------------------------------------------------
    // Phase 3: time zone, radio (Hamlib CAT), contact log, audio clips
    // ------------------------------------------------------------------
    StationConfig stcfg = load_config(o.config.empty() ? default_config_path() : o.config);
    const std::string cfg_path = o.config.empty() ? default_config_path() : o.config;
    // Station details can be changed from the web page while other threads read them.
    std::mutex cfg_mu;
    auto station_copy = [&]() {
        std::lock_guard<std::mutex> lk(cfg_mu);
        return stcfg;
    };
    auto my_call = [&]() { return station_copy().callsign; };
    TxGate txgate(o.enable_tx);
    if (o.tx_lockout || stcfg.tx_lockout) txgate.set_lockout(true);
    if (txgate.lockout()) std::printf("transmit lockout: ON (nothing will be sent, even if sending is enabled)\n");
    std::atomic<bool> relay_on{o.relay};
    std::printf("relay: %s\n", o.relay ? "on (received messages are stored and forwarded later)" : "off");
    {
        std::string err;
        if (!set_display_timezone(stcfg.timezone, err)) {
            std::printf("config warning: %s\n", err.c_str());
            stcfg.warnings.push_back(err);
        }
    }
    std::printf("station config: %s\n", stcfg.loaded ? stcfg.path.c_str() : "none found");
    std::printf("call sign: %s\n", my_call().empty() ? "(not set)" : my_call().c_str());
    std::printf("time zone: %s (UTC is always shown too)\n", display_timezone().c_str());
    for (auto& w : stcfg.warnings) std::printf("config warning: %s\n", w.c_str());

    namespace fs = std::filesystem;
    std::string audio_dir = o.audio_dir.empty() ? (o.db == ":memory:" ? std::string("doomsdaycw-audio") : o.db + "-audio") : o.audio_dir;

    struct RigState {
        std::mutex mu;
        CatRig rig;
        bool connected = false;
        std::string model_setting, device;
        int model = 0, baud = 0;
        std::string status = "Radio not connected";
        double freq_hz = 0;
        double pitch_hz = kDefaultCwPitchHz;
        std::string mode;
        long passband = 0;
        bool have_freq = false, have_mode = false;
        bool controls_probed = false;
        std::map<std::string, std::optional<double>> controls;
        std::chrono::steady_clock::time_point last_probe{};
        int probe_rounds = 0;
    } rs;

    auto rig_connect = [&](const std::string& model_s, const std::string& device, int baud) -> std::string {
        std::lock_guard<std::mutex> lk(rs.mu);
        rs.rig.close();
        rs.connected = false;
        rs.have_freq = rs.have_mode = false;
        rs.controls_probed = false;
        rs.controls.clear();
        rs.probe_rounds = 0;
        int m = cat_model_from_string(model_s);
        rs.model_setting = model_s;
        rs.device = device;
        rs.baud = baud;
        if (m <= 0) {
            rs.status = "Radio not connected: unknown radio model \"" + model_s + "\"";
            return rs.status;
        }
        rs.model = m;
        CatOptions co;
        co.model = m;
        co.device = device;
        co.baud = baud;
        std::string err;
        if (!rs.rig.open(co, err)) {
            rs.status = "Radio not connected: " + err + (device.empty() ? "" : " (" + device + ")");
            return rs.status;
        }
        rs.connected = true;
        rs.status = "Connected to " + rs.rig.model_name();
        // Simulated band tests start the dummy rig on 20 m CW. A real radio is
        // left on whatever frequency and mode it already has.
        if (o.sim_band && m == 1) {
            rs.rig.set_freq(14060000);
            rs.rig.set_mode("CW");
            rs.rig.set_control("CWPITCH", kDefaultCwPitchHz);
        }
        double hz = 0;
        if (rs.rig.get_freq(hz).ok) { rs.freq_hz = hz; rs.have_freq = true; }
        std::string md;
        long pb = 0;
        if (rs.rig.get_mode(md, pb).ok) { rs.mode = md; rs.passband = pb; rs.have_mode = true; }
        double pitch = 0;
        if (rs.rig.get_control("CWPITCH", pitch).ok && pitch >= 300.0 && pitch <= 1200.0) rs.pitch_hz = pitch;
        else rs.pitch_hz = kDefaultCwPitchHz;
        hear.set(rs.have_freq ? rs.freq_hz : hear.dial_hz, rs.have_mode ? rs.mode : hear.mode, rs.pitch_hz);
        return "";
    };
    auto rig_refresh = [&]() {
        // caller holds rs.mu
        if (!rs.connected) return;
        double hz = 0;
        CatResult a = rs.rig.get_freq(hz);
        if (a.ok) { rs.freq_hz = hz; rs.have_freq = true; }
        std::string md;
        long pb = 0;
        CatResult b = rs.rig.get_mode(md, pb);
        if (b.ok) { rs.mode = md; rs.passband = pb; rs.have_mode = true; }
        if (a.ok || b.ok) hear.set(rs.have_freq ? rs.freq_hz : hear.dial_hz, rs.have_mode ? rs.mode : hear.mode, rs.pitch_hz);
        if (!a.ok && !b.ok && (a.error.find("IO error") != std::string::npos ||
                               a.error.find("Timeout") != std::string::npos ||
                               a.error.find("timed out") != std::string::npos)) {
            rs.rig.close();
            rs.connected = false;
            rs.status = "Radio not connected: lost communication (" + a.error + ")";
        }
    };
    auto rig_json = [&]() {
        std::lock_guard<std::mutex> lk(rs.mu);
        rig_refresh();
        std::string j = "{";
        j += "\"hamlib\":" + std::string(CatRig::compiled_in() ? "true" : "false") + ",";
        j += "\"connected\":" + std::string(rs.connected ? "true" : "false") + ",";
        j += "\"status\":\"" + json_escape(rs.status) + "\",";
        j += "\"model\":" + std::to_string(rs.model) + ",";
        j += "\"model_setting\":\"" + json_escape(rs.model_setting) + "\",";
        j += "\"device\":\"" + json_escape(rs.device) + "\",";
        j += "\"baud\":" + std::to_string(rs.baud) + ",";
        char b[128];
        if (rs.connected && rs.have_freq) std::snprintf(b, sizeof b, "%.0f", rs.freq_hz);
        else std::snprintf(b, sizeof b, "null");
        j += std::string("\"freq_hz\":") + b + ",";
        j += "\"mode\":\"" + json_escape(rs.connected && rs.have_mode ? rs.mode : "") + "\",";
        j += "\"passband_hz\":" + std::to_string(rs.connected ? rs.passband : 0) + ",";
        std::snprintf(b, sizeof b, "%.0f", rs.pitch_hz);
        j += std::string("\"pitch_hz\":") + b + ",";
        j += "\"listen_span_hz\":" + std::to_string(int(kListenAudioMaxHz)) + ",";
        bool ptt = false;
        std::string ptt_s = "unknown";
        if (rs.connected && rs.rig.get_ptt(ptt).ok) ptt_s = ptt ? "on" : "off";
        j += "\"ptt\":\"" + ptt_s + "\",";
        j += "\"controls\":{";
        if (rs.connected) {
            // Probe each receive control once per connection. A control the
            // radio does not answer is not asked again, so status polling
            // stays quick even when the radio ignores some queries.
            // Controls that did not answer are asked again every 30 seconds
            // (at most 10 rounds per connection), because a radio may ignore
            // a query while it is busy or just switched on.
            auto nowp = std::chrono::steady_clock::now();
            bool reprobe = rs.controls_probed && rs.probe_rounds < 10 &&
                           nowp - rs.last_probe > std::chrono::seconds(30);
            if (reprobe) {
                bool missing = false;
                for (auto& n : rs.rig.supported_controls())
                    if (!rs.controls.count(n) || !rs.controls[n]) missing = true;
                reprobe = missing;
            }
            if (!rs.controls_probed || reprobe) {
                auto prev = rs.rig.set_reply_wait(300, 0);
                rs.controls.clear();
                for (auto& n : rs.rig.supported_controls()) {
                    double v = 0;
                    CatResult g = rs.rig.get_control(n, v);
                    rs.controls[n] = g.ok ? std::optional<double>(v) : std::optional<double>();
                }
                rs.controls_probed = true;
                rs.last_probe = nowp;
                ++rs.probe_rounds;
                rs.rig.set_reply_wait(prev.first, prev.second);
            } else {
                for (auto& kv : rs.controls) {
                    if (!kv.second) continue;
                    double v = 0;
                    CatResult g = rs.rig.get_control(kv.first, v);
                    if (g.ok) kv.second = v;
                }
            }
            bool first = true;
            for (auto& kv : rs.controls) {
                if (!kv.second) continue;
                double v = *kv.second;
                std::snprintf(b, sizeof b, "%s\"%s\":%.4g", first ? "" : ",", kv.first.c_str(), v);
                j += b;
                first = false;
            }
        }
        j += "},";
        j += "\"tx_enabled\":" + std::string(txgate.enabled() ? "true" : "false");
        return j + "}";
    };
    // Channel busy: any tracked tone currently being keyed.
    std::atomic<bool> channel_busy{false};
    // Listen before transmit: the channel counts as busy while a station is
    // keying and for 3 seconds after it stops (gaps between letters and words
    // are not a clear channel).
    std::atomic<double> last_keyed_s{-1e9};
    auto channel_is_busy = [&]() {
        if (channel_busy.load()) return true;
        double now = std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
        return now - last_keyed_s.load() < 3.0;
    };
    std::atomic<double> last_heard_wpm{0};

    // Recent receive audio for the look-around survey (about 0.4 s).
    std::mutex listen_mu;
    std::vector<float> listen_audio;
    const size_t listen_keep = size_t(std::max(1, rate));

    struct SurveyPoint {
        double freq_hz = 0;
        double level_db = -120;
    };
    struct SurveyState {
        std::mutex mu;
        std::atomic<bool> running{false};
        std::atomic<bool> stop{false};
        std::atomic<bool> keep_operator_freq{false};  ///< operator chose a frequency; do not restore
        std::string status = "Look-around has not been run yet.";
        std::string error;
        double from_hz = 0, to_hz = 0, step_hz = 500;
        double restore_hz = 0;
        size_t done = 0;
        std::vector<SurveyPoint> points;
        std::thread th;
    } survey;

    auto survey_json = [&]() {
        std::lock_guard<std::mutex> lk(survey.mu);
        std::string j = "{";
        j += "\"running\":" + std::string(survey.running.load() ? "true" : "false") + ",";
        j += "\"status\":\"" + json_escape(survey.status) + "\",";
        j += "\"error\":\"" + json_escape(survey.error) + "\",";
        char b[160];
        std::snprintf(b, sizeof b, "\"from_hz\":%.0f,\"to_hz\":%.0f,\"step_hz\":%.0f,\"done\":%zu,\"total\":%zu,",
                      survey.from_hz, survey.to_hz, survey.step_hz, survey.done, survey.points.size());
        j += b;
        j += "\"points\":[";
        for (size_t i = 0; i < survey.points.size(); ++i) {
            std::snprintf(b, sizeof b, "%s{\"freq_hz\":%.0f,\"level_db\":%.1f}", i ? "," : "",
                          survey.points[i].freq_hz, survey.points[i].level_db);
            j += b;
        }
        return j + "]}";
    };

    auto measure_listen_db = [&](double pitch_hz) {
        std::vector<float> x;
        {
            std::lock_guard<std::mutex> lk(listen_mu);
            x = listen_audio;
        }
        if (x.size() < 64) return -120.0;
        // Power in the CW listening slice. A look-around step can land a few
        // hundred hertz off a station, so search a wider audio range than the
        // pitch alone. CW is on and off, so the caller should listen long
        // enough to catch a keyed element.
        double best = 0;
        double lo = std::max(300.0, pitch_hz - 400.0);
        double hi = std::min(kListenAudioMaxHz, pitch_hz + 800.0);
        for (double hz = lo; hz <= hi; hz += 50) {
            double re = 0, im = 0;
            for (size_t i = 0; i < x.size(); ++i) {
                double a = 2 * M_PI * hz * double(i) / rate;
                re += x[i] * std::cos(a);
                im += x[i] * std::sin(a);
            }
            best = std::max(best, re * re + im * im);
        }
        double p = best / double(x.size() * x.size());
        return 10.0 * std::log10(p + 1e-18);
    };

    auto contact_json = [&](const ContactEntry& e) {
        std::string j = "{";
        j += "\"id\":" + std::to_string(e.id) + ",";
        j += "\"time_utc_ms\":" + std::to_string(e.time_utc_ms) + ",";
        j += "\"time_local\":\"" + json_escape(zone_time_string(e.time_utc_ms)) + "\",";
        j += "\"time_utc\":\"" + json_escape(utc_time_string(e.time_utc_ms)) + "\",";
        j += "\"direction\":\"" + json_escape(e.direction) + "\",";
        j += "\"status\":\"" + json_escape(e.status) + "\",";
        j += "\"other_call\":\"" + json_escape(e.other_call) + "\",";
        j += "\"typed\":\"" + json_escape(e.typed) + "\",";
        j += "\"text\":\"" + json_escape(e.text) + "\",";
        j += "\"english\":\"" + json_escape(e.english) + "\",";
        j += "\"burst_id\":" + std::to_string(e.burst_id) + ",";
        j += "\"note\":\"" + json_escape(e.note) + "\"}";
        return j;
    };

    // ------------------------------------------------------------------
    // Web-page sending through the DTR/RTS keyer, with listen-before-transmit
    // and automatic identification.
    // ------------------------------------------------------------------
    const std::string key_device = !o.key_device.empty() ? o.key_device : stcfg.key_device;
    std::string key_line_s = !o.key_line.empty() ? o.key_line : stcfg.key_line;
    for (auto& ch : key_line_s) ch = char(std::tolower((unsigned char)ch));
    const bool key_invert = o.invert_key_set ? o.invert_key : stcfg.invert_key;
    auto steady_s = []() {
        return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
    };

    struct TxJob {
        std::string typed;
        bool literal = false;
        bool add_id = false;
        int64_t log_id = 0;
        int64_t relay_id = 0;   ///< relay queue item being forwarded, or 0
        std::string relay_cw{};   ///< text to forward (already CW), used when relay_id != 0
    };
    struct Sender {
        std::mutex mu;
        std::condition_variable cv;
        std::thread th;
        bool stop = false;
        bool active = false;          ///< a message is being keyed now
        std::optional<TxJob> held;    ///< next message, waiting to be keyed or for the channel to clear
        std::string state = "idle";   ///< idle | sending | held
        std::string current_cw;       ///< message being keyed
        std::string last_result;      ///< result of the last send request or transmission
        uint64_t seq = 0;             ///< changes whenever state or last_result changes
        std::atomic<bool> abort{false};
        std::atomic<bool> cancel_held{false};
        IdentificationTracker ids;
        std::unique_ptr<SerialKeyOutput> key;
        std::string key_desc;
    } tx;
    tx.ids = IdentificationTracker(o.id_interval > 0 ? o.id_interval : 600.0);
    if (txgate.enabled()) {
        if (key_device.empty()) {
            tx.key_desc = "no keying port configured";
        } else if (key_line_s != "dtr" && key_line_s != "rts") {
            tx.key_desc = "key_line must be dtr or rts";
        } else {
            tx.key = std::make_unique<SerialKeyOutput>(key_device, key_line_s == "rts" ? KeyLine::Rts : KeyLine::Dtr, key_invert);
            std::string err;
            // Opening puts both lines in the unkeyed state.
            if (tx.key->open(err)) tx.key_desc = tx.key->describe();
            else { tx.key_desc = "cannot use keying port: " + err; tx.key.reset(); }
        }
        std::printf("sending: ENABLED (--enable-tx), keyer: %s\n", tx.key_desc.c_str());
    } else {
        tx.key_desc = "not opened: sending is off";
        std::printf("sending: off (turn sending on from the web page, or start with --enable-tx)\n");
    }
    auto keyer_is_ready = [&]() { return txgate.enabled() && tx.key != nullptr; };
    auto open_keyer_locked = [&]() {
        // Caller holds tx.mu. Opening puts the key up.
        if (tx.key) return;
        if (key_device.empty()) {
            tx.key_desc = "no keying port configured";
            return;
        }
        if (key_line_s != "dtr" && key_line_s != "rts") {
            tx.key_desc = "key_line must be dtr or rts";
            return;
        }
        tx.key = std::make_unique<SerialKeyOutput>(key_device, key_line_s == "rts" ? KeyLine::Rts : KeyLine::Dtr, key_invert);
        std::string err;
        if (tx.key->open(err)) tx.key_desc = tx.key->describe();
        else { tx.key_desc = "cannot use keying port: " + err; tx.key.reset(); }
    };
    auto close_keyer_locked = [&]() {
        // Caller holds tx.mu. Release the key, then close the port.
        if (!tx.key) {
            tx.key_desc = "not opened: sending is off";
            return;
        }
        std::string ignored;
        tx.key->set(false, ignored);
        tx.key->close();
        tx.key.reset();
        tx.key_desc = "not opened: sending is off";
    };

    // Identification timer that survives restarts and is shared with
    // "dcw-rig send": saved in <config>.id-state as a wall-clock time.
    const std::string id_state_file = id_state_path(cfg_path);
    auto wall_ms = []() -> int64_t { return now_utc_ms(); };
    // Re-read the saved state (another program, dcw-rig send, may have
    // changed it). Caller holds tx.mu, or no sender thread runs yet.
    auto id_sync_from_disk = [&]() {
        SavedIdState st = load_id_state(id_state_file, my_call());
        if (!st.valid) return;
        double since = double(wall_ms() - st.ref_utc_ms) / 1000.0;
        if (since < 0) since = 0;  // clock moved backwards: count from now
        tx.ids.restore(st.in_contact, since, steady_s());
    };
    auto id_save = [&]() {
        double since = tx.ids.since_ref_s(steady_s());
        int64_t ref = wall_ms() - int64_t(std::max(0.0, since) * 1000.0);
        save_id_state(id_state_file, my_call(), tx.ids.in_contact(), ref);
    };
    {
        std::lock_guard<std::mutex> lk(tx.mu);
        id_sync_from_disk();
        if (tx.ids.in_contact())
            std::printf("identification: restored the timer of a contact in progress (%.0f s since the last identification)\n",
                        tx.ids.since_ref_s(steady_s()));
    }

    // Plan the CW for a message, adding identification when it ends the
    // contact, when the operator asked for it, or when it is due on the
    // 10-minute timer. caller holds tx.mu (or no sender thread runs yet).
    auto plan_cw = [&](const std::string& typed, bool literal, bool add_id, SendPrep& p, IdPlan& id) {
        p = prepare_send(typed, literal);
        id_sync_from_disk();
        bool due = txgate.enabled() && tx.ids.due(steady_s());
        id = plan_identification(p.cw, my_call(), ends_contact(p.cw), add_id || due);
        if (due && id.id_added) {
            char ib[96];
            if (tx.ids.interval_s() >= 60 && std::fmod(tx.ids.interval_s(), 60.0) == 0)
                std::snprintf(ib, sizeof ib, "%d minutes", int(tx.ids.interval_s() / 60));
            else
                std::snprintf(ib, sizeof ib, "%g seconds", tx.ids.interval_s());
            id.note = "Identification DE " + my_call() + " added because " + ib +
                      " have passed since this station last identified.";
        }
        if (due && my_call().empty())
            id.note = "Identification is due, but your call sign is not set in the config file, so none was added.";
    };

    auto prep_json = [&](const std::string& typed, bool literal, bool add_id) {
        SendPrep p = prepare_send(typed, literal);
        IdPlan id;
        {
            std::lock_guard<std::mutex> lk(tx.mu);
            plan_cw(typed, literal, add_id, p, id);
        }
        double wpm = last_heard_wpm.load() > 0 ? last_heard_wpm.load() : station_copy().wpm;
        std::string j = "{";
        j += "\"typed\":\"" + json_escape(p.typed) + "\",";
        j += "\"cw\":\"" + json_escape(p.cw) + "\",";
        j += "\"english\":\"" + json_escape(p.english) + "\",";
        j += "\"skipped\":\"" + json_escape(p.skipped) + "\",";
        j += "\"send_cw\":\"" + json_escape(id.cw) + "\",";
        j += "\"id_added\":" + std::string(id.id_added ? "true" : "false") + ",";
        j += "\"id_note\":\"" + json_escape(id.note) + "\",";
        char b[64];
        std::snprintf(b, sizeof b, "%.0f", wpm);
        j += std::string("\"wpm\":") + b + ",";
        j += "\"wpm_source\":\"" + std::string(last_heard_wpm.load() > 0 ? "matched to the other station" : "default") + "\",";
        j += "\"channel_busy\":" + std::string(channel_is_busy() ? "true" : "false") + ",";
        j += "\"tx_enabled\":" + std::string(txgate.enabled() ? "true" : "false") + ",";
        bool ready = false;
        {
            std::lock_guard<std::mutex> lk(tx.mu);
            ready = keyer_is_ready();
        }
        j += "\"keyer_ready\":" + std::string(ready ? "true" : "false");
        return j + "}";
    };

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
    http.route("/api/station", [&](const HttpRequest&) {
        std::string j = "{";
        j += "\"callsign\":\"" + json_escape(my_call()) + "\",";
        j += "\"name\":\"" + json_escape(stcfg.name) + "\",";
        j += "\"qth\":\"" + json_escape(stcfg.qth) + "\",";
        j += "\"wpm\":" + std::to_string(int(station_copy().wpm)) + ",";
        j += "\"config_loaded\":" + std::string(stcfg.loaded ? "true" : "false") + ",";
        j += "\"config_path\":\"" + json_escape(cfg_path) + "\",";
        j += "\"tx_enabled\":" + std::string(txgate.enabled() ? "true" : "false") + ",";
        bool ready = false;
        std::string key_desc;
        {
            std::lock_guard<std::mutex> tlk(tx.mu);
            ready = keyer_is_ready();
            key_desc = tx.key_desc;
        }
        j += "\"keyer_ready\":" + std::string(ready ? "true" : "false") + ",";
        j += "\"keyer\":\"" + json_escape(txgate.enabled() ? key_desc : "not opened: sending is off") + "\",";
        j += "\"keying\":\"" + json_escape(!txgate.enabled() ? "sending off: turn sending on from the web page to send"
                                              : ready ? "web page sending is connected to the keyer"
                                                            : "sending enabled, but no keyer: " + key_desc) + "\"";
        return HttpResponse::json(j + "}");
    });
    // Save station details entered on the web page (call sign, name, location, speed).
    http.route("/api/station/save", [&](const HttpRequest& req) {
        auto get = [&](const char* k) -> std::optional<std::string> {
            auto it = req.params.find(k);
            if (it == req.params.end()) return std::nullopt;
            return it->second;
        };
        auto clean_text = [](std::string v) {
            std::string o;
            for (unsigned char c : upper_ascii(v))
                if (c >= 32 && c != '=' && c != '#') o.push_back(char(c));
            while (!o.empty() && o.front() == ' ') o.erase(o.begin());
            while (!o.empty() && o.back() == ' ') o.pop_back();
            return o;
        };
        std::vector<std::pair<std::string, std::string>> kv;
        std::string err;
        StationConfig n = station_copy();
        if (auto v = get("callsign")) {
            std::string c;
            for (unsigned char ch : upper_ascii(*v))
                if (std::isalnum(ch) || ch == '/') c.push_back(char(ch));
            if (c.size() > 12) err = "That call sign is too long.";
            bool digit = false, alpha = false;
            for (char ch : c) { digit |= std::isdigit((unsigned char)ch); alpha |= std::isalpha((unsigned char)ch); }
            if (err.empty() && !c.empty() && !(digit && alpha)) err = "A call sign has both letters and numbers, for example K2ABC.";
            n.callsign = c;
            kv.push_back({"callsign", c});
        }
        if (auto v = get("name")) { n.name = clean_text(*v); kv.push_back({"name", n.name}); }
        if (auto v = get("qth")) { n.qth = clean_text(*v); kv.push_back({"qth", n.qth}); }
        if (auto v = get("wpm")) {
            double w = std::atof(v->c_str());
            if (w < 3 || w > 60) err = "The sending speed must be between 3 and 60 WPM.";
            else { n.wpm = w; kv.push_back({"wpm", std::to_string(int(w))}); }
        }
        if (!err.empty()) return HttpResponse::json("{\"ok\":false,\"error\":\"" + json_escape(err) + "\"}", 400);
        std::string serr;
        if (!kv.empty() && !save_config_values(cfg_path, kv, serr))
            return HttpResponse::json("{\"ok\":false,\"error\":\"Could not save the settings: " + json_escape(serr) + "\"}", 500);
        {
            std::lock_guard<std::mutex> lk(cfg_mu);
            bool call_changed = stcfg.callsign != n.callsign;
            stcfg.callsign = n.callsign;
            stcfg.name = n.name;
            stcfg.qth = n.qth;
            stcfg.wpm = n.wpm;
            stcfg.loaded = true;
            (void)call_changed;
        }
        std::printf("station details saved: call sign %s\n", n.callsign.empty() ? "(not set)" : n.callsign.c_str());
        std::fflush(stdout);
        return HttpResponse::json("{\"ok\":true}");
    });
    http.route("/api/send/preview", [&](const HttpRequest& req) {
        auto get = [&](const char* k) {
            auto it = req.params.find(k);
            return it == req.params.end() ? std::string() : it->second;
        };
        return HttpResponse::json(prep_json(get("text"), get("literal") == "1", get("add_id") == "1"));
    });
    http.route("/api/replies", [&](const HttpRequest& req) {
        std::string heard;
        auto idit = req.params.find("id");
        if (idit != req.params.end()) {
            BurstRecord rec;
            if (store->get(std::atoll(idit->second.c_str()), rec)) heard = rec.raw_text;
        } else {
            auto it = req.params.find("text");
            if (it != req.params.end()) heard = it->second;
        }
        ReplyPlan p = suggest_replies(heard, station_copy());
        std::string j = "{\"heard\":\"" + json_escape(heard) + "\",";
        j += "\"situation\":\"" + json_escape(p.situation) + "\",";
        j += "\"other_call\":\"" + json_escape(p.other_call) + "\",";
        j += "\"summary\":\"" + json_escape(p.summary) + "\",\"replies\":[";
        for (size_t i = 0; i < p.replies.size(); ++i) {
            const auto& r = p.replies[i];
            j += std::string(i ? "," : "") + "{\"label\":\"" + json_escape(r.label) + "\",\"cw\":\"" +
                 json_escape(r.cw) + "\",\"english\":\"" + json_escape(r.english) + "\"}";
        }
        j += "],\"tx_enabled\":" + std::string(txgate.enabled() ? "true" : "false") + "}";
        return HttpResponse::json(j);
    });
    http.route("/api/bursts", [&](const HttpRequest& req) {
        int limit = 200;
        auto it = req.params.find("limit");
        if (it != req.params.end()) limit = std::clamp(std::atoi(it->second.c_str()), 1, 5000);
        std::string s = "[";
        auto recs = store->recent(limit);
        for (size_t i = 0; i < recs.size(); ++i) s += (i ? "," : "") + burst_to_json(recs[i]);
        return HttpResponse::json(s + "]");
    });

    auto param = [](const HttpRequest& req, const char* k) {
        auto it = req.params.find(k);
        return it == req.params.end() ? std::string() : it->second;
    };
    http.route("/api/rig", [&](const HttpRequest&) { return HttpResponse::json(rig_json()); });
    http.route("/api/rig/models", [&](const HttpRequest& req) {
        std::string q = param(req, "q");
        for (auto& c : q) c = char(std::tolower((unsigned char)c));
        std::string j = "[";
        int n = 0;
        for (const auto& m : cat_models()) {
            std::string hay = m.mfg + " " + m.name + " " + std::to_string(m.model);
            for (auto& c : hay) c = char(std::tolower((unsigned char)c));
            if (!q.empty() && hay.find(q) == std::string::npos) continue;
            j += std::string(n++ ? "," : "") + "{\"model\":" + std::to_string(m.model) + ",\"mfg\":\"" +
                 json_escape(m.mfg) + "\",\"name\":\"" + json_escape(m.name) + "\"}";
        }
        return HttpResponse::json(j + "]");
    });
    http.route("/api/rig/connect", [&](const HttpRequest& req) {
        std::string model = param(req, "model");
        std::string dev = param(req, "device");
        int baud = std::atoi(param(req, "baud").c_str());
        if (model.empty()) return HttpResponse::json("{\"ok\":false,\"error\":\"choose a radio model\"}", 400);
        std::string e = rig_connect(model, dev, baud);
        if (e.empty() && param(req, "save") == "1") {
            std::string serr;
            save_config_values(cfg_path, {{"rig_model", model}, {"rig_device", dev}, {"rig_baud", std::to_string(baud)}}, serr);
        }
        std::string j = rig_json();
        j = "{\"ok\":" + std::string(e.empty() ? "true" : "false") + ",\"error\":\"" + json_escape(e) + "\",\"rig\":" + j + "}";
        return HttpResponse::json(j);
    });
    http.route("/api/rig/disconnect", [&](const HttpRequest&) {
        std::lock_guard<std::mutex> lk(rs.mu);
        rs.rig.close();
        rs.connected = false;
        rs.status = "Radio not connected";
        return HttpResponse::json("{\"ok\":true}");
    });
    // Stop a look-around and leave the radio where the operator asked, instead
    // of putting it back where the look-around started.
    auto stop_survey_for_operator_tune = [&]() {
        if (!survey.running.load() && !survey.th.joinable()) return;
        survey.keep_operator_freq = true;
        survey.stop = true;
        if (survey.th.joinable()) survey.th.join();
    };
    http.route("/api/rig/set", [&](const HttpRequest& req) {
        if (!param(req, "freq").empty()) stop_survey_for_operator_tune();
        std::lock_guard<std::mutex> lk(rs.mu);
        if (!rs.connected) {
            return HttpResponse::json("{\"ok\":false,\"error\":\"Radio not connected. Nothing was changed.\"}", 409);
        }
        std::string errors;
        auto add_err = [&](const std::string& e) { errors += (errors.empty() ? "" : "; ") + e; };
        if (!param(req, "freq").empty()) {
            double hz = std::atof(param(req, "freq").c_str());
            CatResult r = rs.rig.set_freq(hz);
            if (!r.ok) add_err(r.error);
        }
        if (!param(req, "mode").empty()) {
            CatResult r = rs.rig.set_mode(param(req, "mode"));
            if (!r.ok) add_err(r.error);
        }
        for (const char* c : {"AF", "RF", "CWPITCH", "IF", "AGC", "NB", "NR", "ANF"}) {
            std::string v = param(req, c);
            if (v.empty()) {
                std::string lc = c;
                for (auto& ch : lc) ch = char(std::tolower((unsigned char)ch));
                v = param(req, lc.c_str());
            }
            if (v.empty()) continue;
            CatResult r = rs.rig.set_control(c, std::atof(v.c_str()));
            if (!r.ok) add_err(r.error);
        }
        rig_refresh();
        std::string j = "{\"ok\":" + std::string(errors.empty() ? "true" : "false") + ",\"error\":\"" + json_escape(errors) + "\"}";
        return HttpResponse::json(j);
    });
    // Click a signal on the listen waterfall: retune so that tone becomes the
    // listening pitch. Receive only; never touches PTT.
    http.route("/api/rig/listen", [&](const HttpRequest& req) {
        stop_survey_for_operator_tune();
        std::lock_guard<std::mutex> lk(rs.mu);
        if (!rs.connected) {
            return HttpResponse::json("{\"ok\":false,\"error\":\"Radio not connected. Nothing was changed.\"}", 409);
        }
        rig_refresh();
        double dial = 0;
        if (!param(req, "freq").empty()) {
            dial = parse_freq_hz(param(req, "freq"));
        } else if (!param(req, "audio_hz").empty()) {
            if (!rs.have_freq) {
                return HttpResponse::json("{\"ok\":false,\"error\":\"The radio frequency is not known yet. Nothing was changed.\"}", 409);
            }
            double audio = std::atof(param(req, "audio_hz").c_str());
            if (!(audio >= 0) || audio > kListenAudioMaxHz + 50) {
                return HttpResponse::json("{\"ok\":false,\"error\":\"Click a signal on the listening picture. Nothing was changed.\"}", 400);
            }
            std::string mode = rs.have_mode ? rs.mode : "CW";
            dial = click_to_dial_hz(rs.freq_hz, mode, rs.pitch_hz, audio);
        } else {
            return HttpResponse::json("{\"ok\":false,\"error\":\"Choose a frequency to listen to. Nothing was changed.\"}", 400);
        }
        if (!(dial > 0)) {
            return HttpResponse::json("{\"ok\":false,\"error\":\"That frequency is not usable. Nothing was changed.\"}", 400);
        }
        CatResult r = rs.rig.set_freq(dial);
        rig_refresh();
        char b[192];
        std::snprintf(b, sizeof b, "{\"ok\":%s,\"error\":\"%s\",\"freq_hz\":%.0f}",
                      r.ok ? "true" : "false", json_escape(r.ok ? "" : r.error).c_str(),
                      rs.have_freq ? rs.freq_hz : dial);
        return HttpResponse::json(b, r.ok ? 200 : 500);
    });
    http.route("/api/bands", [&](const HttpRequest&) {
        std::string j = "[";
        const auto& spots = cw_band_spots();
        for (size_t i = 0; i < spots.size(); ++i) {
            char b[192];
            std::snprintf(b, sizeof b,
                          "%s{\"name\":\"%s\",\"cw_hz\":%.0f,\"look_from_hz\":%.0f,\"look_to_hz\":%.0f}",
                          i ? "," : "", spots[i].name, spots[i].cw_hz, spots[i].look_from_hz, spots[i].look_to_hz);
            j += b;
        }
        return HttpResponse::json(j + "]");
    });
    http.route("/api/survey", [&](const HttpRequest&) { return HttpResponse::json(survey_json()); });
    http.route("/api/survey/stop", [&](const HttpRequest&) {
        survey.stop = true;
        return HttpResponse::json("{\"ok\":true}");
    });
    http.route("/api/survey/start", [&](const HttpRequest& req) {
        if (survey.running.load()) {
            return HttpResponse::json("{\"ok\":false,\"error\":\"A look-around is already running.\"}", 409);
        }
        {
            std::lock_guard<std::mutex> lk(rs.mu);
            if (!rs.connected) {
                return HttpResponse::json("{\"ok\":false,\"error\":\"Connect a radio first. Looking around moves the radio across the chosen frequencies.\"}", 409);
            }
        }
        double from = parse_freq_hz(param(req, "from"));
        double to = parse_freq_hz(param(req, "to"));
        double step = param(req, "step").empty() ? 500 : std::atof(param(req, "step").c_str());
        if (from <= 0 || to <= 0) {
            std::lock_guard<std::mutex> lk(rs.mu);
            rig_refresh();
            double dial = rs.have_freq ? rs.freq_hz : 14060000;
            from = dial - 10000;
            to = dial + 10000;
        }
        SurveyPlan plan = make_survey_plan(from, to, step);
        if (!plan.error.empty()) {
            return HttpResponse::json("{\"ok\":false,\"error\":\"" + json_escape(plan.error) + "\"}", 400);
        }
        if (survey.th.joinable()) survey.th.join();
        {
            std::lock_guard<std::mutex> lk(survey.mu);
            survey.stop = false;
            survey.keep_operator_freq = false;
            survey.running = true;
            survey.error.clear();
            survey.status = "Looking around the chosen frequencies. The radio is moving, so copying pauses until this finishes.";
            survey.from_hz = plan.from_hz;
            survey.to_hz = plan.to_hz;
            survey.step_hz = plan.step_hz;
            survey.done = 0;
            survey.points.assign(plan.freqs.size(), SurveyPoint{});
            for (size_t i = 0; i < plan.freqs.size(); ++i) survey.points[i].freq_hz = plan.freqs[i];
        }
        survey.th = std::thread([&, plan]() {
            double restore = 0;
            std::string restore_mode;
            {
                std::lock_guard<std::mutex> lk(rs.mu);
                rig_refresh();
                restore = rs.have_freq ? rs.freq_hz : 0;
                restore_mode = rs.mode;
            }
            {
                std::lock_guard<std::mutex> lk(survey.mu);
                survey.restore_hz = restore;
            }
            for (size_t i = 0; i < plan.freqs.size() && !g_stop && !survey.stop.load(); ++i) {
                {
                    std::lock_guard<std::mutex> lk(tx.mu);
                    if (tx.active || tx.held) {
                        std::lock_guard<std::mutex> sl(survey.mu);
                        survey.error = "Look-around stopped because a message is being sent or held.";
                        break;
                    }
                }
                {
                    std::lock_guard<std::mutex> lk(rs.mu);
                    if (!rs.connected) {
                        std::lock_guard<std::mutex> sl(survey.mu);
                        survey.error = "Look-around stopped because the radio was lost.";
                        break;
                    }
                    CatResult r = rs.rig.set_freq(plan.freqs[i]);
                    if (!r.ok) {
                        std::lock_guard<std::mutex> sl(survey.mu);
                        survey.error = "Look-around stopped: " + r.error;
                        break;
                    }
                    rig_refresh();
                }
                // Let the radio and the audio settle, then measure.
                std::this_thread::sleep_for(std::chrono::milliseconds(180));
                {
                    std::lock_guard<std::mutex> lk(listen_mu);
                    listen_audio.clear();
                }
                std::this_thread::sleep_for(std::chrono::milliseconds(280));
                double pitch = kDefaultCwPitchHz;
                {
                    std::lock_guard<std::mutex> lk(rs.mu);
                    pitch = rs.pitch_hz;
                }
                double level = measure_listen_db(pitch);
                std::this_thread::sleep_for(std::chrono::milliseconds(280));
                level = std::max(level, measure_listen_db(pitch));
                std::lock_guard<std::mutex> sl(survey.mu);
                survey.points[i].level_db = level;
                survey.done = i + 1;
                char b[128];
                std::snprintf(b, sizeof b, "Looking around: %zu of %zu frequencies.", survey.done, plan.freqs.size());
                survey.status = b;
            }
            const bool keep = survey.keep_operator_freq.load();
            if (!keep && restore > 0) {
                std::lock_guard<std::mutex> lk(rs.mu);
                if (rs.connected) {
                    rs.rig.set_freq(restore);
                    if (!restore_mode.empty()) rs.rig.set_mode(restore_mode);
                    rig_refresh();
                }
            }
            std::lock_guard<std::mutex> sl(survey.mu);
            survey.running = false;
            if (keep) survey.status = "Look-around stopped because a frequency was chosen. The radio stayed where you tuned it.";
            else if (survey.stop.load()) survey.status = "Look-around stopped. The radio was put back where it was.";
            else if (!survey.error.empty()) survey.status = survey.error;
            else survey.status = "Look-around finished. Brighter marks are stronger signals. Click a mark to listen there. The radio was put back where it was.";
        });
        return HttpResponse::json("{\"ok\":true}");
    });
    // PTT on is transmitting: refused unless sending is enabled. PTT off always allowed.
    http.route("/api/rig/ptt", [&](const HttpRequest& req) {
        bool on = param(req, "on") == "1";
        std::lock_guard<std::mutex> lk(rs.mu);
        if (!rs.connected) return HttpResponse::json("{\"ok\":false,\"error\":\"Radio not connected. Nothing was changed.\"}", 409);
        CatResult r = rs.rig.set_ptt(on, txgate);
        return HttpResponse::json("{\"ok\":" + std::string(r.ok ? "true" : "false") + ",\"error\":\"" + json_escape(r.error) + "\"}",
                                  r.ok ? 200 : 403);
    });
    http.route("/api/rig/detect", [&](const HttpRequest& req) {
        DetectOptions d;
        std::string ports = param(req, "ports");
        if (!ports.empty()) {
            std::istringstream in(ports);
            std::string p;
            while (std::getline(in, p, ',')) if (!p.empty()) d.ports.push_back(p);
        }
        std::string models = param(req, "models");
        if (!models.empty()) {
            std::istringstream in(models);
            std::string m;
            while (std::getline(in, m, ',')) {
                int n = cat_model_from_string(m);
                if (n > 0) d.models.push_back(n);
            }
        }
        // Close our own connection while probing, then reconnect.
        std::string prev_model, prev_dev;
        int prev_baud = 0;
        bool was = false;
        {
            std::lock_guard<std::mutex> lk(rs.mu);
            was = rs.connected;
            prev_model = rs.model_setting;
            prev_dev = rs.device;
            prev_baud = rs.baud;
            if (was) {
                rs.rig.close();
                rs.connected = false;
                rs.status = "Radio not connected (detecting)";
            }
        }
        DetectResult r = detect_radios(d);
        if (was) rig_connect(prev_model, prev_dev, prev_baud);
        std::string j = "{\"message\":\"" + json_escape(r.message) + "\",\"attempts\":" + std::to_string(r.attempts) + ",\"ports\":[";
        for (size_t i = 0; i < r.ports_tried.size(); ++i) j += (i ? ",\"" : "\"") + json_escape(r.ports_tried[i]) + "\"";
        j += "],\"matches\":[";
        for (size_t i = 0; i < r.matches.size(); ++i) {
            const auto& m = r.matches[i];
            char b[64];
            std::snprintf(b, sizeof b, "%.0f", m.freq_hz);
            j += std::string(i ? "," : "") + "{\"port\":\"" + json_escape(m.port) + "\",\"model\":" + std::to_string(m.model) +
                 ",\"name\":\"" + json_escape(m.model_name) + "\",\"baud\":" + std::to_string(m.baud) + ",\"id\":\"" + json_escape(m.id) + "\",\"id_confirmed\":" +
                 (m.id_confirmed ? "true" : "false") + ",\"freq_hz\":" + b + "}";
        }
        return HttpResponse::json(j + "]}");
    });
    http.route("/api/cq", [&](const HttpRequest&) {
        if (my_call().empty()) {
            return HttpResponse::json("{\"ok\":false,\"error\":\"Your call sign is not set. Enter it under Your station details in the Send section, or add callsign = <your call> to the station config file.\"}");
        }
        std::string cw = "CQ CQ CQ DE " + my_call() + " " + my_call() + " K";
        return HttpResponse::json("{\"ok\":true,\"label\":\"Call anyone (CQ)\",\"cw\":\"" + json_escape(cw) +
                                  "\",\"english\":\"" + json_escape(prepare_send(cw, true).english) + "\"}");
    });
    http.route("/api/log", [&](const HttpRequest& req) {
        int limit = 300;
        if (!param(req, "limit").empty()) limit = std::clamp(std::atoi(param(req, "limit").c_str()), 1, 10000);
        std::string j = "[";
        auto v = store->recent_contacts(limit);
        for (size_t i = 0; i < v.size(); ++i) j += (i ? "," : "") + contact_json(v[i]);
        return HttpResponse::json(j + "]");
    });
    http.route("/api/log/export", [&](const HttpRequest&) {
        auto csv = [](const std::string& s) {
            std::string o = "\"";
            for (char c : s) { if (c == '"') o += '"'; o += c; }
            return o + "\"";
        };
        std::string out = "id,local_time,utc_time,direction,status,other_call,typed,text,english,burst_id,note\n";
        for (const auto& e : store->recent_contacts(100000)) {
            out += std::to_string(e.id) + "," + csv(zone_time_string(e.time_utc_ms)) + "," + csv(utc_time_string(e.time_utc_ms)) + "," +
                   csv(e.direction) + "," + csv(e.status) + "," + csv(e.other_call) + "," + csv(e.typed) + "," + csv(e.text) + "," +
                   csv(e.english) + "," + std::to_string(e.burst_id) + "," + csv(e.note) + "\n";
        }
        HttpResponse r;
        r.content_type = "text/csv; charset=utf-8";
        r.body = out;
        r.headers["Content-Disposition"] = "attachment; filename=\"doomsdaycw-contact-log.csv\"";
        return r;
    });
    // Prepare (never key) a message and log it as not sent.
    http.route("/api/send/prepare", [&](const HttpRequest& req) {
        std::string typed = param(req, "text");
        bool literal = param(req, "literal") == "1";
        SendPrep p;
        IdPlan id;
        {
            std::lock_guard<std::mutex> lk(tx.mu);
            plan_cw(typed, literal, param(req, "add_id") == "1", p, id);
        }
        bool busy = channel_is_busy();
        ContactEntry e;
        e.time_utc_ms = now_utc_ms();
        e.direction = "tx";
        e.status = busy ? "held_channel_busy" : "not_sent";
        e.typed = typed;
        e.text = id.cw;
        e.english = prepare_send(id.cw, true).english;
        e.note = busy ? "Channel busy: another station is sending. Message held, not sent."
                      : (txgate.enabled() ? "Prepared, not sent." : "Prepared. Sending is not enabled.");
        store->add_contact(e);
        std::string j = prep_json(typed, literal, param(req, "add_id") == "1");
        j.pop_back();
        j += ",\"held\":" + std::string(busy ? "true" : "false") + ",\"result\":\"" + json_escape(e.note) + "\"}";
        return HttpResponse::json(j);
    });

    // Send a prepared message from the web page. Only keys when --enable-tx
    // was given and a keying port is configured and open.
    auto tx_status_json = [&]() {
        std::lock_guard<std::mutex> lk(tx.mu);
        std::string j = "{";
        j += "\"tx_enabled\":" + std::string(txgate.enabled() ? "true" : "false") + ",";
        j += "\"keyer_ready\":" + std::string(keyer_is_ready() ? "true" : "false") + ",";
        j += "\"keyer\":\"" + json_escape(txgate.enabled() ? tx.key_desc : "not opened: sending is off") + "\",";
        j += "\"state\":\"" + tx.state + "\",";
        j += "\"current_cw\":\"" + json_escape(tx.current_cw) + "\",";
        j += "\"held_text\":\"" + json_escape(tx.held && tx.state == "held" ? tx.held->typed : "") + "\",";
        j += "\"channel_busy\":" + std::string(channel_is_busy() ? "true" : "false") + ",";
        j += "\"last_result\":\"" + json_escape(tx.last_result) + "\",";
        j += "\"seq\":" + std::to_string(tx.seq) + ",";
        j += "\"in_contact\":" + std::string(tx.ids.in_contact() ? "true" : "false") + ",";
        j += "\"lockout\":" + std::string(txgate.lockout() ? "true" : "false") + ",";
        j += "\"relay\":" + std::string(relay_on.load() ? "true" : "false");
        return j + "}";
    };
    http.route("/api/send/status", [&](const HttpRequest&) { return HttpResponse::json(tx_status_json()); });

    // Hard transmit lockout. Turning it on is always allowed. Turning it off
    // does not enable sending by itself: the operator must still turn sending on.
    http.route("/api/lockout", [&](const HttpRequest& req) {
        if (req.params.count("on")) {
            bool on = param(req, "on") == "1";
            txgate.set_lockout(on);
            if (on) tx.abort = true;  // stop a transmission in progress
            std::string serr;
            save_config_values(cfg_path, {{"tx_lockout", on ? "yes" : "no"}}, serr);
            std::printf("transmit lockout: %s (set from the web page)\n", on ? "ON" : "off");
            std::fflush(stdout);
        }
        return HttpResponse::json(std::string("{\"ok\":true,\"lockout\":") + (txgate.lockout() ? "true" : "false") +
                                  ",\"tx_enabled\":" + (txgate.enabled() ? "true" : "false") + "}");
    });

    // Turn sending on or off from the web page. Enabling requires confirm=1 so
    // a stray request cannot allow the radio to send. Sending is never saved
    // as on: a restart starts with sending off unless --enable-tx is given.
    http.route("/api/tx", [&](const HttpRequest& req) {
        auto status = [&](bool ok, const std::string& error, int code = 200) {
            std::lock_guard<std::mutex> lk(tx.mu);
            std::string j = "{\"ok\":" + std::string(ok ? "true" : "false");
            j += ",\"error\":\"" + json_escape(error) + "\"";
            j += ",\"tx_enabled\":" + std::string(txgate.enabled() ? "true" : "false");
            j += ",\"lockout\":" + std::string(txgate.lockout() ? "true" : "false");
            j += ",\"keyer_ready\":" + std::string(keyer_is_ready() ? "true" : "false");
            j += ",\"keyer\":\"" + json_escape(tx.key_desc) + "\"}";
            return HttpResponse::json(j, code);
        };
        if (!req.params.count("on")) return status(true, "");
        bool on = param(req, "on") == "1";
        if (on) {
            if (param(req, "confirm") != "1") {
                return status(false, "Sending was not turned on. Confirm that the radio can then send.", 400);
            }
            {
                std::lock_guard<std::mutex> lk(tx.mu);
                open_keyer_locked();
                txgate.enable();
            }
            std::printf("sending: ENABLED from the web page, keyer: %s\n", tx.key_desc.c_str());
            std::fflush(stdout);
            return status(true, "");
        }
        tx.abort = true;
        txgate.disable();
        {
            std::unique_lock<std::mutex> lk(tx.mu);
            if (tx.held) {
                if (tx.held->log_id > 0) {
                    try { store->update_contact_status(tx.held->log_id, "not_sent", "Not sent: sending was turned off."); } catch (...) {}
                }
                if (tx.held->relay_id) {
                    try { store->set_relay_status(tx.held->relay_id, "stored", "Waiting: sending was turned off."); } catch (...) {}
                }
                tx.held.reset();
                if (!tx.active) tx.state = "idle";
            }
            tx.last_result = "Sending is OFF. The radio cannot send.";
            ++tx.seq;
            // Wait for a transmission in progress to release the key.
            tx.cv.wait_for(lk, std::chrono::seconds(3), [&] { return !tx.active; });
            if (!tx.active) close_keyer_locked();
        }
        std::printf("sending: off (turned off from the web page)\n");
        std::fflush(stdout);
        return status(true, "");
    });
    http.route("/api/relay", [&](const HttpRequest& req) {
        if (param(req, "on") == "1" || param(req, "on") == "0") relay_on = param(req, "on") == "1";
        if (!param(req, "drop").empty()) store->set_relay_status(std::atoll(param(req, "drop").c_str()), "dropped", "Dropped by the operator.");
        std::string j = "{\"relay\":" + std::string(relay_on.load() ? "true" : "false") + ",\"items\":[";
        auto v = store->recent_relay(100);
        for (size_t i = 0; i < v.size(); ++i) {
            const auto& r = v[i];
            j += std::string(i ? "," : "") + "{\"id\":" + std::to_string(r.id) + ",\"time_local\":\"" + json_escape(zone_time_string(r.time_utc_ms)) +
                 "\",\"time_utc\":\"" + json_escape(utc_time_string(r.time_utc_ms)) + "\",\"text\":\"" + json_escape(r.text) +
                 "\",\"status\":\"" + json_escape(r.status) + "\",\"note\":\"" + json_escape(r.note) + "\"}";
        }
        return HttpResponse::json(j + "]}");
    });

    http.route("/api/send", [&](const HttpRequest& req) {
        std::string typed = param(req, "text");
        bool literal = param(req, "literal") == "1";
        bool add_id = param(req, "add_id") == "1";
        SendPrep p;
        IdPlan id;
        {
            std::lock_guard<std::mutex> lk(tx.mu);
            plan_cw(typed, literal, add_id, p, id);
        }
        auto reply = [&](const std::string& status, const std::string& result, bool held, int code = 200) {
            std::string j = prep_json(typed, literal, add_id);
            j.pop_back();
            j += ",\"status\":\"" + status + "\",\"held\":" + (held ? "true" : "false") + ",\"result\":\"" +
                 json_escape(result) + "\"}";
            return HttpResponse::json(j, code);
        };
        auto log = [&](const std::string& status, const std::string& note) {
            ContactEntry e;
            e.time_utc_ms = now_utc_ms();
            e.direction = "tx";
            e.status = status;
            e.typed = typed;
            e.text = id.cw;
            e.english = prepare_send(id.cw, true).english;
            e.note = note;
            return store->add_contact(e);
        };
        if (id.cw.find_first_not_of(' ') == std::string::npos) {
            return reply("empty", "Nothing to send: the message is empty.", false, 400);
        }
        if (txgate.lockout()) {
            std::string note = "Not sent: the transmit lockout is on. Nothing is sent while the lockout is on.";
            log("not_sent", note);
            {
                std::lock_guard<std::mutex> lk(tx.mu);
                tx.last_result = note;
                ++tx.seq;
            }
            return reply("not_sent", note, false, 403);
        }
        if (!txgate.enabled()) {
            std::string note = "Not sent: sending is off. Turn sending on from the web page to allow the radio to send.";
            log("not_sent", note);
            {
                std::lock_guard<std::mutex> lk(tx.mu);
                tx.last_result = note;
                ++tx.seq;
            }
            return reply("not_sent", note, false, 403);
        }
        bool ready_now = false;
        std::string key_desc_now;
        {
            std::lock_guard<std::mutex> klk(tx.mu);
            ready_now = keyer_is_ready();
            key_desc_now = tx.key_desc;
        }
        if (!ready_now) {
            std::string note = "Not sent: sending is enabled, but there is no keyer (" + key_desc_now +
                               "). Set key_device in the config or use --key-device.";
            log("failed", note);
            {
                std::lock_guard<std::mutex> lk(tx.mu);
                tx.last_result = note;
                ++tx.seq;
            }
            return reply("failed", note, false, 409);
        }
        std::unique_lock<std::mutex> lk(tx.mu);
        if (tx.held) {
            lk.unlock();
            return reply("busy", "Not accepted: another message is already held, waiting for the channel to clear.", true, 409);
        }
        bool busy = channel_is_busy();
        TxJob job{typed, literal, add_id, 0};
        bool hold = busy || tx.active;
        if (hold) {
            std::string note = busy ? "Held: another station is sending on the channel. The message will be sent when the channel is clear."
                                    : "Held: another message is being sent. This one will follow.";
            lk.unlock();
            job.log_id = log("held", note);
            lk.lock();
            tx.held = job;
            tx.state = tx.active ? "sending" : "held";
            tx.last_result = note;
            ++tx.seq;
            tx.cv.notify_all();
            lk.unlock();
            return reply("held", note, true);
        }
        lk.unlock();
        job.log_id = log("queued", "Sending.");
        lk.lock();
        // The sender thread keys it; it is marked active straight away so a
        // second request cannot start another transmission.
        tx.held = job;  // picked up immediately by the sender thread
        tx.state = "sending";
        tx.last_result = "Sending: " + id.cw;
        ++tx.seq;
        tx.cv.notify_all();
        lk.unlock();
        return reply("sending", "Sending: " + id.cw, false);
    });
    http.route("/api/send/cancel", [&](const HttpRequest&) {
        std::unique_lock<std::mutex> lk(tx.mu);
        if (!tx.held || tx.state != "held") {
            return HttpResponse::json("{\"ok\":false,\"error\":\"No held message to cancel.\"}");
        }
        TxJob job = *tx.held;
        tx.held.reset();
        tx.state = tx.active ? "sending" : "idle";
        tx.last_result = "Held message cancelled. Nothing was sent.";
        ++tx.seq;
        lk.unlock();
        std::string note = "Held message cancelled by the operator. Not sent.";
        if (job.log_id <= 0 || !store->update_contact_status(job.log_id, "not_sent", note)) {
            ContactEntry e;
            e.time_utc_ms = now_utc_ms();
            e.direction = "tx";
            e.status = "not_sent";
            e.typed = job.typed;
            e.note = note;
            store->add_contact(e);
        }
        return HttpResponse::json("{\"ok\":true}");
    });
    http.route("/api/send/abort", [&](const HttpRequest&) {
        tx.abort = true;
        return HttpResponse::json("{\"ok\":true}");
    });

    http.route("/api/macros", [&](const HttpRequest&) {
        std::string j = "[";
        auto v = store->macros();
        for (size_t i = 0; i < v.size(); ++i) {
            SendPrep p = prepare_send(v[i].text);
            j += std::string(i ? "," : "") + "{\"id\":" + std::to_string(v[i].id) + ",\"label\":\"" + json_escape(v[i].label) +
                 "\",\"text\":\"" + json_escape(v[i].text) + "\",\"cw\":\"" + json_escape(p.cw) + "\"}";
        }
        return HttpResponse::json(j + "]");
    });
    http.route("/api/macros/add", [&](const HttpRequest& req) {
        std::string label = param(req, "label"), text = param(req, "text");
        if (text.empty()) return HttpResponse::json("{\"ok\":false,\"error\":\"empty message\"}", 400);
        if (label.empty()) label = text;
        int64_t id = store->add_macro(label, text);
        return HttpResponse::json("{\"ok\":true,\"id\":" + std::to_string(id) + "}");
    });
    http.route("/api/macros/delete", [&](const HttpRequest& req) {
        bool ok = store->delete_macro(std::atoll(param(req, "id").c_str()));
        return HttpResponse::json(std::string("{\"ok\":") + (ok ? "true" : "false") + "}");
    });
    http.route("/api/audio", [&](const HttpRequest& req) {
        int64_t id = std::atoll(param(req, "id").c_str());
        std::string path = audio_dir + "/burst-" + std::to_string(id) + ".wav";
        std::ifstream f(path, std::ios::binary);
        if (!f) return HttpResponse::text("no saved audio for this transmission\n", 404);
        std::string body((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
        HttpResponse r;
        r.content_type = "audio/wav";
        r.body = body;
        return r;
    });
    http.route("/api/timezone", [&](const HttpRequest& req) {
        std::string tz = param(req, "tz");
        if (req.params.count("tz")) {
            std::string err;
            if (!set_display_timezone(tz, err)) return HttpResponse::json("{\"ok\":false,\"error\":\"" + json_escape(err) + "\"}", 400);
            std::string serr;
            save_config_values(cfg_path, {{"timezone", tz}}, serr);
        }
        int64_t now = now_utc_ms();
        return HttpResponse::json("{\"ok\":true,\"timezone\":\"" + json_escape(display_timezone()) + "\",\"local\":\"" +
                                  json_escape(zone_time_string(now)) + "\",\"utc\":\"" + json_escape(utc_time_string(now)) + "\"}");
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
    std::printf("DoomsdayCW station: listening for Morse code (CW)\n");
    std::printf("source: %s, %d Hz\n", source_name.c_str(), rate);
    std::printf("database: %s\n", store->path().c_str());
    std::printf("web UI: http://localhost:%d/", http.port());
    if (o.bind == "0.0.0.0") std::printf("  (from a phone on the LAN: http://<this computer's LAN IP>:%d/)", http.port());
    std::printf("\n");
    // Connect to the saved radio after the web UI is up, so a radio that
    // does not answer cannot keep the page from loading.
    {
        std::string model_s = !o.rig_model.empty() ? o.rig_model : stcfg.rig_model;
        std::string dev = !o.rig_device.empty() ? o.rig_device : stcfg.rig_device;
        int baud = o.rig_baud > 0 ? o.rig_baud : stcfg.rig_baud;
        if (!model_s.empty()) {
            std::thread([&, model_s, dev, baud]() {
            std::string e = rig_connect(model_s, dev, baud);
            std::printf("radio: %s\n", rs.status.c_str());
            std::fflush(stdout);
            (void)e;
            }).detach();
        } else {
            std::printf("radio: not connected (no radio configured)\n");
        }
    }

    std::fflush(stdout);

    // Band hopping (Phase 4): listen on several frequencies in turn. This only
    // changes the receive frequency through CAT. It never transmits, and it
    // waits while a message is being sent or held.
    std::thread hop_th;
    if (!o.hop_freqs.empty()) {
        std::vector<double> hops;
        std::istringstream hin(o.hop_freqs);
        std::string hf;
        while (std::getline(hin, hf, ',')) {
            double v = std::atof(hf.c_str());
            if (v > 0 && v < 1000) v *= 1e6;        // MHz
            else if (v >= 1000 && v < 100000) v *= 1e3;  // kHz
            if (v >= 100000) hops.push_back(v);
        }
        double interval = o.hop_interval >= 10 ? o.hop_interval : 10;
        if (hops.empty()) {
            std::printf("band hopping: no valid frequencies in --hop-freqs\n");
        } else {
            std::printf("band hopping: %zu frequencies, %.0f s each (receive only)\n", hops.size(), interval);
            hop_th = std::thread([&, hops, interval]() {
                size_t idx = 0;
                auto next_hop = std::chrono::steady_clock::now();
                while (!g_stop) {
                    std::this_thread::sleep_for(std::chrono::milliseconds(250));
                    if (std::chrono::steady_clock::now() < next_hop) continue;
                    {
                        std::lock_guard<std::mutex> lk(tx.mu);
                        if (tx.active || tx.held) continue;  // do not hop while sending or waiting to send
                    }
                    std::lock_guard<std::mutex> lk(rs.mu);
                    if (survey.running.load()) continue;  // look-around is using the radio
                    if (!rs.connected) { next_hop = std::chrono::steady_clock::now() + std::chrono::seconds(5); continue; }
                    double f = hops[idx % hops.size()];
                    CatResult r = rs.rig.set_freq(f);
                    std::printf("band hopping: set %.0f Hz %s\n", f, r.ok ? "ok" : ("failed: " + r.error).c_str());
                    std::fflush(stdout);
                    ++idx;
                    next_hop = std::chrono::steady_clock::now() + std::chrono::milliseconds(int64_t(interval * 1000));
                }
            });
        }
    }

    // Sender thread: keys the next message when the channel is clear.
    tx.th = std::thread([&]() {
        std::unique_lock<std::mutex> lk(tx.mu);
        while (true) {
            tx.cv.wait_for(lk, std::chrono::milliseconds(200));
            if (tx.stop || g_stop) {
                if (tx.held && tx.state == "held") {
                    tx.last_result = "Held message was not sent: stopping.";
                    if (tx.held->log_id > 0) {
                        try { store->update_contact_status(tx.held->log_id, "not_sent", "Held message was not sent: the program stopped."); } catch (...) {}
                    }
                    tx.held.reset();
                }
                break;
            }
            // Relay: when nothing else is waiting, pick the oldest stored
            // message and queue it for forwarding. It is only keyed if sending
            // is allowed, the lockout is off, and the channel is clear.
            if (!tx.held && !tx.active && relay_on.load() && txgate.allowed() && keyer_is_ready() && !channel_is_busy()) {
                try {
                    auto items = store->relay_items("stored", 1);
                    if (!items.empty()) {
                        TxJob job;
                        job.typed = items[0].text;
                        job.literal = true;
                        job.relay_id = items[0].id;
                        job.relay_cw = items[0].text;
                        ContactEntry e;
                        e.time_utc_ms = now_utc_ms();
                        e.direction = "tx";
                        e.status = "queued";
                        e.typed = items[0].text;
                        e.text = items[0].text;
                        e.english = prepare_send(items[0].text, true).english;
                        e.note = "Relay: forwarding a stored message.";
                        job.log_id = store->add_contact(e);
                        store->set_relay_status(items[0].id, "forwarding", "Being forwarded.");
                        tx.held = job;
                        tx.state = "sending";
                        ++tx.seq;
                    }
                } catch (const std::exception& ex) { std::cerr << "dcw-station: " << ex.what() << "\n"; }
            }
            if (!tx.held || tx.active) continue;
            if (!txgate.allowed()) {
                // Lockout (or sending not enabled): keep nothing waiting that could go out later by surprise.
                const char* why = txgate.lockout() ? "Not sent: the transmit lockout is on."
                                                   : "Not sent: sending is not enabled.";
                if (tx.held->log_id > 0) {
                    try { store->update_contact_status(tx.held->log_id, "not_sent", why); } catch (...) {}
                }
                if (tx.held->relay_id) {
                    // Put a relay message that was waiting back in the queue, so it can be
                    // forwarded later when sending is allowed and the lockout is off.
                    try { store->set_relay_status(tx.held->relay_id, "stored", "Waiting: not forwarded while sending is blocked."); } catch (...) {}
                }
                tx.held.reset();
                tx.state = "idle";
                tx.last_result = why;
                ++tx.seq;
                continue;
            }
            if (channel_is_busy()) {
                if (tx.state != "held") {
                    tx.state = "held";
                    tx.last_result = "Held: another station is sending on the channel. The message will be sent when the channel is clear.";
                    ++tx.seq;
                }
                continue;
            }
            TxJob job = *tx.held;
            tx.held.reset();
            SendPrep p;
            IdPlan id;
            // Plan again now: identification may have become due while held.
            plan_cw(job.typed, job.literal, job.add_id, p, id);
            if (job.relay_id) {
                // Forwarding a stored message: send it as it was received, and
                // identify this station if the identification rules require it.
                id_sync_from_disk();
                bool due = tx.ids.due(steady_s());
                id = plan_identification(job.relay_cw, my_call(), false, due);
                if (!id.id_added) id.cw = job.relay_cw;
            }
            tx.active = true;
            tx.state = "sending";
            tx.current_cw = id.cw;
            tx.last_result = "Sending: " + id.cw;
            ++tx.seq;
            tx.abort = false;
            lk.unlock();

            KeyerOptions kopt;
            kopt.wpm = last_heard_wpm.load() > 0 ? last_heard_wpm.load() : station_copy().wpm;
            std::atomic<bool> stop_flag{false};
            // Abort when the program is stopping.
            std::thread watcher([&]() {
                while (!stop_flag.load()) {
                    if (g_stop || txgate.lockout() || !txgate.enabled()) tx.abort = true;
                    std::this_thread::sleep_for(std::chrono::milliseconds(20));
                }
            });
            KeyerResult kr;
            if (!tx.key) {
                kr.ok = false;
                kr.error = "no keyer";
            } else {
                kr = key_text(id.cw, *tx.key, txgate, kopt, &tx.abort);
            }
            stop_flag = true;
            watcher.join();
            std::string ignored;
            if (tx.key) tx.key->set(false, ignored);

            double done = steady_s();
            ContactEntry e;
            e.time_utc_ms = now_utc_ms();
            e.direction = "tx";
            e.typed = job.typed;
            e.text = id.cw;
            e.english = prepare_send(id.cw, true).english;
            std::string result;
            if (kr.ok) {
                e.status = "sent";
                char b[64];
                std::snprintf(b, sizeof b, "%.1f", kr.actual_seconds);
                e.note = std::string("Sent by the keyer (") + b + " s at " + std::to_string(int(kopt.wpm + 0.5)) + " WPM)." +
                         (id.note.empty() ? "" : " " + id.note);
                result = "Sent: " + id.cw;
            } else if (kr.aborted) {
                e.status = "aborted";
                e.note = "Sending aborted, key released.";
                result = "Sending aborted, key released.";
            } else {
                e.status = "failed";
                e.note = "Keying failed: " + kr.error;
                result = e.note;
            }
            // One log line per message: update the held/queued line instead of
            // adding a second line for the result.
            try {
                if (job.log_id <= 0 || !store->update_contact(job.log_id, e.status, e.text, e.english, e.note))
                    store->add_contact(e);
                if (job.relay_id) {
                    if (kr.ok) store->set_relay_status(job.relay_id, "forwarded", "Forwarded by the relay.");
                    else store->set_relay_status(job.relay_id, "failed", e.note);
                }
            } catch (const std::exception& ex) { std::cerr << "dcw-station: " << ex.what() << "\n"; }
            std::printf("send: %s [%s]\n", id.cw.c_str(), e.status.c_str());
            std::fflush(stdout);

            lk.lock();
            if (kr.ok || kr.aborted) {
                // Count an aborted transmission as a transmission: part of it went out.
                id_sync_from_disk();
                tx.ids.note_sent(done, contains_id(id.cw, my_call()), ends_contact(id.cw));
                id_save();
            }
            tx.active = false;
            tx.current_cw.clear();
            tx.state = tx.held ? "held" : "idle";
            tx.last_result = result;
            ++tx.seq;
            if (!txgate.enabled()) close_keyer_locked();
            tx.cv.notify_all();
        }
    });

    // Audio processing loop.
    StreamOptions sopt;
    sopt.decoder = o.dec;
    StreamDecoder dec(rate, sopt);
    WaterfallOptions wopt;
    Waterfall wf(rate, wopt);
    hub.wf_bins = wf.bins();

    // Rolling copy of recent audio (last 4 minutes) for saving burst clips.
    std::deque<float> ring;
    int64_t ring_start = 0;  // sample index of ring.front()
    std::mutex audio_mu;
    auto ring_t0 = [&]() { return double(ring_start) / rate; };
    const size_t ring_max = size_t(rate) * 240;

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
        r.marked_text = b.marked_text;
        r.llm_status = o.no_llm ? "skipped" : "pending";
        r.id = store->add_burst(r);
        store->get(r.id, r);
        {
            // Save the burst audio for replay.
            std::lock_guard<std::mutex> lk(audio_mu);
            double t0 = ring_t0();
            long a = long((b.start_s - 0.5 - t0) * rate);
            long z = long((b.end_s + 0.5 - t0) * rate);
            a = std::max(0L, a);
            z = std::min<long>(z, long(ring.size()));
            if (z > a) {
                std::error_code ec;
                fs::create_directories(audio_dir, ec);
                try {
                    write_wav(audio_dir + "/burst-" + std::to_string(r.id) + ".wav",
                              std::vector<float>(ring.begin() + a, ring.begin() + z), rate);
                } catch (const std::exception& e) {
                    std::cerr << "dcw-station: cannot save audio: " << e.what() << "\n";
                }
            }
        }
        {
            ContactEntry e;
            e.time_utc_ms = r.time_utc_ms;
            e.direction = "rx";
            e.status = "received";
            e.text = b.raw_text;
            e.english = prepare_send(b.raw_text, true).english;
            e.burst_id = r.id;
            ReplyPlan rp = suggest_replies(b.raw_text, station_copy());
            e.other_call = rp.other_call;
            try { store->add_contact(e); } catch (const std::exception& ex) { std::cerr << "dcw-station: " << ex.what() << "\n"; }
        }
        if (b.wpm > 0) last_heard_wpm = b.wpm;
        if (relay_on.load()) {
            // Store the received message for forwarding later. Our own
            // forwarded messages are not heard by this receiver while sending,
            // but skip anything that is only noise.
            std::string t = b.raw_text;
            size_t letters = 0;
            for (unsigned char c : t) if (std::isalnum(c)) ++letters;
            if (letters >= 3) {
                RelayItem ri;
                ri.time_utc_ms = r.time_utc_ms;
                ri.burst_id = r.id;
                ri.text = t;
                ri.status = "stored";
                ri.note = "Stored for forwarding.";
                try { store->add_relay(ri); } catch (const std::exception& ex) { std::cerr << "dcw-station: " << ex.what() << "\n"; }
            }
        }
        {
            // Alert when CQ or our call sign is heard.
            std::string up = upper_ascii(b.raw_text);
            std::istringstream in(up);
            std::string w;
            bool cq = false, mine = false;
            while (in >> w) {
                std::string bare;
                for (char c : w) if (std::isalnum((unsigned char)c) || c == '/') bare.push_back(c);
                if (bare == "CQ") cq = true;
                if (!my_call().empty() && bare == my_call()) mine = true;
            }
            if (cq || mine) {
                std::string j = "{\"id\":" + std::to_string(r.id) + ",\"reason\":\"" +
                                (mine ? "your call sign was heard" : "CQ (a station calling anyone) was heard") +
                                "\",\"raw\":\"" + json_escape(b.raw_text) + "\"}";
                hub.push("alert", j);
            }
        }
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
        {
            std::lock_guard<std::mutex> lk(listen_mu);
            listen_audio.insert(listen_audio.end(), buf.begin(), buf.begin() + n);
            if (listen_audio.size() > listen_keep)
                listen_audio.erase(listen_audio.begin(), listen_audio.begin() + long(listen_audio.size() - listen_keep));
        }
        {
            std::lock_guard<std::mutex> lk(audio_mu);
            ring.insert(ring.end(), buf.begin(), buf.begin() + n);
            while (ring.size() > ring_max) {
                ring.pop_front();
                ++ring_start;
            }
        }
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
        {
            bool busy = false;
            for (auto& l : u.live) busy = busy || l.sending;
            channel_busy = busy;
            if (busy)
                last_keyed_s = std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
        }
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

    {
        std::lock_guard<std::mutex> lk(tx.mu);
        tx.stop = true;
        tx.cv.notify_all();
    }
    if (tx.th.joinable()) tx.th.join();
    survey.stop = true;
    if (survey.th.joinable()) survey.th.join();
    if (hop_th.joinable()) hop_th.join();
    if (tx.key) tx.key->close();

    http.stop();
    llm.stop();
    std::printf("stopped\n");
    return 0;
}
