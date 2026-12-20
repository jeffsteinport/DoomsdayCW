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

#include "cat.hpp"

#include <algorithm>
#include <cctype>
#include <cstdarg>
#include <cmath>
#include <cstring>

#ifdef DCW_WITH_HAMLIB
#include <hamlib/rig.h>
#endif

namespace dcw {

#ifdef DCW_WITH_HAMLIB

struct CatRig::Impl {
    RIG* rig = nullptr;
    bool open = false;
    std::string name;
};

namespace {
int quiet_debug(enum rig_debug_level_e, rig_ptr_t, const char*, va_list) { return 0; }

std::string herr(int rc) {
    const char* s = rigerror2(rc);  // rigerror() would include Hamlib's debug log
    std::string e = s ? std::string(s) : ("Hamlib error " + std::to_string(rc));
    while (!e.empty() && (e.back() == '\n' || e.back() == ' ')) e.pop_back();
    return e;
}
CatResult fail(const std::string& e) { return {false, e}; }
CatResult ok() { return {true, {}}; }

std::string norm(std::string s) {
    std::string o;
    for (unsigned char c : s)
        if (std::isalnum(c)) o.push_back(char(std::tolower(c)));
    return o;
}

struct ModelRow { int model; std::string mfg; std::string name; };
std::vector<ModelRow> g_models;
int collect_model(const struct rig_caps* caps, rig_ptr_t) {
    g_models.push_back({int(caps->rig_model), caps->mfg_name ? caps->mfg_name : "",
                        caps->model_name ? caps->model_name : ""});
    return 1;
}
void load_models() {
    if (!g_models.empty()) return;
    rig_set_debug_level(RIG_DEBUG_NONE);
    rig_load_all_backends();
    rig_list_foreach(collect_model, nullptr);
    std::sort(g_models.begin(), g_models.end(), [](const ModelRow& a, const ModelRow& b) { return a.model < b.model; });
}
}  // namespace

bool CatRig::compiled_in() { return true; }

CatRig::CatRig() : impl_(new Impl) {}
CatRig::~CatRig() {
    close();
    delete impl_;
}

bool CatRig::open(const CatOptions& opt, std::string& err) {
    close();
    rig_set_debug_level(RIG_DEBUG_NONE);
    // Keep Hamlib's own diagnostic messages out of error strings.
    rig_set_debug_callback(quiet_debug, nullptr);
    impl_->rig = rig_init(opt.model);
    if (!impl_->rig) {
        err = "Hamlib does not know rig model " + std::to_string(opt.model);
        return false;
    }
    if (!opt.device.empty()) {
        std::strncpy(impl_->rig->state.rigport.pathname, opt.device.c_str(), HAMLIB_FILPATHLEN - 1);
        impl_->rig->state.rigport.pathname[HAMLIB_FILPATHLEN - 1] = '\0';
    }
    if (opt.baud > 0) {
        auto tok = rig_token_lookup(impl_->rig, "serial_speed");
        if (tok != 0) rig_set_conf(impl_->rig, tok, std::to_string(opt.baud).c_str());
    }
    // Hamlib's dummy rig in some releases leaves CAT PTT disabled. The
    // simulated tests need PTT, and a real radio keeps its own PTT setting.
    if (opt.model == 1) {
        auto tok = rig_token_lookup(impl_->rig, "ptt_type");
        if (tok != 0) rig_set_conf(impl_->rig, tok, "RIG");
    }
    if (opt.short_wait) {
        impl_->rig->state.rigport.timeout = 400;
        impl_->rig->state.rigport.retry = 0;
    }
    int rc = rig_open(impl_->rig);
    if (rc != RIG_OK) {
        err = "cannot open rig: " + herr(rc);
        rig_cleanup(impl_->rig);
        impl_->rig = nullptr;
        return false;
    }
    impl_->open = true;
    const char* mfg = rig_get_caps_cptr(opt.model, RIG_CAPS_MFG_NAME_CPTR);
    const char* mdl = rig_get_caps_cptr(opt.model, RIG_CAPS_MODEL_NAME_CPTR);
    impl_->name = std::string(mfg ? mfg : "") + " " + (mdl ? mdl : "");
    return true;
}

void CatRig::close() {
    if (impl_->rig) {
        if (impl_->open) rig_close(impl_->rig);
        rig_cleanup(impl_->rig);
        impl_->rig = nullptr;
    }
    impl_->open = false;
}

bool CatRig::is_open() const { return impl_->open; }
std::string CatRig::model_name() const { return impl_->name; }

std::string CatRig::get_info() {
    if (!impl_->open) return {};
    const char* i = rig_get_info(impl_->rig);
    return i ? std::string(i) : std::string();
}

std::pair<int, int> CatRig::set_reply_wait(int timeout_ms, int retry) {
    std::pair<int, int> prev{0, 0};
    if (!impl_->rig) return prev;
    prev = {impl_->rig->state.rigport.timeout, impl_->rig->state.rigport.retry};
    impl_->rig->state.rigport.timeout = timeout_ms;
    impl_->rig->state.rigport.retry = retry;
    return prev;
}

CatResult CatRig::get_freq(double& hz) {
    if (!impl_->open) return fail("rig not open");
    freq_t f = 0;
    int rc = rig_get_freq(impl_->rig, RIG_VFO_CURR, &f);
    if (rc != RIG_OK) return fail("get frequency: " + herr(rc));
    hz = f;
    return ok();
}

CatResult CatRig::set_freq(double hz) {
    if (!impl_->open) return fail("rig not open");
    if (!(hz > 0)) return fail("frequency must be positive");
    int rc = rig_set_freq(impl_->rig, RIG_VFO_CURR, hz);
    if (rc != RIG_OK) return fail("set frequency: " + herr(rc));
    return ok();
}

CatResult CatRig::get_mode(std::string& mode, long& passband_hz) {
    if (!impl_->open) return fail("rig not open");
    rmode_t m = RIG_MODE_NONE;
    pbwidth_t pb = 0;
    int rc = rig_get_mode(impl_->rig, RIG_VFO_CURR, &m, &pb);
    if (rc != RIG_OK) return fail("get mode: " + herr(rc));
    const char* s = rig_strrmode(m);
    mode = s ? s : "";
    passband_hz = long(pb);
    return ok();
}

CatResult CatRig::set_mode(const std::string& mode, long passband_hz) {
    if (!impl_->open) return fail("rig not open");
    std::string up = mode;
    for (auto& c : up) c = char(std::toupper((unsigned char)c));
    rmode_t m = rig_parse_mode(up.c_str());
    if (m == RIG_MODE_NONE) return fail("unknown mode: " + mode);
    pbwidth_t pb = passband_hz > 0 ? pbwidth_t(passband_hz) : RIG_PASSBAND_NORMAL;
    int rc = rig_set_mode(impl_->rig, RIG_VFO_CURR, m, pb);
    if (rc != RIG_OK) return fail("set mode: " + herr(rc));
    return ok();
}

CatResult CatRig::get_ptt(bool& on) {
    if (!impl_->open) return fail("rig not open");
    ptt_t p = RIG_PTT_OFF;
    int rc = rig_get_ptt(impl_->rig, RIG_VFO_CURR, &p);
    if (rc != RIG_OK) return fail("get PTT: " + herr(rc));
    on = p != RIG_PTT_OFF;
    return ok();
}

CatResult CatRig::set_ptt(bool on, const TxGate& gate) {
    if (on && !gate.allowed()) return fail(gate.refusal("PTT on"));
    if (!impl_->open) return fail("rig not open");
    int rc = rig_set_ptt(impl_->rig, RIG_VFO_CURR, on ? RIG_PTT_ON : RIG_PTT_OFF);
    if (rc != RIG_OK) return fail(std::string("set PTT ") + (on ? "on: " : "off: ") + herr(rc));
    return ok();
}

int cat_model_from_string(const std::string& s) {
    if (!s.empty() && std::all_of(s.begin(), s.end(), [](unsigned char c) { return std::isdigit(c); }))
        return std::atoi(s.c_str());
    load_models();
    std::string want = norm(s);
    if (want == "ftdx10") want = "ftdx10";
    for (const auto& m : g_models)
        if (norm(m.name) == want) return m.model;
    return -1;
}

std::vector<std::string> cat_model_list() {
    load_models();
    std::vector<std::string> out;
    for (const auto& m : g_models)
        out.push_back(std::to_string(m.model) + "\t" + m.mfg + "\t" + m.name);
    return out;
}


namespace {
struct Ctl { const char* name; bool func; setting_t setting; bool is_float; };
const Ctl kCtl[] = {
    {"AF", false, RIG_LEVEL_AF, true}, {"RF", false, RIG_LEVEL_RF, true},
    {"CWPITCH", false, RIG_LEVEL_CWPITCH, false}, {"IF", false, RIG_LEVEL_IF, false},
    {"AGC", false, RIG_LEVEL_AGC, false},
    {"NB", true, RIG_FUNC_NB, false}, {"NR", true, RIG_FUNC_NR, false}, {"ANF", true, RIG_FUNC_ANF, false},
};
const Ctl* find_ctl(const std::string& n) {
    std::string up = n;
    for (auto& c : up) c = char(std::toupper((unsigned char)c));
    for (const auto& c : kCtl) if (up == c.name) return &c;
    return nullptr;
}
}  // namespace

CatResult CatRig::get_control(const std::string& name, double& value) {
    if (!impl_->open) return fail("rig not open");
    const Ctl* c = find_ctl(name);
    if (!c) return fail("unknown control " + name);
    if (c->func) {
        if (!rig_has_get_func(impl_->rig, c->setting)) return fail(name + " cannot be read on this radio");
        int st = 0;
        int rc = rig_get_func(impl_->rig, RIG_VFO_CURR, c->setting, &st);
        if (rc != RIG_OK) return fail(std::string("get ") + name + ": " + herr(rc));
        value = st ? 1 : 0;
        return ok();
    }
    if (!rig_has_get_level(impl_->rig, c->setting)) return fail(name + " cannot be read on this radio");
    value_t v{};
    int rc = rig_get_level(impl_->rig, RIG_VFO_CURR, c->setting, &v);
    if (rc != RIG_OK) return fail(std::string("get ") + name + ": " + herr(rc));
    value = c->is_float ? v.f : v.i;
    return ok();
}

CatResult CatRig::set_control(const std::string& name, double value) {
    if (!impl_->open) return fail("rig not open");
    const Ctl* c = find_ctl(name);
    if (!c) return fail("unknown control " + name);
    if (c->func) {
        if (!rig_has_set_func(impl_->rig, c->setting)) return fail(name + " cannot be set on this radio");
        int rc = rig_set_func(impl_->rig, RIG_VFO_CURR, c->setting, value != 0 ? 1 : 0);
        if (rc != RIG_OK) return fail(std::string("set ") + name + ": " + herr(rc));
        return ok();
    }
    if (!rig_has_set_level(impl_->rig, c->setting)) return fail(name + " cannot be set on this radio");
    value_t v{};
    if (c->is_float) v.f = float(std::clamp(value, 0.0, 1.0));
    else v.i = int(std::lround(value));
    int rc = rig_set_level(impl_->rig, RIG_VFO_CURR, c->setting, v);
    if (rc != RIG_OK) return fail(std::string("set ") + name + ": " + herr(rc));
    return ok();
}

std::vector<std::string> CatRig::supported_controls() {
    std::vector<std::string> out;
    if (!impl_->open) return out;
    for (const auto& c : kCtl) {
        bool has = c.func ? (rig_has_get_func(impl_->rig, c.setting) || rig_has_set_func(impl_->rig, c.setting))
                          : (rig_has_get_level(impl_->rig, c.setting) || rig_has_set_level(impl_->rig, c.setting));
        if (has) out.push_back(c.name);
    }
    return out;
}

std::vector<CatModelInfo> cat_models() {
    load_models();
    std::vector<CatModelInfo> out;
    for (const auto& m : g_models) out.push_back({m.model, m.mfg, m.name});
    return out;
}

#else  // built without Hamlib

struct CatRig::Impl {};
bool CatRig::compiled_in() { return false; }
CatRig::CatRig() : impl_(nullptr) {}
CatRig::~CatRig() = default;
bool CatRig::open(const CatOptions&, std::string& err) {
    err = "built without Hamlib";
    return false;
}
void CatRig::close() {}
bool CatRig::is_open() const { return false; }
std::string CatRig::model_name() const { return {}; }
static CatResult no_hamlib() { return {false, "built without Hamlib"}; }
std::pair<int, int> CatRig::set_reply_wait(int, int) { return {0, 0}; }
std::string CatRig::get_info() { return {}; }

CatResult CatRig::get_freq(double&) { return no_hamlib(); }
CatResult CatRig::set_freq(double) { return no_hamlib(); }
CatResult CatRig::get_mode(std::string&, long&) { return no_hamlib(); }
CatResult CatRig::set_mode(const std::string&, long) { return no_hamlib(); }
CatResult CatRig::get_ptt(bool&) { return no_hamlib(); }
CatResult CatRig::set_ptt(bool, const TxGate&) { return no_hamlib(); }
int cat_model_from_string(const std::string&) { return -1; }
std::vector<std::string> cat_model_list() { return {}; }

CatResult CatRig::get_control(const std::string&, double&) { return no_hamlib(); }
CatResult CatRig::set_control(const std::string&, double) { return no_hamlib(); }
std::vector<std::string> CatRig::supported_controls() { return {}; }
std::vector<CatModelInfo> cat_models() { return {}; }

#endif



}  // namespace dcw
