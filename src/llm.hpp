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

#pragma once
// In-process llama.cpp worker for cleanup/translation of completed bursts.
//
// The DSP decoder does all decoding. The model only sees the raw text of a
// burst after it has finished, and its output is kept separately from the raw
// text. If llama.cpp was not built in, or no model file is present or it
// fails to load, the worker reports "unavailable" and the app keeps running
// with raw CW only.
#include <functional>
#include <memory>
#include <string>

namespace dcw {

struct LlmResult {
    std::string status;   ///< done | unavailable | error
    std::string text;     ///< model output
    double seconds = 0;
};

struct LlmOptions {
    std::string model_path;   ///< GGUF file; empty = look in default locations
    int threads = 0;          ///< 0 = auto
    int max_tokens = 200;
    int context = 2048;
};

class LlmWorker {
public:
    /// Called from the worker thread when a job finishes.
    using DoneFn = std::function<void(int64_t burst_id, const LlmResult& r)>;

    explicit LlmWorker(const LlmOptions& opt);
    ~LlmWorker();

    /// Load the model (blocking). Returns true if the model is ready.
    bool load();

    /// Start the background thread (loads the model there if not loaded).
    void start(DoneFn done);
    void stop();

    /// Queue a completed burst for cleanup/translation.
    void submit(int64_t burst_id, const std::string& raw_text);

    bool available() const;
    /// Human readable status, e.g. "ready: qwen2.5-0.5b-instruct-q4_k_m.gguf"
    /// or "unavailable: model file not found".
    std::string status() const;
    std::string model_name() const;

    /// Run one request synchronously (used by tests). Loads if needed.
    LlmResult process(const std::string& raw_text);

    /// True if this build includes llama.cpp.
    static bool compiled_in();

    /// Resolve the model path: explicit path, $DCW_MODEL, ./models/*.gguf,
    /// a models directory next to the program or in an AppImage,
    /// ~/.local/share/doomsdaycw/models/*.gguf, /usr/local/share/doomsdaycw/models,
    /// /usr/share/doomsdaycw/models. Empty if none found.
    static std::string find_model(const std::string& explicit_path);

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

}  // namespace dcw
