#include "data.hpp"

#include <cmath>
#include <initializer_list>
#include <utility>

#include "swofty/json.hpp"

namespace sw {

namespace json = swofty::json;

namespace {

constexpr const char *kRowNames[row_count] = {"status", "strat", "brake", "energy", "ecu", "cooling", "aero", "ask"};
constexpr int kRowValues[row_count] = {1, 8, 4, 4, 4, 4, 4, 1}; // the manifest's hud.mfd_rows
constexpr size_t kMaxValue = 16;                                  // an MFD value (set_text) and a fault's name
constexpr size_t kMaxMessage = 60; // what the engineer says at once: short, the game's radio can cut it
constexpr int kMaxTitle = 18, kMaxTag = 10, kMaxBrief = 34; // what fits the screen's card and pill

struct SysName {
    Sys sys;
    const char *name;
};
constexpr SysName kSys[] = {
    {Sys::engine, "engine"},       {Sys::brakes, "brakes"},
    {Sys::hydraulics, "hydraulics"}, {Sys::fuel, "fuel"},
    {Sys::sensors, "sensors"},     {Sys::kers, "kers"},
    {Sys::ers, "ers"},             {Sys::mguh, "mguh"},
    {Sys::bbw, "bbw"},             {Sys::drs, "drs"},
    {Sys::front_flap, "front_flap"}, {Sys::fduct, "fduct"},
    {Sys::active_aero, "active_aero"}, {Sys::refuel, "refuel"},
    {Sys::flow_sensor, "flow_sensor"},
};

size_t utf8_len(std::string_view s)
{
    size_t n = 0;
    for (unsigned char c : s)
        if ((c & 0xC0) != 0x80) n++;
    return n;
}

// Collects the first problem of the item being read; every reader returns false once there is one.
struct Ctx {
    std::string problem;
    bool fail(std::string p)
    {
        if (problem.empty()) problem = std::move(p);
        return false;
    }
};

std::string q(std::string_view s) { return "\"" + std::string(s) + "\""; }

bool known_keys(const json::Value &obj, std::initializer_list<std::string_view> keys, Ctx &c)
{
    const json::Object *o = obj.if_object();
    if (!o) return c.fail("not an object");
    for (const auto &[k, v] : *o) {
        if (!k.empty() && k[0] == '_') continue; // a comment
        bool known = false;
        for (std::string_view want : keys)
            if (k == want) known = true;
        if (!known) return c.fail("unknown key " + q(k));
    }
    return true;
}

bool get_text(const json::Value &obj, const char *key, size_t max_len, bool required, std::string &out, Ctx &c)
{
    const json::Value *v = obj.find(key);
    if (!v) return required ? c.fail(std::string("missing ") + key) : true;
    if (!v->is_string()) return c.fail(std::string(key) + " is not a string");
    out = std::string(v->as_string());
    if (out.empty()) return c.fail(std::string(key) + " is empty");
    if (utf8_len(out) > max_len)
        return c.fail(std::string(key) + " " + q(out) + " is longer than " + std::to_string(max_len) + " characters");
    return true;
}

bool get_number(const json::Value &obj, const char *key, double lo, double hi, double &out, Ctx &c)
{
    const json::Value *v = obj.find(key);
    if (!v) return c.fail(std::string("missing ") + key);
    if (!v->is_number() || !std::isfinite(v->as_double())) return c.fail(std::string(key) + " is not a number");
    out = v->as_double();
    if (out < lo || out > hi)
        return c.fail(std::string(key) + " " + std::to_string(out) + " is outside " + std::to_string(lo) + ".." +
                      std::to_string(hi));
    return true;
}

bool get_int(const json::Value &obj, const char *key, int lo, int hi, bool required, int &out, Ctx &c)
{
    const json::Value *v = obj.find(key);
    if (!v) return required ? c.fail(std::string("missing ") + key) : true;
    const double d = v->is_number() ? v->as_double() : NAN;
    if (!std::isfinite(d) || d != std::floor(d)) return c.fail(std::string(key) + " is not a whole number");
    if (d < lo || d > hi)
        return c.fail(std::string(key) + " " + std::to_string((long long)d) + " is outside " + std::to_string(lo) +
                      ".." + std::to_string(hi));
    out = static_cast<int>(d);
    return true;
}

bool get_bool(const json::Value &obj, const char *key, bool &out, Ctx &c)
{
    const json::Value *v = obj.find(key);
    if (!v) return true; // optional, false
    if (!v->is_bool()) return c.fail(std::string(key) + " is not true or false");
    out = v->as_bool();
    return true;
}

bool systems_of(const json::Value *v, const char *key, uint32_t &out, Ctx &c)
{
    const json::Array *a = v->if_array();
    if (!a) return c.fail(std::string(key) + " is not a list");
    out = 0;
    for (const json::Value &s : *a) {
        const uint32_t b = s.is_string() ? sys_from_name(s.as_string()) : 0;
        if (!b) return c.fail("unknown system " + (s.is_string() ? q(s.as_string()) : json::dump(s)) + " in " + key);
        out |= b;
    }
    return true;
}

bool get_systems(const json::Value &obj, const char *key, bool required, uint32_t &out, Ctx &c)
{
    const json::Value *v = obj.find(key);
    if (!v) return required ? c.fail(std::string("missing ") + key) : true;
    return systems_of(v, key, out, c);
}

bool get_effects(const json::Value &obj, const char *key, std::vector<EffectSpec> &out, Ctx &c)
{
    const json::Value *v = obj.find(key);
    if (!v) return true; // optional, empty
    const json::Array *a = v->if_array();
    if (!a) return c.fail(std::string(key) + " is not a list");
    for (const json::Value &e : *a) {
        if (!known_keys(e, {"field", "op", "value"}, c)) return false;
        EffectSpec spec;
        if (!get_text(e, "field", 64, true, spec.field, c)) return false;
        if (!allowed_fields().count(spec.field)) return c.fail("field " + q(spec.field) + " is not allowed");
        std::string op;
        if (!get_text(e, "op", 1, true, op, c)) return false;
        if (op != "s" && op != "x") return c.fail("op " + q(op) + " of " + spec.field + " is not \"s\" or \"x\"");
        spec.op = op[0];
        double value = 0;
        if (spec.op == 'x' ? !get_number(e, "value", 0, 10, value, c) : !get_number(e, "value", -1e7, 1e7, value, c))
            return false;
        spec.value = static_cast<float>(value);
        out.push_back(std::move(spec));
    }
    return true;
}

bool parse_era(const json::Value &v, EraData &out, Ctx &c)
{
    if (!known_keys(v, {"era", "systems", "reliability", "rows"}, c)) return false;
    std::string name;
    if (!get_text(v, "era", 32, true, name, c)) return false;
    out.era = sb::era_from_name(name);
    if (out.era == sb::Era::unknown) return c.fail("unknown era " + q(name));
    if (!get_systems(v, "systems", true, out.systems, c)) return false;
    double rel = 0;
    if (!get_number(v, "reliability", 0.05, 5, rel, c)) return false;
    out.reliability = static_cast<float>(rel);
    const json::Value *rows = v.find("rows");
    if (!rows) return c.fail("missing rows");
    const json::Object *ro = rows->if_object();
    if (!ro) return c.fail("rows is not an object");
    for (const auto &[k, val] : *ro) {
        if (!k.empty() && k[0] == '_') continue;
        Row r{};
        if (!row_from_name(k, r)) return c.fail("unknown row " + q(k));
    }
    for (int r = 0; r < row_count; ++r) {
        const json::Value *texts = rows->find(kRowNames[r]);
        if (!texts) return c.fail(std::string("missing row ") + q(kRowNames[r]));
        const json::Array *a = texts->if_array();
        if (!a) return c.fail(std::string("row ") + kRowNames[r] + " is not a list");
        if ((int)a->size() != kRowValues[r])
            return c.fail(std::string("row ") + kRowNames[r] + " has " + std::to_string(a->size()) + " values, the manifest " +
                          std::to_string(kRowValues[r]));
        for (const json::Value &t : *a) {
            if (!t.is_string()) return c.fail(std::string("row ") + kRowNames[r] + " has a value that is not text");
            const std::string text(t.as_string());
            if (text.empty()) return c.fail(std::string("row ") + kRowNames[r] + " has an empty value");
            if (utf8_len(text) > kMaxValue)
                return c.fail(std::string("row ") + kRowNames[r] + " value " + q(text) + " is longer than 16 characters");
            out.rows[r].push_back(text);
        }
    }
    return true;
}

bool parse_stage(const json::Value &v, Stage &out, Ctx &c)
{
    if (!known_keys(v, {"after", "effects", "retire", "message", "short"}, c)) return false;
    if (!get_int(v, "after", 0, 50, true, out.after, c)) return false;
    if (!get_effects(v, "effects", out.effects, c)) return false;
    if (!get_bool(v, "retire", out.retire, c)) return false;
    if (v.find("message") && !get_text(v, "message", kMaxMessage, false, out.message, c)) return false;
    if (!get_text(v, "short", kMaxBrief, true, out.brief, c)) return false;
    return true;
}

bool parse_fault(const json::Value &v, Fault &out, Ctx &c)
{
    if (!known_keys(v, {"id", "name", "title", "tag", "hint_short", "row", "eras", "needs", "weight", "rival_pace", "stages", "warning", "fix_value", "fix_cost",
                        "safe_after", "sequel", "pit_reset", "dsq_if_ignored", "intro", "hints", "fixed_msg", "safe_msg"},
                    c))
        return false;
    if (!get_text(v, "name", kMaxValue, true, out.name, c)) return false;
    if (!get_text(v, "title", kMaxTitle, true, out.title, c)) return false;
    if (!get_text(v, "tag", kMaxTag, true, out.tag, c)) return false;
    if (!get_text(v, "hint_short", kMaxBrief, true, out.hint_short, c)) return false;

    std::string row;
    if (!get_text(v, "row", 16, true, row, c)) return false;
    if (!row_from_name(row, out.row)) return c.fail("unknown row " + q(row));
    if (out.row == Row::status || out.row == Row::ask) return c.fail("row " + q(row) + " cannot hold a fault");

    const json::Value *eras = v.find("eras");
    if (!eras) return c.fail("missing eras");
    const json::Array *ea = eras->if_array();
    if (!ea || ea->empty()) return c.fail("eras is not a list of eras");
    for (const json::Value &e : *ea) {
        const sb::Era era = e.is_string() ? sb::era_from_name(e.as_string()) : sb::Era::unknown;
        if (era == sb::Era::unknown) return c.fail("unknown era " + (e.is_string() ? q(e.as_string()) : json::dump(e)));
        for (sb::Era seen : out.eras)
            if (seen == era) return c.fail(std::string("era ") + sb::era_name(era) + " listed twice");
        out.eras.push_back(era);
    }
    if (!get_systems(v, "needs", false, out.needs, c)) return false;

    double num = 0;
    if (!get_number(v, "weight", 0.001, 100, num, c)) return false;
    out.weight = static_cast<float>(num);
    if (!get_number(v, "rival_pace", 0, 10, num, c)) return false;
    out.rival_pace = static_cast<float>(num);

    const json::Value *stages = v.find("stages");
    if (!stages) return c.fail("missing stages");
    const json::Array *sa = stages->if_array();
    if (!sa) return c.fail("stages is not a list");
    if (sa->empty()) return c.fail("no stages");
    if (sa->size() > 8) return c.fail("more than 8 stages");
    for (size_t i = 0; i < sa->size(); ++i) {
        Stage st;
        Ctx sc;
        if (!parse_stage((*sa)[i], st, sc)) return c.fail("stage " + std::to_string(i + 1) + ": " + sc.problem);
        const bool last = i + 1 == sa->size();
        if (i == 0 && st.after != 0) return c.fail("stage 1 has after " + std::to_string(st.after) + " (must be 0)");
        if (i > 0 && st.after < 1) return c.fail("stage " + std::to_string(i + 1) + " has after 0 (must be 1 or more)");
        if (last && !st.retire) return c.fail("the last stage has no \"retire\": true");
        if (!last && st.retire) return c.fail("stage " + std::to_string(i + 1) + " retires but is not the last");
        out.stages.push_back(std::move(st));
    }

    if (const json::Value *w = v.find("warning")) {
        Warning out_w;
        Ctx wc;
        if (!w->is_object() || !known_keys(*w, {"after", "message", "short"}, wc) || !get_int(*w, "after", 1, 10, true, out_w.after, wc) ||
            !get_text(*w, "message", kMaxMessage, true, out_w.message, wc) || !get_text(*w, "short", kMaxBrief, true, out_w.brief, wc))
            return c.fail("warning: " + (wc.problem.empty() ? "not an object" : wc.problem));
        out.warning = std::move(out_w);
    }
    if (!get_int(v, "fix_value", 1, kRowValues[(int)out.row] - 1, true, out.fix_value, c)) return false;
    if (!get_effects(v, "fix_cost", out.fix_cost, c)) return false;
    if (!get_int(v, "safe_after", 0, 20, true, out.safe_after, c)) return false;
    if (!get_effects(v, "sequel", out.sequel, c)) return false;
    if (!get_bool(v, "pit_reset", out.pit_reset, c)) return false;
    if (!get_bool(v, "dsq_if_ignored", out.dsq_if_ignored, c)) return false;
    if (!get_bool(v, "intro", out.intro, c)) return false;

    const json::Value *hints = v.find("hints");
    if (!hints) return c.fail("missing hints");
    const json::Array *ha = hints->if_array();
    if (!ha || ha->size() != 3) return c.fail("hints is not a list of 3 texts (engineer, hint, blind)");
    for (int i = 0; i < 3; ++i) {
        const json::Value &h = (*ha)[i];
        if (!h.is_string() || h.as_string().empty()) return c.fail("hint " + std::to_string(i + 1) + " is not a text");
        if (utf8_len(h.as_string()) > kMaxMessage)
            return c.fail("hint " + std::to_string(i + 1) + " is longer than " + std::to_string(kMaxMessage) + " characters");
        out.hint[i] = std::string(h.as_string());
    }
    if (!get_text(v, "fixed_msg", kMaxMessage, true, out.fixed_msg, c)) return false;
    if (!get_text(v, "safe_msg", kMaxMessage, true, out.safe_msg, c)) return false;
    return true;
}

bool valid_id(std::string_view id)
{
    if (id.empty() || id.size() > 48) return false;
    for (char ch : id)
        if (!((ch >= 'a' && ch <= 'z') || (ch >= '0' && ch <= '9') || ch == '_')) return false;
    return true;
}

bool valid_team_key(std::string_view k)
{
    if (k.size() < 6 || k[4] != '/') return false;
    for (int i = 0; i < 4; ++i)
        if (k[i] < '0' || k[i] > '9') return false;
    return true;
}

void load_file(const json::Value &root, const std::string &where, Data &d, std::vector<std::string> &errors)
{
    const json::Object *top = root.if_object();
    if (!top) {
        errors.push_back(where + ": the file is not a JSON object");
        return;
    }
    for (const auto &[k, v] : *top)
        if (!(k.empty() || k[0] == '_' || k == "eras" || k == "faults" || k == "team_systems"))
            errors.push_back(where + ": unknown key " + q(k));

    if (const json::Value *eras = root.find("eras")) {
        const json::Array *a = eras->if_array();
        if (!a) errors.push_back(where + ": eras is not a list");
        for (size_t i = 0; a && i < a->size(); ++i) {
            const json::Value &v = (*a)[i];
            const std::string label =
                v["era"].is_string() ? std::string(v["era"].as_string()) : "#" + std::to_string(i + 1);
            Ctx c;
            EraData e;
            if (parse_era(v, e, c) && find_era(d, e.era)) c.fail("era listed twice");
            if (!c.problem.empty()) {
                errors.push_back(where + ": era " + label + ": " + c.problem);
                continue;
            }
            d.eras.push_back(std::move(e));
        }
    }

    if (const json::Value *faults = root.find("faults")) {
        const json::Array *a = faults->if_array();
        if (!a) errors.push_back(where + ": faults is not a list");
        for (size_t i = 0; a && i < a->size(); ++i) {
            const json::Value &v = (*a)[i];
            const std::string label =
                v["id"].is_string() ? std::string(v["id"].as_string()) : "#" + std::to_string(i + 1);
            Ctx c;
            Fault f;
            if (!valid_id(label))
                c.fail("missing or bad id (lowercase letters, digits and _)");
            else
                f.id = label;
            if (c.problem.empty()) parse_fault(v, f, c);
            if (c.problem.empty())
                for (const Fault &seen : d.faults)
                    if (seen.id == f.id) c.fail("id listed twice");
            if (!c.problem.empty()) {
                errors.push_back(where + ": fault " + label + ": " + c.problem);
                continue;
            }
            d.faults.push_back(std::move(f));
        }
    }

    if (const json::Value *teams = root.find("team_systems")) {
        const json::Object *o = teams->if_object();
        if (!o) errors.push_back(where + ": team_systems is not an object");
        for (size_t i = 0; o && i < o->size(); ++i) {
            const auto &[k, v] = o->entry(i);
            if (!k.empty() && k[0] == '_') continue;
            Ctx c;
            uint32_t mask = 0;
            if (!valid_team_key(k))
                c.fail("the key is not \"YYYY/<team>\"");
            else if (!v.is_array() || v.size() == 0)
                c.fail("not a list of systems");
            else
                systems_of(&v, "the list", mask, c);
            if (!c.problem.empty()) {
                errors.push_back(where + ": team_systems " + q(k) + ": " + c.problem);
                continue;
            }
            d.team_systems[k] |= mask;
        }
    }
}

// A fault's fix must be a real value in every era it lists (that has its data).
void check_fixes(Data &d, std::vector<std::string> &errors)
{
    std::vector<Fault> kept;
    for (Fault &f : d.faults) {
        std::string problem;
        for (sb::Era e : f.eras) {
            const EraData *ed = find_era(d, e);
            if (!ed) continue;
            const std::vector<std::string> &texts = ed->rows[(int)f.row];
            if (f.fix_value >= (int)texts.size() || texts[f.fix_value] == "N/A") {
                problem = std::string("the fix (") + kRowNames[(int)f.row] + " value " + std::to_string(f.fix_value) +
                          ") is N/A in " + sb::era_name(e);
                break;
            }
        }
        if (!problem.empty()) {
            errors.push_back("fault " + f.id + ": " + problem);
            continue;
        }
        kept.push_back(std::move(f));
    }
    d.faults = std::move(kept);
}

} // namespace

const std::set<std::string> &allowed_fields()
{
    static const std::set<std::string> fields{
        "engine.power_scale", "ers.max_deploy_power", "engine.limiter_offset_rpm", "ers.harvest_scale",
        "ers.wear_rate_mguk", "brakes.bias",          "brakes.pressure",           "suspension.rear.ride_height_offset",
    };
    return fields;
}

int row_values(Row r)
{
    const int i = static_cast<int>(r);
    return i >= 0 && i < row_count ? kRowValues[i] : 0;
}

const char *row_name(Row r)
{
    const int i = static_cast<int>(r);
    return i >= 0 && i < row_count ? kRowNames[i] : "";
}

const char *row_label(Row r)
{
    static constexpr const char *kLabels[row_count] = {"Status", "Strategy", "Brakes", "Energy",
                                                       "ECU",    "Cooling",  "Aero",   "Ask engineer"};
    const int i = static_cast<int>(r);
    return i >= 0 && i < row_count ? kLabels[i] : "";
}

std::string value_label(std::string_view mfd_text)
{
    static const std::set<std::string_view> keep{"DRS", "KERS", "MAP", "ECU"};
    std::string out;
    for (size_t i = 0; i < mfd_text.size();) {
        size_t end = mfd_text.find(' ', i);
        if (end == std::string_view::npos) end = mfd_text.size();
        const std::string_view word = mfd_text.substr(i, end - i);
        for (size_t k = 0; k < word.size(); ++k) {
            const char ch = word[k];
            const bool capital = keep.count(word) || (i == 0 && k == 0);
            out += !capital && ch >= 'A' && ch <= 'Z' ? char(ch - 'A' + 'a') : ch;
        }
        if (end < mfd_text.size()) out += ' ';
        i = end + 1;
    }
    return out;
}

bool row_from_name(std::string_view name, Row &out)
{
    for (int i = 0; i < row_count; ++i)
        if (name == kRowNames[i]) {
            out = static_cast<Row>(i);
            return true;
        }
    return false;
}

const char *sys_name(Sys s)
{
    for (const SysName &n : kSys)
        if (n.sys == s) return n.name;
    return "";
}

uint32_t sys_from_name(std::string_view name)
{
    for (const SysName &n : kSys)
        if (name == n.name) return bit(n.sys);
    return 0;
}

const EraData *find_era(const Data &d, sb::Era e)
{
    for (const EraData &ed : d.eras)
        if (ed.era == e) return &ed;
    return nullptr;
}

Data load(const std::vector<std::string_view> &json_files, std::vector<std::string> &errors)
{
    try {
        // every file parses first: one broken file and nothing loads
        std::vector<json::Value> roots;
        bool broken = false;
        for (size_t i = 0; i < json_files.size(); ++i) {
            json::Error err;
            json::ParseOptions opt;
            opt.unique_keys = true; // a repeated key in a data file is a mistake
            roots.push_back(json::parse(json_files[i], opt, &err));
            if (!err.ok()) {
                errors.push_back("file " + std::to_string(i + 1) + ": broken JSON at line " + std::to_string(err.line) +
                                 ", column " + std::to_string(err.column) + ": " + err.message);
                broken = true;
            }
        }
        if (broken) return {};
        Data d;
        for (size_t i = 0; i < roots.size(); ++i) load_file(roots[i], "file " + std::to_string(i + 1), d, errors);
        check_fixes(d, errors);
        return d;
    } catch (const std::exception &e) {
        errors.push_back(std::string("data: ") + e.what());
    } catch (...) {
        errors.push_back("data: unexpected error");
    }
    return {};
}

} // namespace sw
