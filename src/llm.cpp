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

#include "llm.hpp"

#include <algorithm>
#include <cctype>
#include <map>
#include <set>
#include <sstream>
#include <cstdio>
#include <vector>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <cstdlib>
#include <deque>
#include <filesystem>
#include <mutex>
#include <thread>
#ifdef __linux__
#include <unistd.h>
#endif

#ifdef DCW_WITH_LLAMA
#include "llama.h"
#endif

namespace dcw {

namespace fs = std::filesystem;

namespace {

std::string base_name(const std::string& p) {
    if (p.empty()) return p;
    return fs::path(p).filename().string();
}

std::string first_gguf_in(const fs::path& dir) {
    std::error_code ec;
    if (!fs::is_directory(dir, ec)) return {};
    std::vector<std::string> found;
    for (auto& e : fs::directory_iterator(dir, ec)) {
        if (e.is_regular_file() && e.path().extension() == ".gguf") found.push_back(e.path().string());
    }
    std::sort(found.begin(), found.end());
    return found.empty() ? std::string() : found.front();
}

}  // namespace

std::string LlmWorker::find_model(const std::string& explicit_path) {
    std::error_code ec;
    if (!explicit_path.empty()) return fs::exists(explicit_path, ec) ? explicit_path : std::string();
    if (const char* env = std::getenv("DCW_MODEL")) {
        std::string p = env;
        if (!p.empty() && fs::exists(p, ec)) return p;
    }
    std::vector<fs::path> dirs = {"models", "../models"};
    if (const char* appdir = std::getenv("APPDIR")) {
        dirs.push_back(fs::path(appdir) / "usr/share/doomsdaycw/models");
        dirs.push_back(fs::path(appdir) / "models");
    }
#ifdef __linux__
    {
        char buf[4096];
        ssize_t n = ::readlink("/proc/self/exe", buf, sizeof buf - 1);
        if (n > 0) {
            buf[n] = '\0';
            fs::path exe_dir = fs::path(buf).parent_path();
            dirs.push_back(exe_dir / "models");
            dirs.push_back(exe_dir / "../models");
            dirs.push_back(exe_dir / "../share/doomsdaycw/models");
        }
    }
#endif
    if (const char* home = std::getenv("HOME")) {
        dirs.push_back(fs::path(home) / ".local/share/doomsdaycw/models");
    }
    dirs.push_back("/usr/local/share/doomsdaycw/models");
    dirs.push_back("/usr/share/doomsdaycw/models");
    for (auto& d : dirs) {
        std::string f = first_gguf_in(d);
        if (!f.empty()) return f;
    }
    return {};
}

struct LlmWorker::Impl {
    LlmOptions opt;
    std::string model_path;
    std::string status = "not loaded";
    bool available = false;
    mutable std::mutex mu;

    std::thread th;
    std::condition_variable cv;
    std::deque<std::pair<int64_t, std::string>> queue;
    bool stop = false;
    DoneFn done;

#ifdef DCW_WITH_LLAMA
    llama_model* model = nullptr;
    llama_context* ctx = nullptr;
    const llama_vocab* vocab = nullptr;
#endif
};

#ifdef DCW_WITH_LLAMA
bool LlmWorker::compiled_in() { return true; }
#else
bool LlmWorker::compiled_in() { return false; }
#endif

LlmWorker::LlmWorker(const LlmOptions& opt) : impl_(std::make_unique<Impl>()) {
    impl_->opt = opt;
    impl_->status = "not loaded";
}

LlmWorker::~LlmWorker() {
    stop();
#ifdef DCW_WITH_LLAMA
    if (impl_->ctx) llama_free(impl_->ctx);
    if (impl_->model) llama_model_free(impl_->model);
#endif
}

bool LlmWorker::available() const {
    std::lock_guard<std::mutex> lk(impl_->mu);
    return impl_->available;
}

std::string LlmWorker::status() const {
    std::lock_guard<std::mutex> lk(impl_->mu);
    return impl_->status;
}

std::string LlmWorker::model_name() const {
    std::lock_guard<std::mutex> lk(impl_->mu);
    return impl_->available ? base_name(impl_->model_path) : std::string();
}

bool LlmWorker::load() {
    Impl& m = *impl_;
    std::lock_guard<std::mutex> lk(m.mu);
    if (m.available) return true;
#ifndef DCW_WITH_LLAMA
    m.status = "unavailable: built without llama.cpp";
    return false;
#else
    if (!m.opt.model_path.empty() && !fs::exists(m.opt.model_path)) {
        m.status = "unavailable: model file not found: " + m.opt.model_path;
        return false;
    }
    std::string path = find_model(m.opt.model_path);
    if (path.empty()) {
        m.status = "unavailable: no model file found (raw CW only)";
        return false;
    }
    m.status = "loading " + base_name(path);
    llama_log_set([](ggml_log_level level, const char* text, void*) {
        if (level == GGML_LOG_LEVEL_ERROR) std::fputs(text, stderr);
    }, nullptr);
    llama_backend_init();
    llama_model_params mp = llama_model_default_params();
    m.model = llama_model_load_from_file(path.c_str(), mp);
    if (!m.model) {
        m.status = "unavailable: could not load model " + base_name(path);
        return false;
    }
    llama_context_params cp = llama_context_default_params();
    cp.n_ctx = uint32_t(std::max(512, m.opt.context));
    cp.n_batch = std::min<uint32_t>(cp.n_ctx, 512);
    int threads = m.opt.threads > 0 ? m.opt.threads : std::max(1u, std::thread::hardware_concurrency() / 2);
    cp.n_threads = threads;
    cp.n_threads_batch = threads;
    m.ctx = llama_init_from_model(m.model, cp);
    if (!m.ctx) {
        llama_model_free(m.model);
        m.model = nullptr;
        m.status = "unavailable: could not create model context";
        return false;
    }
    m.vocab = llama_model_get_vocab(m.model);
    m.model_path = path;
    m.available = true;
    m.status = "ready: " + base_name(path);
    return true;
#endif
}

#ifdef DCW_WITH_LLAMA
namespace {

// Few-shot prompt: small instruct models tend to echo instructions, but follow
// the format of worked examples.
const char* kSystem =
    "You rewrite raw Morse code (CW) copied from ham radio. Give two lines:\n"
    "CLEAN: the raw text, unchanged except spacing\n"
    "ENGLISH: the message in plain English with abbreviations expanded (CQ = calling any station, "
    "DE = from, PSE = please, TNX/TU = thanks, FER = for, UR = your, RST = signal report, "
    "NAME = my name is, QTH = my location is, GM = good morning, 73 = best regards, K = over, "
    "SK = end of contact). Keep call signs and numbers.";

const char* kShots =
    "<|im_start|>user\nCQ CQ DE K3LR K3LR PSE K<|im_end|>\n"
    "<|im_start|>assistant\nCLEAN: CQ CQ DE K3LR K3LR PSE K\n"
    "ENGLISH: calling any station calling any station from K3LR K3LR please over<|im_end|>\n"
    "<|im_start|>user\nR R TNX FER CALL UR RST 589 589 NAME JACK JACK 73 SK<|im_end|>\n"
    "<|im_start|>assistant\nCLEAN: R R TNX FER CALL UR RST 589 589 NAME JACK JACK 73 SK\n"
    "ENGLISH: received received thanks for CALL your signal report 589 589 my name is JACK JACK "
    "best regards end of contact<|im_end|>\n";

std::vector<llama_token> tokenize(const llama_vocab* vocab, const std::string& s, bool add_special) {
    int n = -llama_tokenize(vocab, s.c_str(), int32_t(s.size()), nullptr, 0, add_special, true);
    std::vector<llama_token> out(size_t(std::max(0, n)));
    if (n > 0) llama_tokenize(vocab, s.c_str(), int32_t(s.size()), out.data(), int32_t(out.size()), add_special, true);
    return out;
}

void batch_set_tokens(llama_batch_ext* batch, const llama_token* tokens, int32_t n_tokens, llama_pos pos_0) {
    llama_batch_ext_clear(batch);
    for (int32_t i = 0; i < n_tokens; ++i) {
        const int32_t idx = llama_batch_ext_add_token(batch, 0, tokens[i]);
        const llama_pos pos = pos_0 + i;
        llama_batch_ext_set_pos(batch, idx, &pos);
    }
    llama_batch_ext_set_output_logits(batch, n_tokens - 1, true);
}

}  // namespace
#endif



// Fixed abbreviation-expansion table used for the displayed ENGLISH line.
// Each abbreviation in the raw text is replaced by its expansion; every other
// token (call signs, names, numbers, unknown words) is copied unchanged. No
// words are added beyond these expansions, so the English line cannot contain
// greetings, names or locations that were not sent.
const std::map<std::string, std::string>& expansion_table() {
    static const std::map<std::string, std::string> t = {
        // Calling and addressing
        {"CQ", "calling any station"}, {"DE", "from"}, {"QRZ", "who is calling me?"},
        // Common words
        {"PSE", "please"}, {"PLS", "please"}, {"TNX", "thanks"}, {"TKS", "thanks"},
        {"TU", "thank you"}, {"FER", "for"}, {"UR", "your"}, {"URS", "yours"}, {"ES", "and"},
        {"HR", "here"}, {"NW", "now"}, {"WID", "with"}, {"VY", "very"}, {"ABT", "about"},
        {"AGN", "again"}, {"SRI", "sorry"}, {"HPE", "hope"}, {"CU", "see you"},
        {"CUL", "see you later"}, {"BCNU", "be seeing you"}, {"GB", "goodbye"},
        // Signal report and station details
        {"RST", "signal report"}, {"SIG", "signal"}, {"SIGS", "signals"}, {"RPT", "report"},
        {"NAME", "my name is"}, {"QTH", "my location is"}, {"OP", "operator"},
        {"RIG", "radio"}, {"ANT", "antenna"}, {"PWR", "power"}, {"WX", "weather"},
        {"TEMP", "temperature"}, {"HW", "how are you copying?"}, {"CPY", "copy"},
        // Greetings: only expanded when the abbreviation itself was sent
        {"GM", "good morning"}, {"GA", "good afternoon"}, {"GE", "good evening"},
        {"GN", "good night"}, {"GD", "good day"}, {"DR", "dear"}, {"OM", "friend"},
        {"YL", "woman operator"}, {"XYL", "wife"},
        // Acknowledgements
        {"R", "received"}, {"RR", "received"}, {"CFM", "I confirm"}, {"QSL", "I confirm receipt"},
        {"FB", "fine, good"}, {"WKD", "worked"}, {"GL", "good luck"},
        {"73", "best regards"}, {"88", "love and kisses"}, {"VY73", "best regards"},
        // Turn-taking and ending
        {"K", "over"}, {"KN", "over, only the called station"}, {"BK", "back to you"},
        {"BT", "break"}, {"BTU", "back to you"}, {"SK", "end of contact"}, {"AR", "end of message"},
        {"CL", "closing station"}, {"AS", "please wait"},
        // Common Q-codes
        {"QRM", "interference from other stations"}, {"QRN", "static noise"},
        {"QSB", "fading signal"}, {"QRP", "low power"}, {"QRO", "high power"},
        {"QSY", "change frequency"}, {"QRS", "send slower"}, {"QRQ", "send faster"},
        {"QRT", "stop sending"}, {"QRV", "ready"}, {"QRX", "please wait"}, {"QRL", "busy"}};
    return t;
}

std::string expand_cw(const std::string& raw) {
    std::string out;
    std::vector<std::string> toks;
    {
        std::istringstream in(raw);
        std::string t;
        while (in >> t) toks.push_back(t);
    }
    for (size_t ti = 0; ti < toks.size(); ++ti) {
        const std::string& tok = toks[ti];
        // "NAME IS BOB" and "QTH IS BOSTON": the expansion already contains "is".
        if (ti > 0 && (tok == "IS" || tok == "is")) {
            std::string prev = toks[ti - 1];
            for (auto& c : prev) c = char(std::toupper((unsigned char)c));
            if (prev == "NAME" || prev == "QTH") continue;
        }
        // Split off leading and trailing punctuation, keep it around the expansion.
        size_t b = 0, e = tok.size();
        while (b < e && !std::isalnum((unsigned char)tok[b]) && tok[b] != '/') ++b;
        while (e > b && !std::isalnum((unsigned char)tok[e - 1]) && tok[e - 1] != '/') --e;
        std::string core = tok.substr(b, e - b);
        std::string up;
        for (unsigned char c : core) up.push_back(char(std::toupper(c)));
        auto it = expansion_table().find(up);
        std::string exp = it != expansion_table().end() ? it->second : core;
        std::string tail = tok.substr(e);
        // Avoid "??" when the expansion already ends with the punctuation that follows.
        if (!exp.empty() && !tail.empty() && exp.back() == '?' && tail.front() == '?') exp.pop_back();
        std::string piece = tok.substr(0, b) + exp + tail;
        if (b == e) piece = tok;
        if (!out.empty()) out += ' ';
        out += piece;
    }
    return out;
}

// Model CLEAN line, if the model returned one.
std::string model_clean_line(const std::string& model_out) {
    std::istringstream lines(model_out);
    std::string line;
    while (std::getline(lines, line)) {
        size_t i = line.find_first_not_of(" \t");
        if (i == std::string::npos) continue;
        std::string t = line.substr(i);
        if (t.size() >= 6) {
            std::string lab;
            for (size_t j = 0; j < 6; ++j) lab.push_back(char(std::toupper((unsigned char)t[j])));
            if (lab == "CLEAN:") {
                std::string c = t.substr(6);
                size_t k = c.find_first_not_of(" \t");
                return k == std::string::npos ? std::string() : c.substr(k);
            }
        }
    }
    return {};
}

std::string collapse_spaces(const std::string& s) {
    std::string out;
    std::istringstream in(s);
    std::string w;
    while (in >> w) {
        if (!out.empty()) out += ' ';
        out += w;
    }
    return out;
}

// Output check. Small models sometimes add details that were not sent, for
// example a greeting or a location. Words in the model output that are not in
// the raw text, and are not ordinary English or a known expansion of a CW
// abbreviation that is in the raw text, are listed on an added CHECK line.
// The model text itself is not changed, and neither is the raw text.
std::vector<std::string> split_words(const std::string& s) {
    std::vector<std::string> out;
    std::string cur;
    for (unsigned char c : s) {
        if (std::isalnum(c)) {
            cur.push_back(char(std::tolower(c)));
        } else if (c == '\'' && !cur.empty()) {
            continue;  // keep contractions together: I'm -> im
        } else if (!cur.empty()) {
            out.push_back(cur);
            cur.clear();
        }
    }
    if (!cur.empty()) out.push_back(cur);
    return out;
}

const std::set<std::string>& plain_words() {
    static const std::set<std::string> w = {
        "a", "an", "the", "and", "of", "to", "in", "on", "at", "is", "are", "was", "be", "it", "its",
        "this", "that", "i", "you", "my", "your", "me", "we", "our", "he", "she", "his", "her", "they",
        "them", "with", "for", "from", "as", "by", "or", "but", "so", "not", "no", "yes", "ok", "okay",
        "all", "also", "here", "there", "then", "now", "will", "would", "can", "do", "does", "did",
        "have", "has", "had", "am", "been", "s", "m", "re", "d", "ll", "t", "ve", "im", "over", "please"};
    return w;
}

const std::map<std::string, std::vector<std::string>>& expansions() {
    static const std::map<std::string, std::vector<std::string>> e = {
        {"DE", {"from"}}, {"PSE", {"please"}}, {"PLS", {"please"}}, {"TNX", {"thanks", "thank", "you"}},
        {"TKS", {"thanks", "thank", "you"}}, {"TU", {"thanks", "thank", "you"}}, {"FER", {"for"}},
        {"UR", {"your", "you", "are"}}, {"RST", {"signal", "report"}}, {"NAME", {"my", "name", "is"}},
        {"QTH", {"my", "location", "is"}}, {"GM", {"good", "morning"}}, {"GA", {"good", "afternoon"}},
        {"GE", {"good", "evening"}}, {"GN", {"good", "night"}}, {"GD", {"good", "day"}},
        {"73", {"best", "regards"}}, {"88", {"love", "and", "kisses"}}, {"K", {"over"}}, {"KN", {"over"}},
        {"SK", {"end", "of", "contact"}}, {"AR", {"end", "of", "message"}}, {"R", {"roger", "received"}},
        {"RR", {"roger"}}, {"OM", {"old", "man"}}, {"DR", {"dear"}}, {"HW", {"how", "copy"}},
        {"CQ", {"calling", "any", "station"}}, {"OP", {"operator"}}, {"WX", {"weather"}}, {"ANT", {"antenna"}},
        {"HR", {"here"}}, {"ES", {"and"}}, {"AGN", {"again"}}, {"FB", {"fine", "business"}},
        {"CUL", {"see", "you", "later"}}, {"NW", {"now"}}, {"WID", {"with"}}, {"VY", {"very"}},
        {"BT", {"break"}}, {"BTU", {"back", "to", "you"}}, {"QRZ", {"who", "is", "calling"}}, {"QSL", {"acknowledge", "confirmed"}},
        {"SRI", {"sorry"}}, {"GL", {"good", "luck"}}, {"CPY", {"copy"}}, {"SIG", {"signal"}},
        {"PWR", {"power"}}, {"BK", {"back", "to", "you", "break"}}};
    return e;
}

// Raw-text tokens: letters, digits and '/' kept together, upper case.
std::set<std::string> raw_tokens(const std::string& raw) {
    std::set<std::string> out;
    std::string cur;
    for (unsigned char c : raw) {
        if (std::isalnum(c) || c == '/') {
            cur.push_back(char(std::toupper(c)));
        } else if (!cur.empty()) {
            out.insert(cur);
            cur.clear();
        }
    }
    if (!cur.empty()) out.insert(cur);
    return out;
}

std::string strip_label(const std::string& line) {
    size_t i = line.find_first_not_of(" \t");
    if (i == std::string::npos) return "";
    std::string t = line.substr(i);
    for (const char* label : {"CLEAN:", "ENGLISH:"}) {
        size_t n = std::char_traits<char>::length(label);
        if (t.size() >= n) {
            bool same = true;
            for (size_t j = 0; j < n; ++j)
                if (std::toupper((unsigned char)t[j]) != label[j]) same = false;
            if (same) return t.substr(n);
        }
    }
    return t;
}

std::vector<std::string> unsupported_words(const std::string& raw, const std::string& model_out) {
    std::set<std::string> allowed = plain_words();
    for (auto& w : split_words(raw)) allowed.insert(w);
    for (auto& t : raw_tokens(raw)) {
        auto it = expansions().find(t);
        if (it != expansions().end()) allowed.insert(it->second.begin(), it->second.end());
    }
    std::vector<std::string> bad;
    std::istringstream lines(model_out);
    std::string line;
    while (std::getline(lines, line)) {
        for (auto& w : split_words(strip_label(line))) {
            if (allowed.count(w)) continue;
            if (std::find(bad.begin(), bad.end(), w) == bad.end()) bad.push_back(w);
        }
    }
    return bad;
}

std::string add_output_check(const std::string& raw, const std::string& model_out) {
    auto bad = unsupported_words(raw, model_out);
    if (bad.empty()) return model_out;
    std::string note = "\nCHECK: not in the raw text:";
    for (size_t i = 0; i < bad.size(); ++i) note += (i ? ", " : " ") + bad[i];
    return model_out + note;
}

// Builds the displayed model column:
//   CLEAN: the model CLEAN line, only if it is the raw text with spacing
//          changes at most; otherwise the raw text.
//   ENGLISH: the fixed table expansion of the raw text.
// If the unsupported-word check still finds anything in that text, the CLEAN
// line falls back to the raw text as well. The raw text itself is never changed.
std::string display_text(const std::string& raw, const std::string& model_out) {
    std::string clean = collapse_spaces(model_clean_line(model_out));
    auto key = [](std::string s) {
        std::string o;
        for (unsigned char c : s)
            if (!std::isspace(c)) o.push_back(char(std::toupper(c)));
        return o;
    };
    if (clean.empty() || key(clean) != key(raw)) clean = collapse_spaces(raw);
    std::string text = "CLEAN: " + clean + "\nENGLISH: " + expand_cw(raw);
    if (!unsupported_words(raw, text).empty()) {
        text = "CLEAN: " + collapse_spaces(raw) + "\nENGLISH: " + expand_cw(raw);
    }
    return text;
}

LlmResult LlmWorker::process(const std::string& raw_text) {
    LlmResult r;
#ifndef DCW_WITH_LLAMA
    (void)raw_text;
    r.status = "unavailable";
    return r;
#else
    if (!available() && !load()) {
        r.status = "unavailable";
        return r;
    }
    Impl& m = *impl_;
    auto t0 = std::chrono::steady_clock::now();
    std::string raw = raw_text.substr(0, 600);
    std::string prompt = std::string("<|im_start|>system\n") + kSystem + "<|im_end|>\n" + kShots +
                         "<|im_start|>user\n" + raw + "<|im_end|>\n<|im_start|>assistant\n";
    auto toks = tokenize(m.vocab, prompt, false);
    uint32_t n_ctx = llama_n_ctx(m.ctx);
    if (toks.empty() || toks.size() + 8 >= n_ctx) {
        r.status = "error";
        r.text = "input too long";
        return r;
    }
    llama_memory_clear(llama_get_memory(m.ctx), true);
    llama_sampler* smpl = llama_sampler_chain_init(llama_sampler_chain_default_params());
    llama_sampler_chain_add(smpl, llama_sampler_init_greedy());
    llama_batch_ext* batch = llama_batch_ext_init(m.ctx);

    std::string out;
    bool ok = true;
    // Process the prompt in chunks of n_batch.
    int32_t n_batch = int32_t(std::max<uint32_t>(1, llama_n_batch(m.ctx)));
    llama_pos pos = 0;
    for (size_t i = 0; i < toks.size(); i += size_t(n_batch)) {
        int32_t n = int32_t(std::min<size_t>(size_t(n_batch), toks.size() - i));
        batch_set_tokens(batch, toks.data() + i, n, pos);
        if (llama_process(m.ctx, LLAMA_PROCESS_TYPE_DECODE, batch)) { ok = false; break; }
        pos += n;
    }
    int generated = 0;
    while (ok && generated < m.opt.max_tokens && pos < llama_pos(n_ctx) - 1) {
        llama_token id = llama_sampler_sample(smpl, m.ctx, -1);
        if (llama_vocab_is_eog(m.vocab, id)) break;
        char buf[256];
        int n = llama_token_to_piece(m.vocab, id, buf, sizeof buf, 0, true);
        if (n > 0) out.append(buf, size_t(n));
        if (out.find("<|im_end|>") != std::string::npos) break;
        batch_set_tokens(batch, &id, 1, pos);
        if (llama_process(m.ctx, LLAMA_PROCESS_TYPE_DECODE, batch)) { ok = false; break; }
        ++pos;
        ++generated;
    }
    llama_batch_ext_free(batch);
    llama_sampler_free(smpl);

    auto e = out.find("<|im_end|>");
    if (e != std::string::npos) out.erase(e);
    // Trim whitespace.
    while (!out.empty() && (out.back() == '\n' || out.back() == ' ')) out.pop_back();
    size_t b = out.find_first_not_of(" \n");
    if (b != std::string::npos) out.erase(0, b);
    r.seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    if (!ok) {
        r.status = "error";
        r.text = "model evaluation failed";
    } else if (out.empty()) {
        r.status = "error";
        r.text = "empty model output";
    } else {
        r.status = "done";
        r.text = display_text(raw, out);
    }
    return r;
#endif
}

void LlmWorker::start(DoneFn done) {
    Impl& m = *impl_;
    m.done = std::move(done);
    m.stop = false;
    m.th = std::thread([this] {
        Impl& m = *impl_;
        load();
        for (;;) {
            std::pair<int64_t, std::string> job;
            {
                std::unique_lock<std::mutex> lk(m.mu);
                m.cv.wait(lk, [&] { return m.stop || !m.queue.empty(); });
                if (m.stop && m.queue.empty()) return;
                job = m.queue.front();
                m.queue.pop_front();
            }
            LlmResult r;
            if (!available()) {
                r.status = "unavailable";
            } else {
                r = process(job.second);
            }
            if (m.done) m.done(job.first, r);
        }
    });
}

void LlmWorker::stop() {
    Impl& m = *impl_;
    {
        std::lock_guard<std::mutex> lk(m.mu);
        m.stop = true;
    }
    m.cv.notify_all();
    if (m.th.joinable()) m.th.join();
}

void LlmWorker::submit(int64_t burst_id, const std::string& raw_text) {
    Impl& m = *impl_;
    {
        std::lock_guard<std::mutex> lk(m.mu);
        m.queue.push_back({burst_id, raw_text});
    }
    m.cv.notify_one();
}

}  // namespace dcw
