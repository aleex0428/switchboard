// SWITCHBOARD's PC tests (engine, data, era): a tiny check harness. Prints "engine_test: N fallos"; exit code 1 on failures.
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#include <algorithm>
#include <functional>
#include <map>

#include "../src/data.hpp"
#include "../src/engine.hpp"
#include "../src/era.hpp"
#include "swofty/json.hpp"

namespace {
int failures = 0;

void check_impl(bool ok, const char *what)
{
    if (!ok) {
        failures++;
        std::printf("FALLO: %s\n", what);
    }
}
} // namespace

// check(expr): the expression is also the failure message
#define check(...) check_impl((__VA_ARGS__), #__VA_ARGS__)

namespace {
// --- data section helpers ---------------------------------------------------------------------------------------
std::string replaced(std::string s, std::string_view from, std::string_view to)
{
    const size_t at = s.find(from);
    if (at == std::string::npos) {
        std::printf("FALLO: fixture has no \"%.*s\"\n", (int)from.size(), from.data());
        failures++;
        return s;
    }
    return s.replace(at, from.size(), to);
}

bool any_error_has(const std::vector<std::string> &errors, std::string_view what)
{
    for (const std::string &e : errors)
        if (e.find(what) != std::string::npos) return true;
    return false;
}

const std::string kEra =
    R"({"era":"hybrid_2014","systems":["engine","brakes","ers","bbw"],"reliability":1.1,"rows":{)"
    R"("status":["OK"],"strat":["5","6","7","8","1","2","3","4"],"brake":["NORMAL","DEFAULT","BACKUP","COOL"],)"
    R"("energy":["NORMAL","HARVEST ONLY","OFF","RESET"],"ecu":["NORMAL","DEFAULT","BACKUP SENSOR","RESET"],)"
    R"("cooling":["NORMAL","MAX","LIFT & COAST","SHORT SHIFT"],"aero":["N/A","N/A","N/A","N/A"],"ask":["SEND"]}})";

const std::string kFault =
    R"({"id":"bbw_test","name":"BBW FAULT","title":"BBW fault","tag":"BBW","hint_short":"Rear locking: brakes","row":"brake","eras":["hybrid_2014"],"needs":["bbw"],"weight":1,)"
    R"("rival_pace":0.6,"stages":[{"after":0,"effects":[{"field":"brakes.pressure","op":"x","value":0.9}],)"
    R"("message":"m1","short":"s1"},{"after":2,"effects":[{"field":"brakes.bias","op":"s","value":0.5}],"retire":true,)"
    R"("message":"m2","short":"s2"}],"fix_value":1,"fix_cost":[{"field":"brakes.pressure","op":"x","value":0.95}],)"
    R"("safe_after":2,"hints":["BRAKE SYSTEM -> DEFAULT","Rear locking, check the brakes","BRAKE SYSTEM"],)"
    R"("fixed_msg":"fixed","safe_msg":"safe"})";

std::string file_of(const std::string &era, const std::string &fault)
{
    return R"({"_comment":"test","eras":[)" + era + R"(],"faults":[)" + fault + "]}";
}

sw::Data load1(const std::string &text, std::vector<std::string> &errors)
{
    return sw::load({std::string_view(text)}, errors);
}

std::string read_file(const std::filesystem::path &p)
{
    std::ifstream in(p, std::ios::binary);
    std::ostringstream ss;
    ss << in.rdbuf();
    return ss.str();
}

// switchboard\ (the exe is switchboard\native\build\engine_test.exe, wherever it is run from)
std::filesystem::path addon_dir()
{
    wchar_t buf[MAX_PATH * 4] = {};
    GetModuleFileNameW(nullptr, buf, (DWORD)std::size(buf));
    return std::filesystem::path(buf).parent_path().parent_path().parent_path();
}

void data_tests()
{
    using sw::Row;
    using sw::Sys;
    // allowed fields: exactly the eight of phase 0
    {
        const std::set<std::string> want{"engine.power_scale", "ers.max_deploy_power", "engine.limiter_offset_rpm",
                                         "ers.harvest_scale", "ers.wear_rate_mguk", "brakes.bias", "brakes.pressure",
                                         "suspension.rear.ride_height_offset"};
        check(sw::allowed_fields() == want);
    }
    // row helpers follow the manifest
    check(sw::row_values(Row::status) == 1 && sw::row_values(Row::strat) == 8 && sw::row_values(Row::ask) == 1);
    check(sw::row_values(Row::brake) == 4 && sw::row_values(Row::energy) == 4 && sw::row_values(Row::ecu) == 4);
    check(sw::row_values(Row::cooling) == 4 && sw::row_values(Row::aero) == 4);
    {
        Row r{};
        check(sw::row_from_name("cooling", r) && r == Row::cooling);
        check(!sw::row_from_name("gearbox", r));
        check(std::string(sw::row_name(Row::aero)) == "aero");
        check(sw::sys_from_name("mguh") == sw::bit(Sys::mguh) && sw::sys_from_name("turbo") == 0);
        check(std::string(sw::sys_name(Sys::flow_sensor)) == "flow_sensor");
    }

    // a valid file loads, every field read
    {
        std::vector<std::string> errors;
        const sw::Data d = load1(file_of(kEra, kFault), errors);
        check(errors.empty());
        for (const std::string &e : errors) std::printf("  error: %s\n", e.c_str());
        check(d.eras.size() == 1 && d.faults.size() == 1);
        if (d.eras.size() == 1 && d.faults.size() == 1) {
            const sw::EraData &e = d.eras[0];
            check(e.era == sb::Era::hybrid_2014);
            check(e.systems == (sw::bit(Sys::engine) | sw::bit(Sys::brakes) | sw::bit(Sys::ers) | sw::bit(Sys::bbw)));
            check(std::fabs(e.reliability - 1.1f) < 1e-6f);
            check(e.rows[(int)Row::strat].size() == 8 && e.rows[(int)Row::strat][0] == "5");
            check(e.rows[(int)Row::aero][3] == "N/A" && e.rows[(int)Row::ask][0] == "SEND");
            check(sw::find_era(d, sb::Era::hybrid_2014) == &d.eras[0] && !sw::find_era(d, sb::Era::v8_2008));
            const sw::Fault &f = d.faults[0];
            check(f.id == "bbw_test" && f.name == "BBW FAULT" && f.row == Row::brake);
            check(f.eras.size() == 1 && f.eras[0] == sb::Era::hybrid_2014 && f.needs == sw::bit(Sys::bbw));
            check(f.stages.size() == 2 && f.stages[0].after == 0 && f.stages[1].after == 2);
            check(!f.stages[0].retire && f.stages[1].retire && f.stages[1].message == "m2");
            check(f.stages[0].effects.size() == 1 && f.stages[0].effects[0].field == "brakes.pressure");
            check(f.stages[0].effects[0].op == 'x' && std::fabs(f.stages[0].effects[0].value - 0.9f) < 1e-6f);
            check(f.stages[1].effects[0].op == 's');
            check(f.fix_value == 1 && f.fix_cost.size() == 1 && f.safe_after == 2 && f.sequel.empty());
            check(!f.pit_reset && !f.dsq_if_ignored);
            check(f.hint[0] == "BRAKE SYSTEM -> DEFAULT" && f.hint[2] == "BRAKE SYSTEM");
            check(f.fixed_msg == "fixed" && f.safe_msg == "safe");
            check(f.weight == 1.0f && std::fabs(f.rival_pace - 0.6f) < 1e-6f);
        }
    }
    // optional flags and the sequel
    {
        std::vector<std::string> errors;
        std::string fault = replaced(kFault, R"("safe_after":2,)",
                                     R"("safe_after":2,"pit_reset":true,"dsq_if_ignored":true,)"
                                     R"("sequel":[{"field":"ers.max_deploy_power","op":"s","value":0}],)");
        const sw::Data d = load1(file_of(kEra, fault), errors);
        check(errors.empty() && d.faults.size() == 1);
        if (d.faults.size() == 1)
            check(d.faults[0].pit_reset && d.faults[0].dsq_if_ignored && d.faults[0].sequel.size() == 1 &&
                  d.faults[0].sequel[0].field == "ers.max_deploy_power");
    }

    // each broken fault gives an error with its id and stays out; the era still loads
    struct Bad {
        const char *what, *from, *to;
    };
    const Bad bad[] = {
        {"forbidden field", R"("field":"brakes.pressure","op":"x","value":0.9)",
         R"("field":"aero.drag_scale","op":"x","value":0.9)"},
        {"17-char name", R"("name":"BBW FAULT")", R"("name":"BRAKE BY WIRE FLT")"},
        {"unknown row", R"("row":"brake")", R"("row":"gearbox")"},
        {"read-only row", R"("row":"brake")", R"("row":"status")"},
        {"no stages", R"("stages":[{"after":0,"effects":[{"field":"brakes.pressure","op":"x","value":0.9}],)"
                      R"("message":"m1","short":"s1"},{"after":2,"effects":[{"field":"brakes.bias","op":"s","value":0.5}],)"
                      R"("retire":true,"message":"m2","short":"s2"}])",
         R"("stages":[])"},
        {"unknown era", R"("eras":["hybrid_2014"])", R"("eras":["hybrid_2099"])"},
        {"era unknown by name", R"("eras":["hybrid_2014"])", R"("eras":["unknown"])"},
        {"no eras", R"("eras":["hybrid_2014"])", R"("eras":[])"},
        {"bad op", R"("op":"x","value":0.9)", R"("op":"y","value":0.9)"},
        {"unknown system", R"("needs":["bbw"])", R"("needs":["turbo"])"},
        {"last stage without retire", R"("retire":true,)", ""},
        {"retire before the last", R"("short":"s1"})", R"("short":"s1","retire":true})"},
        {"first stage after", R"("after":0)", R"("after":1)"},
        {"later stage after 0", R"("after":2)", R"("after":0)"},
        {"fix value 0 (normal)", R"("fix_value":1)", R"("fix_value":0)"},
        {"fix value past the row", R"("fix_value":1)", R"("fix_value":4)"},
        {"no title", R"("title":"BBW fault",)", ""},
        {"long title", R"("title":"BBW fault",)", R"("title":"A title of 19 chars",)"},
        {"no tag", R"("tag":"BBW",)", ""},
        {"long tag", R"("tag":"BBW",)", R"("tag":"Eleven char",)"},
        {"no short hint", R"("hint_short":"Rear locking: brakes",)", ""},
        {"long short hint", "Rear locking: brakes", "This clue is one letter over the 34"},
        {"no short", R"(,"short":"s1")", ""},
        {"long short", R"("short":"s1")", R"("short":"This text is one letter over the 34")"},
        {"bad warning", R"("weight":1,)", R"("weight":1,"warning":{"after":2,"message":"w"},)"},
        {"warning 0", R"("weight":1,)", R"("weight":1,"warning":{"after":0,"message":"w","short":"w"},)"},
        {"two hints", R"("hints":["BRAKE SYSTEM -> DEFAULT",)", R"("hints":[)"},
        {"unknown key", R"("weight":1,)", R"("weight":1,"colour":"red",)"},
        {"missing fixed_msg", R"("fixed_msg":"fixed",)", ""},
        {"weight 0", R"("weight":1,)", R"("weight":0,)"},
        {"string value", R"("value":0.95)", R"("value":"0.95")"},
    };
    for (const Bad &b : bad) {
        std::vector<std::string> errors;
        const sw::Data d = load1(file_of(kEra, replaced(kFault, b.from, b.to)), errors);
        const bool ok = errors.size() == 1 && any_error_has(errors, "bbw_test") && d.faults.empty() && d.eras.size() == 1;
        if (!ok) {
            std::printf("FALLO: bad fault \"%s\": %zu errors, %zu faults\n", b.what, errors.size(), d.faults.size());
            for (const std::string &e : errors) std::printf("  error: %s\n", e.c_str());
            failures++;
        }
    }
    // a fault whose fix lands on an "N/A" text in one of its eras
    {
        std::vector<std::string> errors;
        std::string fault = replaced(kFault, R"("row":"brake")", R"("row":"aero")");
        const sw::Data d = load1(file_of(kEra, fault), errors);
        check(errors.size() == 1 && any_error_has(errors, "bbw_test") && any_error_has(errors, "N/A") &&
              d.faults.empty());
    }
    // a repeated fault id: the first stays, the second is an error
    {
        std::vector<std::string> errors;
        const sw::Data d = load1(file_of(kEra, kFault + "," + kFault), errors);
        check(errors.size() == 1 && any_error_has(errors, "bbw_test") && d.faults.size() == 1);
    }
    // broken eras: an error naming the era, and it stays out
    {
        const Bad bad_eras[] = {
            {"17-char row value", R"("BACKUP SENSOR")", R"("BACKUP SENSOR XYZ")"},
            {"7 STRAT values", R"("strat":["5","6",)", R"("strat":["6",)"},
            {"missing row", R"("ask":["SEND"])", R"("asks":["SEND"])"},
            {"empty text", R"("OK")", R"("")"},
            {"unknown system", R"("bbw"])", R"("abs"])"},
            {"bad reliability", R"("reliability":1.1)", R"("reliability":-1)"},
        };
        for (const Bad &b : bad_eras) {
            std::vector<std::string> errors;
            const sw::Data d = load1(file_of(replaced(kEra, b.from, b.to), kFault), errors);
            const bool ok = !errors.empty() && any_error_has(errors, "hybrid_2014") && d.eras.empty();
            if (!ok) {
                std::printf("FALLO: bad era \"%s\": %zu errors, %zu eras\n", b.what, errors.size(), d.eras.size());
                for (const std::string &e : errors) std::printf("  error: %s\n", e.c_str());
                failures++;
            }
        }
        std::vector<std::string> errors;
        const sw::Data d = load1(R"({"eras":[)" + kEra + "," + kEra + "]}", errors);
        check(errors.size() == 1 && any_error_has(errors, "hybrid_2014") && d.eras.size() == 1);
    }
    // team systems
    {
        std::vector<std::string> errors;
        const std::string t = R"({"team_systems":{"2009/mclaren":["kers"],"2010/mclaren":["fduct","front_flap"],)"
                              R"("mclaren":["kers"],"2009/brawn":["warp"]}})";
        const sw::Data d = load1(t, errors);
        check(d.team_systems.size() == 2 && d.team_systems.count("2009/mclaren") &&
              d.team_systems.at("2009/mclaren") == sw::bit(Sys::kers));
        check(d.team_systems.count("2010/mclaren") &&
              d.team_systems.at("2010/mclaren") == (sw::bit(Sys::fduct) | sw::bit(Sys::front_flap)));
        check(errors.size() == 2 && any_error_has(errors, "mclaren") && any_error_has(errors, "2009/brawn"));
    }
    // a file that is not an object, or an unknown top-level key
    {
        std::vector<std::string> errors;
        const sw::Data d = load1(R"({"eras":[],"fautls":[]})", errors);
        check(errors.size() == 1 && any_error_has(errors, "fautls"));
        errors.clear();
        load1("[1,2]", errors);
        check(errors.size() == 1);
    }
    // broken JSON: one error, empty Data, no exception (also when another file was fine)
    {
        std::vector<std::string> errors;
        const std::string good = file_of(kEra, kFault), broken = R"({"eras": [ {"era": "v8_2008", )";
        const sw::Data d = sw::load({std::string_view(good), std::string_view(broken)}, errors);
        check(errors.size() == 1 && any_error_has(errors, "file 2"));
        check(d.eras.empty() && d.faults.empty() && d.team_systems.empty());
        errors.clear();
        const sw::Data e = sw::load({std::string_view("")}, errors);
        check(errors.size() == 1 && e.eras.empty());
    }

    // the shipped catalogue: every file under switchboard/data loads with no error
    {
        // every *.json anywhere under data/ (Ruling 5; recursive since Task 6 added data/teams.json)
        const std::filesystem::path dir = addon_dir() / "data";
        std::vector<std::string> texts;
        std::vector<std::string> names;
        if (std::filesystem::is_directory(dir))
            for (const auto &entry : std::filesystem::recursive_directory_iterator(dir))
                if (entry.is_regular_file() && entry.path().extension() == ".json") {
                    texts.push_back(read_file(entry.path()));
                    names.push_back(std::filesystem::relative(entry.path(), dir).generic_string());
                }
        check(names.size() >= 8); // eras, teams + common, v8, kers, hybrid, ground, active
        for (const char *want : {"eras.json", "teams.json", "faults/kers.json", "faults/active.json"})
            if (std::find(names.begin(), names.end(), want) == names.end())
                std::printf("FALLO: data/%s missing\n", want), failures++;
        std::vector<std::string_view> views(texts.begin(), texts.end());
        std::vector<std::string> errors;
        const sw::Data d = sw::load(views, errors);
        check(errors.empty());
        for (const std::string &e : errors) std::printf("  data error: %s\n", e.c_str());
        for (sb::Era e : {sb::Era::v8_2008, sb::Era::kers_2009, sb::Era::v8_2010, sb::Era::kers_drs_2011,
                          sb::Era::hybrid_2014, sb::Era::ground_2022, sb::Era::hybrid_2025, sb::Era::active_2026}) {
            const sw::EraData *ed = sw::find_era(d, e);
            check(ed != nullptr);
            if (!ed) continue;
            int possible = 0;
            for (const sw::Fault &f : d.faults)
                for (sb::Era fe : f.eras)
                    if (fe == e && (f.needs & ed->systems) == f.needs) possible++;
            if (possible < 3) std::printf("FALLO: era %s has %d faults\n", sb::era_name(e), possible), failures++;
        }
        check(d.faults.size() >= 11);
        for (const sw::Fault &f : d.faults) {
            // 3 or 4 stages, the last one retires; every fault can happen in every era it lists
            if (f.stages.size() < 3 || f.stages.size() > 4)
                std::printf("FALLO: %s has %zu stages\n", f.id.c_str(), f.stages.size()), failures++;
            for (sb::Era fe : f.eras)
                if (const sw::EraData *ed = sw::find_era(d, fe); ed && (f.needs & ed->systems) != f.needs)
                    std::printf("FALLO: %s needs a system %s lacks\n", f.id.c_str(), sb::era_name(fe)), failures++;
        }
        // every fault's engineer hint says the fix the MFD shows in each of its eras: "Set <row> to <value>", in words
        // ("Set strat to one" for "MAP 1" and "1"), and "or box" only when the box can reset it
        {
            const char *rows[] = {"", "strat", "the brake system", "energy", "the ECU", "cooling", "aero", ""};
            auto spoken = [](std::string v) {
                if (v.rfind("MAP ", 0) == 0) v = v.substr(4);
                const char *numbers[] = {"one", "two", "three", "four", "five", "six", "seven", "eight"};
                if (v.size() == 1 && v[0] >= '1' && v[0] <= '8') return std::string(numbers[v[0] - '1']);
                if (v.rfind("Z-MODE", 0) == 0) v[1] = ' ';
                for (char &ch : v) ch = char(std::tolower((unsigned char)ch));
                return v;
            };
            for (const sw::Fault &f : d.faults)
                for (sb::Era fe : f.eras) {
                    const sw::EraData *ed = sw::find_era(d, fe);
                    if (!ed) continue;
                    std::string want = "set " + std::string(rows[(int)f.row]) + " to " + spoken(ed->rows[(int)f.row][f.fix_value]), got = f.hint[0];
                    for (std::string *x : {&want, &got})
                        for (char &ch : *x) ch = char(std::tolower((unsigned char)ch));
                    const bool ok = got.rfind(want, 0) == 0 && (got[want.size()] == '.' || got[want.size()] == ',') &&
                                    (got.find("or box") != std::string::npos) == f.pit_reset;
                    if (!ok)
                        std::printf("FALLO: %s hint \"%s\", %s wants \"%s\"\n", f.id.c_str(), f.hint[0].c_str(), sb::era_name(fe), want.c_str()),
                            failures++;
                }
        }
        // no KERS, ERS or MGU-H fault in 2010; no MGU-H, DRS or fuel-flow fault in 2026; no KERS after 2013
        for (const sw::Fault &f : d.faults)
            for (sb::Era fe : f.eras) {
                if (fe == sb::Era::v8_2010)
                    check((f.needs & (sw::bit(Sys::ers) | sw::bit(Sys::kers) | sw::bit(Sys::mguh))) == 0);
                if (fe == sb::Era::active_2026)
                    check((f.needs & (sw::bit(Sys::mguh) | sw::bit(Sys::drs) | sw::bit(Sys::kers))) == 0);
                if (fe >= sb::Era::hybrid_2014) check((f.needs & sw::bit(Sys::kers)) == 0);
            }
        // 2026's MGU-K is ~350 kW (2014-2025: 120 kW): a 2026 fault scales the deploy ("x"), never sets an absolute
        // value other than 0 (which means the same on every car)
        for (const sw::Fault &f : d.faults) {
            if (std::find(f.eras.begin(), f.eras.end(), sb::Era::active_2026) == f.eras.end()) continue;
            std::vector<const sw::EffectSpec *> all;
            for (const sw::Stage &s : f.stages)
                for (const sw::EffectSpec &e : s.effects) all.push_back(&e);
            for (const sw::EffectSpec &e : f.fix_cost) all.push_back(&e);
            for (const sw::EffectSpec &e : f.sequel) all.push_back(&e);
            for (const sw::EffectSpec *e : all)
                if (e->field == "ers.max_deploy_power" && e->op == 's' && e->value != 0)
                    std::printf("FALLO: %s sets ers.max_deploy_power to %g in 2026 (use \"x\")\n", f.id.c_str(),
                                double(e->value)),
                        failures++;
        }
        for (sb::Era e : {sb::Era::v8_2010, sb::Era::active_2026})
            if (const sw::EraData *ed = sw::find_era(d, e))
                check((ed->systems & (sw::bit(Sys::kers) | sw::bit(Sys::mguh))) == 0);
        // never an ERS, MGU-H or BBW fault in 2008
        for (const sw::Fault &f : d.faults)
            for (sb::Era fe : f.eras)
                if (fe == sb::Era::v8_2008)
                    check((f.needs & (sw::bit(Sys::ers) | sw::bit(Sys::kers) | sw::bit(Sys::mguh) |
                                      sw::bit(Sys::bbw) | sw::bit(Sys::flow_sensor))) == 0);
        // the row counts match the manifest's MFD rows
        {
            swofty::json::Error err;
            const swofty::json::Value m = swofty::json::parse(read_file(addon_dir() / "swofty.json"), &err);
            check(err.ok());
            const char *ids[] = {"sw_status", "sw_strat", "sw_brake", "sw_energy",
                                 "sw_ecu",    "sw_cooling", "sw_aero", "sw_ask"};
            const swofty::json::Value &rows = m["hud"]["mfd_rows"];
            check(rows.size() == 8);
            for (int r = 0; r < 8; ++r) {
                bool found = false;
                for (size_t i = 0; i < rows.size(); ++i)
                    if (rows[i]["id"].as_string() == ids[r]) {
                        found = true;
                        if ((int)rows[i]["values"].size() != sw::row_values((Row)r))
                            std::printf("FALLO: %s has %zu values, row_values %d\n", ids[r], rows[i]["values"].size(),
                                        sw::row_values((Row)r)),
                                failures++;
                    }
                if (!found) std::printf("FALLO: manifest lacks %s\n", ids[r]), failures++;
            }
        }
    }
}

// --- engine section ---------------------------------------------------------------------------------------------
using sw::Act;
using sw::Action;
using sw::Engine;
using sw::Kind;

constexpr uint32_t kAllSystems = 0x7fff;
constexpr uint32_t kCommon = sw::bit(sw::Sys::engine) | sw::bit(sw::Sys::brakes) | sw::bit(sw::Sys::hydraulics) |
                             sw::bit(sw::Sys::fuel) | sw::bit(sw::Sys::sensors);

uint64_t test_rng(uint64_t &s)
{
    uint64_t z = (s += 0x9E3779B97F4A7C15ull);
    z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull;
    z = (z ^ (z >> 27)) * 0x94D049BB133111EBull;
    return z ^ (z >> 31);
}

sw::EffectSpec fx(const char *field, char op, float v) { return sw::EffectSpec{field, op, v}; }

// A 4-stage test fault (after 0/2/2/2), fix value 1, cost and safe_after 2; its name is the id in capitals.
sw::Fault tfault(const std::string &id, sw::Row row, uint32_t needs, int stages = 4)
{
    sw::Fault f;
    f.id = id;
    for (char c : id) f.name += (char)std::toupper((unsigned char)c);
    f.title = f.tag = f.name;
    f.row = row;
    f.eras = {sb::Era::hybrid_2014};
    f.needs = needs;
    for (int i = 0; i < stages; ++i) {
        sw::Stage s;
        s.after = i == 0 ? 0 : 2;
        s.effects = {fx("brakes.pressure", 'x', 0.9f - 0.05f * i)};
        if (i == 1) s.effects.push_back(fx("brakes.bias", 'x', 0.95f));
        s.message = id + " stage " + std::to_string(i + 1);
        s.retire = i == stages - 1;
        f.stages.push_back(s);
    }
    f.fix_value = 1;
    f.fix_cost = {fx("engine.power_scale", 'x', 0.98f)};
    f.safe_after = 2;
    f.hint[0] = id + " eng";
    f.hint[1] = id + " hint";
    f.hint[2] = id + " blind";
    f.fixed_msg = id + " fixed";
    f.safe_msg = id + " safe";
    return f;
}

sw::Data tdata(std::vector<sw::Fault> faults, float reliability = 1)
{
    sw::Data d;
    sw::EraData e;
    e.era = sb::Era::hybrid_2014;
    e.systems = kAllSystems;
    e.reliability = reliability;
    d.eras.push_back(e);
    d.faults = std::move(faults);
    return d;
}

// The player is car 0; car 1 is an AI car.
sw::SessionSpec tspec(Kind kind, int laps, uint64_t seed, sw::Settings st = {}, uint32_t systems = kAllSystems,
                      sb::Era era = sb::Era::hybrid_2014)
{
    sw::SessionSpec s;
    s.kind = kind;
    s.laps = laps;
    s.seed = seed;
    s.settings = st;
    s.cars = {sw::CarSpec{0, true, era, systems, "PLY"}, sw::CarSpec{1, false, era, systems, "VER"}};
    return s;
}

// The player (car 0) and n AI cars 1..n with codes "R01".."Rnn".
sw::SessionSpec tgrid(Kind kind, int laps, uint64_t seed, sw::Settings st = {}, int n_ai = 19,
                      sb::Era era = sb::Era::hybrid_2014, uint32_t systems = kAllSystems)
{
    sw::SessionSpec s = tspec(kind, laps, seed, st, systems, era);
    s.cars.resize(1);
    for (int i = 1; i <= n_ai; ++i) {
        char code[8];
        std::snprintf(code, sizeof code, "R%02d", i);
        s.cars.push_back(sw::CarSpec{i, false, era, systems, code});
    }
    return s;
}

// The first seed (1..20000) whose draw passes pred; 0 (and a failure) when none does.
uint64_t seed_where(const sw::Data &d, sw::SessionSpec s, const std::function<bool(const Engine &)> &pred)
{
    for (uint64_t seed = 1; seed <= 20000; ++seed) {
        s.seed = seed;
        Engine e(d, s);
        if (pred(e)) return seed;
    }
    std::printf("FALLO: no seed found\n");
    failures++;
    return 0;
}

int n_planned(const Engine &e, int car = 0)
{
    int n = 0;
    for (const sw::Planned &p : e.planned())
        if (p.car == car) n++;
    return n;
}

// The first planned fault; a dummy one (and a failure) when there is none, so a broken engine fails instead of crashing.
const sw::Planned &plan0(const Engine &e)
{
    static const sw::Planned dummy{0, "", 5, 0, {0, 2, 2, 2}};
    if (e.planned().empty()) {
        std::printf("FALLO: nothing planned\n");
        failures++;
        return dummy;
    }
    return e.planned()[0];
}

const sw::Debrief::Item &item0(const Engine &e)
{
    static const sw::Debrief::Item dummy{"", -2, -2, false, false, -2};
    if (e.debrief().items.empty()) {
        std::printf("FALLO: no debrief item\n");
        failures++;
        return dummy;
    }
    return e.debrief().items[0];
}

const Action *find_act(const std::vector<Action> &a, Act k, const std::string &key = "")
{
    for (const Action &x : a)
        if (x.act == k && (key.empty() || x.key == key)) return &x;
    return nullptr;
}

int count_act(const std::vector<Action> &a, Act k, const std::string &key = "")
{
    int n = 0;
    for (const Action &x : a)
        if (x.act == k && (key.empty() || x.key == key)) n++;
    return n;
}

bool message_is(const std::vector<Action> &a, const std::string &text)
{
    for (const Action &x : a)
        if (x.act == Act::message && x.text == text) return true;
    return false;
}

// Keeps the layers the actions leave on the car, and what went wrong with them.
struct Tracker {
    std::map<std::string, std::vector<sw::EffectSpec>> layers; // "car:key"
    std::vector<Action> all;
    int bad_fields = 0, unknown_removes = 0, retires = 0, ai_actions = 0, ai_retires = 0;
    std::vector<Action> take(std::vector<Action> a)
    {
        for (const Action &x : a) {
            all.push_back(x);
            if (x.car != 0) ai_actions++;
            if (x.car != 0 && x.act == Act::retire) ai_retires++;
            const std::string k = std::to_string(x.car) + ":" + x.key;
            if (x.act == Act::apply) {
                if (!sw::allowed_fields().count(x.effect.field)) bad_fields++;
                layers[k].push_back(x.effect);
            } else if (x.act == Act::remove) {
                if (!layers.erase(k)) unknown_removes++;
            } else if (x.act == Act::retire) {
                retires++;
            }
        }
        return a;
    }
    bool on(const std::string &key, int car = 0) const { return layers.count(std::to_string(car) + ":" + key) > 0; }
};

std::string serial(const std::vector<Action> &all)
{
    std::string s;
    char buf[64];
    for (const Action &x : all) {
        std::snprintf(buf, sizeof buf, "%d|%d|%c|%g|%d|%d|%g|", (int)x.act, x.car, x.effect.op, x.effect.value,
                      (int)x.row, x.tone, x.seconds);
        s += buf + x.key + "|" + x.effect.field + "|" + x.text + "\n";
    }
    return s;
}

// The actions of one car.
std::vector<Action> of_car(const std::vector<Action> &all, int car)
{
    std::vector<Action> out;
    for (const Action &x : all)
        if (x.car == car) out.push_back(x);
    return out;
}

uint64_t fnv(const std::string &s)
{
    uint64_t h = 0xcbf29ce484222325ull;
    for (unsigned char c : s) h = (h ^ c) * 0x100000001b3ull;
    return h;
}

// Drives a whole session with random player inputs (every car of the spec moves); returns the tracker.
Tracker simulate(const sw::Data &d, const sw::SessionSpec &s, uint64_t input_seed)
{
    Tracker t;
    Engine e(d, s);
    uint64_t r = input_seed;
    const int laps = s.laps < 1 ? 10 : s.laps;
    for (int lap = 1; lap <= laps + 1; ++lap)
        for (int sector = 0; sector < 3; ++sector) {
            for (const sw::CarSpec &c : s.cars) t.take(e.progress(c.car, lap, sector));
            const uint64_t x = test_rng(r) % 100;
            if (x < 15) {
                const sw::Row row = (sw::Row)(1 + test_rng(r) % 6);
                t.take(e.row(row, (int)(test_rng(r) % sw::row_values(row))));
            } else if (x < 18) {
                t.take(e.ask());
            } else if (x < 22) {
                t.take(e.pit_served(0));
            }
            (void)e.view();
        }
    t.take(e.finish());
    const sw::Debrief &db = e.debrief();
    if (db.score < 0 || db.score > 100) std::printf("FALLO: score %d\n", db.score), failures++;
    return t;
}

sw::Data real_data()
{
    const std::filesystem::path dir = addon_dir() / "data";
    std::vector<std::string> texts;
    texts.push_back(read_file(dir / "eras.json"));
    if (std::filesystem::is_directory(dir / "faults"))
        for (const auto &entry : std::filesystem::directory_iterator(dir / "faults"))
            if (entry.path().extension() == ".json") texts.push_back(read_file(entry.path()));
    std::vector<std::string_view> views(texts.begin(), texts.end());
    std::vector<std::string> errors;
    sw::Data d = sw::load(views, errors);
    check(errors.empty());
    return d;
}

const sw::Fault *fault_by_id(const sw::Data &d, const std::string &id)
{
    for (const sw::Fault &f : d.faults)
        if (f.id == id) return &f;
    return nullptr;
}

// Plays from lap `from` to lap `to` (sector 0), feeding the tracker; returns the actions of the last lap.
std::vector<Action> laps(Engine &e, Tracker &t, int from, int to)
{
    std::vector<Action> last;
    for (int lap = from; lap <= to; ++lap) last = t.take(e.progress(0, lap, 0));
    return last;
}

// The card's short texts (24 Dec): title, tag and the line under the name, by hint level and stage.
void brief_tests()
{
    using sw::Row;
    check(sw::value_label("HARVEST ONLY") == "Harvest only");
    check(sw::value_label("DRS RESET") == "DRS reset" && sw::value_label("KERS OFF") == "KERS off");
    check(sw::value_label("MAP 1") == "MAP 1" && sw::value_label("5") == "5");
    check(sw::value_label("F-DUCT OFF") == "F-duct off" && sw::value_label("Z-MODE LOCKED") == "Z-mode locked");
    check(sw::value_label("LIFT & COAST") == "Lift & coast");
    check(std::string(sw::row_label(Row::strat)) == "Strategy" && std::string(sw::row_label(Row::brake)) == "Brakes");
    check(std::string(sw::row_label(Row::ecu)) == "ECU" && std::string(sw::row_label(Row::aero)) == "Aero");
    check(std::string(sw::row_label(Row::energy)) == "Energy" && std::string(sw::row_label(Row::cooling)) == "Cooling");

    std::vector<std::string> errors;
    std::vector<std::string> texts{read_file(addon_dir() / "data" / "eras.json"),
                                   read_file(addon_dir() / "data" / "faults" / "hybrid.json")};
    const sw::Data all = sw::load({texts[0], texts[1]}, errors);
    check(errors.empty());
    sw::Data d;
    d.eras = all.eras;
    for (const sw::Fault &f : all.faults)
        if (f.id == "bbw") d.faults.push_back(f);
    check(d.faults.size() == 1);
    if (d.faults.size() != 1) return;
    const sw::Fault &bbw = d.faults[0];
    check(bbw.title == "BBW fault" && bbw.tag == "BBW" && !bbw.hint_short.empty() && !bbw.stages[1].brief.empty());

    // one player with exactly the BBW fault, at the hint level `h`
    auto spec = [&](sw::Hints h, uint64_t seed) {
        sw::SessionSpec s;
        s.kind = sw::Kind::race;
        s.laps = 30;
        s.seed = seed;
        s.settings.hints = h;
        s.settings.frequency = sw::Freq::many;
        sw::CarSpec c;
        c.car = 0;
        c.player = true;
        c.era = sb::Era::hybrid_2014;
        c.systems = sw::find_era(d, c.era)->systems;
        s.cars = {c};
        return s;
    };
    uint64_t seed = 1;
    while (sw::Engine(d, spec(sw::Hints::hint, seed)).planned().empty()) seed++;
    const std::string want[3] = {"Brakes: Default", bbw.hint_short, "Brakes"};
    for (int h = 0; h < 3; ++h) {
        sw::Engine e(d, spec(sw::Hints(h), seed));
        check(e.view().line.empty() && !e.view().last_chance);
        const int start = e.planned()[0].start;
        for (int lap = 1; lap <= start; ++lap) e.progress(0, lap, 0);
        sw::EngineView v = e.view();
        check(v.fault && v.stage == 1 && v.row == Row::brake && v.title == "BBW fault" && v.tag == "BBW");
        check(v.line == want[h]);
        check(!v.last_chance);
        e.progress(0, start + 2, 0); // stage 2
        v = e.view();
        check(v.stage == 2 && !v.last_chance);
        check(v.line == (h == 1 ? bbw.stages[1].brief : want[h]));
        e.progress(0, start + 4, 0); // stage 3 of 4: the last one that can be fixed
        v = e.view();
        check(v.stage == 3 && v.last_chance);
        if (h == 2) { // ASK: one level clearer, the clue
            e.ask();
            check(e.view().line == bbw.hint_short);
        }
        sw::Engine late(d, spec(sw::Hints(h), seed));
        for (int lap = 1; lap <= std::min(30, start + 6); ++lap) late.progress(0, lap, 0);
        if (late.view().no_fix) check(late.view().line == "Too late, live with it" && !late.view().last_chance);
        e.row(Row::brake, 1);
        v = e.view();
        check(!v.fault && v.line == "Keep it there until it is safe" && v.title == "BBW fault" && v.row == Row::brake && !v.last_chance);
        for (int lap = start + 5; lap <= 40 && !e.view().safe; ++lap) e.progress(0, lap, 0);
        check(e.view().safe && e.view().line == "Set brakes back to normal");
        e.row(Row::brake, 0);
        check(e.view().line.empty() && e.view().title.empty());
    }
    // trust moves the level of the card's line too (>= 70: one clearer)
    sw::SessionSpec clear = spec(sw::Hints::hint, seed);
    clear.settings.trust = 90;
    clear.settings.frequency = sw::Freq::many;
    sw::Engine c(d, clear);
    if (!c.planned().empty()) {
        for (int lap = 1; lap <= c.planned()[0].start; ++lap) c.progress(0, lap, 0);
        check(c.view().line == "Brakes: Default");
    }
}

// The quick fix's options (24 Dec): which, in what order, and when there are none.
void quick_tests()
{
    using sw::QuickOption;
    using sw::Row;
    const sw::Data d = [] {
        std::vector<std::string> texts, errors;
        texts.push_back(read_file(addon_dir() / "data" / "eras.json"));
        for (const auto &e : std::filesystem::directory_iterator(addon_dir() / "data" / "faults")) texts.push_back(read_file(e.path()));
        return sw::load(std::vector<std::string_view>(texts.begin(), texts.end()), errors);
    }();
    auto spec = [&](sb::Era era, uint64_t seed, sw::Hints h) {
        sw::SessionSpec s;
        s.kind = sw::Kind::race;
        s.laps = 30;
        s.seed = seed;
        s.settings.hints = h;
        s.settings.frequency = sw::Freq::many;
        sw::CarSpec c;
        c.car = 0;
        c.player = true;
        c.era = era;
        c.systems = era == sb::Era::unknown ? 0 : sw::find_era(d, era)->systems;
        s.cars = {c};
        return s;
    };
    auto rows_of = [&](sb::Era e) { return sw::find_era(d, e == sb::Era::unknown ? sb::Era::v8_2008 : e); };
    auto fault_of = [&](const std::string &name) -> const sw::Fault * {
        for (const sw::Fault &f : d.faults)
            if (f.name == name) return &f;
        return nullptr;
    };
    int seen = 0, order[3] = {};
    for (sb::Era era : {sb::Era::v8_2008, sb::Era::kers_2009, sb::Era::v8_2010, sb::Era::kers_drs_2011, sb::Era::hybrid_2014,
                        sb::Era::ground_2022, sb::Era::hybrid_2025, sb::Era::active_2026, sb::Era::unknown})
        for (uint64_t seed = 1; seed <= 60; ++seed)
            for (sw::Hints h : {sw::Hints::hint, sw::Hints::blind, sw::Hints::engineer}) {
                Engine e(d, spec(era, seed, h));
                check(e.quick_options().empty()); // no fault: the button does nothing
                int lap = 1;
                while (lap <= 30 && !e.view().fault) e.progress(0, lap++, 0);
                if (!e.view().fault || e.view().no_fix) continue;
                const sw::Fault *f = nullptr;
                for (const sw::Fault &x : d.faults) // MGU-K TEMP is in two eras' files
                    if (x.name == e.view().name && (era == sb::Era::unknown || std::count(x.eras.begin(), x.eras.end(), era))) f = &x;
                check(f && fault_of(e.view().name));
                if (!f) continue;
                const std::vector<QuickOption> o = e.quick_options();
                const auto &texts = rows_of(era)->rows;
                int good = 0, same = 0, other = 0;
                for (size_t i = 0; i < o.size(); ++i) {
                    check(!o[i].used && o[i].value > 0 && o[i].value < sw::row_values(o[i].row));
                    const std::string &text = texts[(int)o[i].row][o[i].value];
                    check(text != "N/A" && o[i].right == sw::value_label(text) && o[i].left == sw::row_label(o[i].row));
                    if (o[i].row != f->row) other++;
                    else if (o[i].value == f->fix_value) good++, order[i] += h == sw::Hints::hint;
                    else same++;
                }
                seen++;
                if (h == sw::Hints::engineer) check(o.size() == 1 && good == 1);
                else check(o.size() == 3 && good == 1 && same == 1 && other == 1);
                // the same ones, in the same order, while the fault lasts
                Engine twin(d, spec(era, seed, h));
                for (int l = 1; l < lap; ++l) twin.progress(0, l, 0);
                check(twin.quick_options() == o);
            }
    check(seen > 600);
    check(order[0] > 30 && order[1] > 30 && order[2] > 30); // the good one is anywhere

    // its life: a wrong one is struck out (also from the MFD), fixed has none, safe has one, none again after it
    for (uint64_t seed = 1; seed < 200; ++seed) {
        Engine e(d, spec(sb::Era::hybrid_2014, seed, sw::Hints::hint));
        int lap = 1;
        while (lap <= 20 && !e.view().fault) e.progress(0, lap++, 0);
        if (!e.view().fault || e.view().stage != 1 || e.view().stages != 4) continue;
        const std::vector<QuickOption> o = e.quick_options();
        const Row row = e.view().row;
        QuickOption good{}, same{}, other{};
        for (const QuickOption &x : o)
            (x.row != row ? other : e.view().row == x.row && fault_of(e.view().name)->fix_value == x.value ? good : same) = x;
        e.row(same.row, same.value);
        e.row(other.row, other.value);
        check(e.view().stage == 2 && e.debrief().unrelated_touches == 1);
        for (const QuickOption &x : e.quick_options()) check(x.used == !(x.row == good.row && x.value == good.value));
        e.row(good.row, good.value);
        check(!e.view().fault && e.quick_options().empty()); // fixed, not safe yet
        for (int l = lap; l <= 30 && !e.view().safe; ++l) e.progress(0, l, 0);
        if (!e.view().safe) continue;
        const std::vector<QuickOption> back = e.quick_options();
        check(back.size() == 1 && back[0].row == row && back[0].value == 0 && back[0].left == sw::row_label(row) && back[0].right == "Back to normal");
        e.row(row, 0);
        check(e.quick_options().empty());
        // past saving: none
        Engine lost(d, spec(sb::Era::hybrid_2014, seed, sw::Hints::hint));
        for (int l = 1; l <= 30 && !lost.view().no_fix; ++l) lost.progress(0, l, 0);
        if (lost.view().no_fix) check(lost.quick_options().empty());
        // ASK makes the hint clearer: only the good one is left
        Engine asked(d, spec(sb::Era::hybrid_2014, seed, sw::Hints::hint));
        for (int l = 1; l < lap; ++l) asked.progress(0, l, 0);
        asked.ask();
        check(asked.quick_options().size() == 1 && asked.quick_options()[0].value == good.value);
        return;
    }
    check(false); // no seed with a 4-stage fault
}

sw::Data shipped_data()
{
    std::vector<std::string> texts, errors;
    texts.push_back(read_file(addon_dir() / "data" / "eras.json"));
    for (const auto &e : std::filesystem::directory_iterator(addon_dir() / "data" / "faults")) texts.push_back(read_file(e.path()));
    return sw::load(std::vector<std::string_view>(texts.begin(), texts.end()), errors);
}

// The first race's guided fault, and more chances after a race without any (24 Dec).
void first_race_tests()
{
    using sw::Kind;
    using sw::Row;
    const sw::Data d = shipped_data();
    int marked = 0;
    for (const sw::Fault &f : d.faults) marked += f.intro;
    check(marked == 1);
    auto spec = [&](sb::Era era, Kind kind, int laps, uint64_t seed) {
        sw::SessionSpec s;
        s.kind = kind;
        s.laps = laps;
        s.seed = seed;
        for (int i = 0; i < 6; ++i) {
            sw::CarSpec c;
            c.car = i;
            c.player = i == 0;
            c.era = era;
            c.systems = era == sb::Era::unknown ? 0 : sw::find_era(d, era)->systems;
            s.cars.push_back(c);
        }
        return s;
    };
    const sb::Era eras[] = {sb::Era::v8_2008, sb::Era::kers_2009, sb::Era::v8_2010, sb::Era::kers_drs_2011, sb::Era::hybrid_2014,
                            sb::Era::ground_2022, sb::Era::hybrid_2025, sb::Era::active_2026, sb::Era::unknown};
    for (sb::Era era : eras)
        for (int laps : {3, 5, 30, 57})
            for (uint64_t seed = 1; seed <= 25; ++seed) {
                sw::SessionSpec s = spec(era, seed % 2 ? Kind::race : Kind::sprint, laps, seed);
                s.settings.hints = sw::Hints::blind;
                s.settings.trust = 10;
                s.settings.retirements = true;
                s.settings.frequency = sw::Freq::few;
                const Engine plain(d, s);
                s.intro = true;
                Engine e(d, s);
                std::vector<sw::Planned> mine, rivals, before;
                for (const sw::Planned &p : e.planned()) (p.car == 0 ? mine : rivals).push_back(p);
                for (const sw::Planned &p : plain.planned())
                    if (p.car != 0) before.push_back(p);
                check(mine.size() == 1 && mine[0].fault == "engine_overheat" && mine[0].first_stage == 0);
                if (mine.size() != 1) return;
                check(mine[0].start >= std::max(1, int(std::ceil(laps * 0.2))) && mine[0].start <= std::max(1, int(laps * 0.3 + 1e-6)));
                bool equal = rivals.size() == before.size();
                for (size_t i = 0; equal && i < rivals.size(); ++i)
                    equal = rivals[i].car == before[i].car && rivals[i].fault == before[i].fault && rivals[i].start == before[i].start;
                check(equal); // the rivals are the same as without it
                // ignored to the last lap: it waits at its last chance and never ends the race (lap `laps` is the finish)
                bool retired = false, seen = false;
                for (int lap = 1; lap < laps; ++lap) {
                    for (const Action &a : e.progress(0, lap, 0)) retired |= a.act == Act::retire && a.car == 0;
                    const sw::EngineView v = e.view();
                    if (!v.fault) continue;
                    if (!seen) check(v.stage == 1 && lap == mine[0].start && v.intro);
                    seen = true;
                    check(!v.no_fix && v.stage < v.stages);
                    check(v.line == "Switchboard MFD: Cooling Max"); // where and what, whatever the hint level
                    check(e.quick_options().size() == 1 && e.quick_options()[0].right == "Max");
                }
                check(seen && !retired && e.debrief().intro && e.debrief().items.size() == 1);
                // and it can be fixed, whenever
                check(!e.view().no_fix);
                e.row(Row::cooling, 1);
                check(!e.view().fault && e.view().title == "Engine temp");
            }
    { // with a button for the quick fix, the card says to use it
        sw::SessionSpec s = spec(sb::Era::hybrid_2025, Kind::race, 10, 7);
        s.intro = s.quick_button = true;
        Engine e(d, s);
        std::vector<Action> all;
        for (int lap = 1; lap <= 4; ++lap)
            for (const Action &a : e.progress(0, lap, 0)) all.push_back(a);
        check(e.view().fault && e.view().line == "Press your quick fix button");
        for (const Action &a : all) check(a.text.find("quick fix button in the settings") == std::string::npos);
        // a wrong value makes it worse, but not past its last chance
        for (int i = 0; i < 8; ++i) e.row(Row::cooling, 2 + i % 2);
        check(e.view().fault && e.view().last_chance && !e.view().no_fix && e.view().left == 0);
        s.quick_button = false;
        Engine f(d, s);
        bool told = false;
        for (int lap = 1; lap <= 4; ++lap)
            for (const Action &a : f.progress(0, lap, 0)) told |= a.act == Act::message && a.text.find("quick fix button in the settings") != std::string::npos;
        check(told); // without one, the radio says there is one
    }
    // too short, or not a race: as always
    for (const auto &[kind, laps] : {std::pair{Kind::race, 2}, {Kind::sprint, 1}, {Kind::qualifying, 10}})
        for (uint64_t seed = 1; seed <= 200; ++seed) {
            sw::SessionSpec s = spec(sb::Era::hybrid_2025, kind, laps, seed);
            const Engine a(d, s);
            s.intro = true;
            const Engine b(d, s);
            check(a.planned().size() == b.planned().size() && !b.debrief().intro);
        }
    // after empty races: the share of races without a fault of the player's
    auto empty = [&](sb::Era era, sw::Freq f, Kind kind, int dry) {
        const int n = 20000;
        int none = 0;
        sw::SessionSpec s = spec(era, kind, 30, 0);
        s.cars.resize(1);
        s.settings.frequency = f;
        s.dry = dry;
        for (int i = 1; i <= n; ++i) {
            s.seed = uint64_t(i) * 0x9E3779B97F4A7C15ull;
            none += Engine(d, s).planned().empty();
        }
        return 100.0 * none / n;
    };
    struct Share {
        sw::Freq f;
        int dry;
        double want;
    };
    for (const Share &x : {Share{sw::Freq::normal, 0, 44.75}, {sw::Freq::normal, 1, 17.1}, {sw::Freq::normal, 2, 0}, {sw::Freq::normal, 9, 0},
                           {sw::Freq::few, 0, 72.4}, {sw::Freq::few, 1, 58.6}, {sw::Freq::few, 5, 58.6}, {sw::Freq::many, 2, 0}}) {
        const double got = empty(sb::Era::hybrid_2025, x.f, Kind::race, x.dry);
        if (std::fabs(got - x.want) > 1.5) std::printf("  dry %d: %.1f%% (want %.1f%%)\n", x.dry, got, x.want);
        check(std::fabs(got - x.want) <= 1.5 && (x.want > 0 || got == 0));
    }
    check(empty(sb::Era::hybrid_2025, sw::Freq::normal, Kind::sprint, 2) == 0);
    check(std::fabs(empty(sb::Era::hybrid_2025, sw::Freq::normal, Kind::qualifying, 5) - 44.75) <= 1.5); // races only
}

// Warning signs (24 Dec): before the faults that grow slowly, a chance to avoid them.
void warning_tests()
{
    using sw::Kind;
    using sw::Row;
    const sw::Data real = shipped_data();
    std::set<std::string> with;
    for (const sw::Fault &f : real.faults)
        if (f.warning) {
            with.insert(f.id);
            check(f.warning->after == 2 && !f.warning->message.empty() && !f.warning->brief.empty());
        }
    check(with == std::set<std::string>{"engine_overheat", "brake_temp", "fuel_pressure", "hydraulics", "sensor_drift", "kers_temp",
                                        "mguk_temp", "mguk_temp_2026", "battery_temp"});
    // a catalogue of one fault with a sign and, for some checks, one without
    sw::Fault slow = tfault("slow", Row::brake, 0), sudden = tfault("sudden", Row::ecu, 0);
    slow.fix_value = 3;
    slow.warning = sw::Warning{2, "slow sign", "slow short"};
    const sw::Data one = tdata({slow}), other = tdata({sudden});
    sw::Settings many;
    many.frequency = sw::Freq::many;
    auto seed_at = [&](const sw::Data &d, int laps, int lo, int hi, sw::Settings st) {
        for (uint64_t s = 1; s < 5000; ++s) {
            const Engine e(d, tspec(Kind::race, laps, s, st));
            for (const sw::Planned &p : e.planned())
                if (p.car == 0 && p.start >= lo && p.start <= hi && p.first_stage == 0) return s;
        }
        check(false);
        return uint64_t(1);
    };
    const uint64_t seed = seed_at(one, 30, 8, 12, many);
    const int start = [&] {
        const Engine e(one, tspec(Kind::race, 30, seed, many));
        for (const sw::Planned &p : e.planned())
            if (p.car == 0) return p.start;
        return 0;
    }();
    auto to = [&](Engine &e, Tracker &t, int from, int last) {
        std::vector<Action> all;
        for (int lap = from; lap <= last; ++lap)
            for (const Action &a : t.take(e.progress(0, lap, 0))) all.push_back(a);
        return all;
    };
    { // nothing done: the sign two laps before, no effect on the car, and the fault on its lap
        Engine e(one, tspec(Kind::race, 30, seed, many));
        Tracker t;
        check(to(e, t, 1, start - 3).empty() && !e.view().warning);
        const auto a = to(e, t, start - 2, start - 2);
        const sw::EngineView v = e.view();
        check(v.warning && !v.holding && !v.fault && v.stage == 0 && v.title == "SLOW" && v.row == Row::brake && v.left == 2);
        check(v.line == "slow short" && message_is(a, "slow sign") && t.layers.empty());
        check(count_act(a, Act::pit_hold) == 0 && e.debrief().items.empty());
        check(to(e, t, start - 1, start - 1).empty() && t.layers.empty());
        to(e, t, start, start);
        check(e.view().fault && e.view().stage == 1 && !e.view().warning && t.on("slow/1"));
        check(e.debrief().score == 70 && e.debrief().items.size() == 1 && !e.debrief().items[0].avoided); // unfixed so far, as always
    }
    { // the fix on and kept: it never comes; its cost while it is on, then safe, and NORMAL takes it off
        Engine e(one, tspec(Kind::race, 30, seed, many));
        Tracker t;
        to(e, t, 1, start - 2);
        t.take(e.row(Row::brake, 3));
        check(e.view().warning && e.view().holding && t.on("slow/cost") && e.quick_options().empty());
        check(e.view().line == "Keep it there for now");
        to(e, t, start - 1, start - 1);
        check(e.view().holding);
        to(e, t, start, start);
        const sw::EngineView v = e.view();
        check(!v.fault && !v.warning && v.safe && v.avoided && v.line == "Set brakes back to normal" && t.on("slow/cost"));
        check(e.debrief().items.size() == 1 && e.debrief().items[0].avoided && e.debrief().items[0].laps_to_fix == 0);
        check(e.debrief().score == 100);
        check(e.quick_options().size() == 1 && e.quick_options()[0].value == 0);
        t.take(e.row(Row::brake, 0));
        check(t.layers.empty() && e.view().title.empty() && e.debrief().score == 100);
        to(e, t, start + 1, 30);
        check(!e.view().fault && t.layers.empty() && e.debrief().items.size() == 1);
    }
    { // taken off again before its lap: the fault comes, on time
        Engine e(one, tspec(Kind::race, 30, seed, many));
        Tracker t;
        to(e, t, 1, start - 2);
        t.take(e.row(Row::brake, 3));
        t.take(e.row(Row::brake, 0));
        check(e.view().warning && !e.view().holding && t.layers.empty() && e.view().line == "slow short");
        to(e, t, start - 1, start);
        check(e.view().fault && e.view().stage == 1 && e.debrief().items[0].wrong == 0);
    }
    { // another value of its row: it starts there and then, one wrong, at its first stage
        Engine e(one, tspec(Kind::race, 30, seed, many));
        Tracker t;
        to(e, t, 1, start - 2);
        t.take(e.row(Row::brake, 1));
        check(e.view().fault && e.view().stage == 1 && e.debrief().items.size() == 1 && e.debrief().items[0].wrong == 1);
        check(t.on("slow/1") && !t.on("slow/cost"));
        for (const sw::QuickOption &o : e.quick_options()) check(o.used == (o.row == Row::brake && o.value == 1));
        // also with the fix on before: its cost does not stay behind
        Engine f(one, tspec(Kind::race, 30, seed, many));
        Tracker u;
        to(f, u, 1, start - 2);
        u.take(f.row(Row::brake, 3));
        u.take(f.row(Row::brake, 1));
        check(f.view().fault && !u.on("slow/cost"));
        // a row that has nothing to do with it: an unrelated touch, the sign goes on
        Engine g(one, tspec(Kind::race, 30, seed, many));
        Tracker w;
        to(g, w, 1, start - 2);
        w.take(g.row(Row::ecu, 1));
        check(g.view().warning && g.debrief().unrelated_touches == 1);
    }
    { // the row was on the fix already, left from before: it counts
        Engine e(one, tspec(Kind::race, 30, seed, many));
        Tracker t;
        to(e, t, 1, start - 5);
        t.take(e.row(Row::brake, 3));
        to(e, t, start - 4, start - 2);
        check(e.view().warning && e.view().holding && t.on("slow/cost"));
        to(e, t, start - 1, start);
        check(e.view().avoided);
        // and with a fault that gives no sign: the row goes back to NORMAL by itself, so it can be fixed with no mistake
        const uint64_t s2 = seed_at(other, 30, 8, 12, many);
        Engine f(other, tspec(Kind::race, 30, s2, many));
        Tracker u;
        u.take(f.row(Row::ecu, 1)); // its fix
        std::vector<Action> all;
        int lap = 1;
        while (lap <= 30 && !f.view().fault) {
            for (const Action &a : u.take(f.progress(0, lap, 0))) all.push_back(a);
            lap++;
        }
        const Action *back = find_act(all, Act::row_value);
        check(back && back->row == Row::ecu && back->value == 0);
        u.take(f.row(Row::ecu, 1));
        check(!f.view().fault && f.debrief().items[0].wrong == 0);
    }
    { // the hint levels, and ASK
        const char *want[] = {"Brakes: Cool", "slow short", "Brakes"};
        for (int h = 0; h < 3; ++h) {
            sw::Settings st = many;
            st.hints = sw::Hints(h);
            sw::Data d = one;
            d.eras[0].rows = sw::find_era(real, sb::Era::hybrid_2014)->rows;
            Engine e(d, tspec(Kind::race, 30, seed, st));
            Tracker t;
            to(e, t, 1, start - 2);
            check(e.view().line == want[h]);
            check(e.quick_options().size() == (h == 0 ? 1u : 3u));
            e.ask();
            if (h == 1) check(e.view().line == "Brakes: Cool");
        }
    }
    { // no room before it (its lap is the first ones): it comes without a sign, or with a shorter one, never late
        int bare = 0;
        for (uint64_t s = 1; s <= 400; ++s) {
            const sw::SessionSpec sp = tspec(Kind::race, 5, s, many);
            Engine e(one, sp);
            int planned = 0;
            for (const sw::Planned &p : e.planned())
                if (p.car == 0) planned = p.start;
            if (!planned) continue;
            bool sign = false;
            for (int lap = 1; lap <= planned; ++lap) {
                e.progress(0, lap, 0);
                sign |= e.view().warning;
            }
            check(e.view().fault && sign == (planned > 1));
            bare += !sign;
        }
        check(bare > 0);
    }
    { // two faults: the sign never cuts in front of one that was to come first, and waits for its turn
        const sw::Data both = tdata({slow, sudden});
        int waited = 0, straight = 0;
        for (uint64_t s = 1; s <= 3000 && (waited < 20 || straight < 20); ++s) {
            const sw::SessionSpec sp = tspec(Kind::race, 40, s, many);
            Engine e(both, sp);
            int a = 0, b = 0;
            for (const sw::Planned &p : e.planned())
                if (p.car == 0) (p.fault == "slow" ? a : b) = p.start;
            if (!a || !b || a < 6 || b < 6) continue;
            if (b == a - 1) { // the sudden one is due during the sign: it goes first, on its lap
                for (int lap = 1; lap <= b; ++lap) e.progress(0, lap, 0);
                check(e.view().fault && e.view().title == "SUDDEN");
                e.row(Row::ecu, 1); // fixed at once
                int sign = 0, came = 0;
                for (int lap = b + 1; lap <= 40 && !came; ++lap) {
                    e.progress(0, lap, 0);
                    if (e.view().warning && !sign) sign = lap;
                    if (e.view().fault) came = lap;
                }
                // with its whole sign when there is room for it, however late that makes it
                if (b + 1 + 3 <= 32) check(sign == b + 1 && came == sign + 3); // 2 laps of 30 are 3 of 40
                else check(came >= a);
                waited++;
            } else if (b > a + 2) {
                for (int lap = 1; lap <= a; ++lap) e.progress(0, lap, 0);
                check(e.view().fault && e.view().title == "SLOW");
                straight++;
            }
        }
        check(waited >= 20 && straight >= 20);
    }
    { // qualifying counts in sectors; the race ends during a sign: nothing to tell
        sw::Settings q = many;
        int signs = 0;
        for (uint64_t s = 1; s <= 300; ++s) {
            Engine e(one, tspec(Kind::qualifying, 10, s, q));
            Tracker t;
            bool fault = false;
            for (int lap = 1; lap <= 10 && !fault; ++lap)
                for (int k = 0; k < 3 && !fault; ++k) {
                    t.take(e.progress(0, lap, k));
                    if (e.view().warning) {
                        signs++;
                        check(e.view().sectors && t.layers.empty() && e.debrief().items.empty());
                    }
                    fault = e.view().fault;
                }
            t.take(e.finish());
            check(t.layers.empty());
        }
        check(signs > 50);
        Engine e(one, tspec(Kind::race, 30, seed, many));
        Tracker t;
        to(e, t, 1, start - 1);
        t.take(e.row(Row::brake, 3));
        t.take(e.finish());
        check(t.layers.empty() && e.debrief().items.empty() && e.debrief().score == 100);
    }
    { // the first race's fault never has one
        sw::SessionSpec s = tspec(Kind::race, 30, 5, many);
        s.intro = true;
        Engine e(real, s);
        for (int lap = 1; lap <= 30 && !e.view().fault; ++lap) {
            e.progress(0, lap, 0);
            check(!e.view().warning);
        }
        check(e.view().fault);
    }
}

// Practice (24 Dec): any fault the car can have, on demand, with no consequences.
void practice_tests()
{
    using sw::Kind;
    using sw::Row;
    const sw::Data d = shipped_data();
    auto spec = [&](sb::Era era) {
        sw::SessionSpec s;
        s.kind = Kind::practice;
        s.laps = 0; // free practice has no length
        s.seed = 11;
        s.settings.retirements = true;
        s.settings.frequency = sw::Freq::many;
        s.settings.rivals = true;
        for (int i = 0; i < 4; ++i) {
            sw::CarSpec c;
            c.car = i;
            c.player = i == 0;
            c.era = era;
            c.systems = sw::find_era(d, era)->systems;
            s.cars.push_back(c);
        }
        return s;
    };
    { // nothing by itself
        Engine e(d, spec(sb::Era::hybrid_2014));
        check(e.planned().empty());
        for (int lap = 1; lap <= 40; ++lap)
            for (int c = 0; c < 4; ++c) check(e.progress(c, lap, 0).empty());
    }
    int played = 0, refused = 0;
    for (const sw::EraData &ed : d.eras)
        for (const sw::Fault &f : d.faults) {
            if (f.id == "mguk_temp_2026" || f.id == "mguk_fail_2026") continue; // the same name as the other eras' entry
            Engine e(d, spec(ed.era));
            Tracker t;
            t.take(e.progress(0, 3, 0));
            std::vector<Action> out;
            const bool can = std::any_of(d.faults.begin(), d.faults.end(), [&](const sw::Fault &x) {
                return x.name == f.name && std::count(x.eras.begin(), x.eras.end(), ed.era) && (x.needs & ~ed.systems) == 0;
            });
            check(e.practice(f.id, out) == can);
            t.take(out);
            if (!can) {
                refused++;
                check(out.empty() && !e.view().fault);
                continue;
            }
            played++;
            sw::EngineView v = e.view();
            check(v.fault && v.practice && v.stage == 1 && v.left == 1 && v.name == f.name && !v.warning && !v.intro);
            check(count_act(out, Act::pit_hold) == 0 && !t.layers.empty());
            // ignored: one stage a lap, past saving at the end, and it tells what the fix was; the race never ends
            for (int lap = 4; lap <= 2 + v.stages; ++lap) {
                t.take(e.progress(0, lap, 0));
                check(e.view().stage == lap - 2);
            }
            v = e.view();
            check(v.no_fix && v.line.rfind("The fix was ", 0) == 0 && t.retires == 0 && e.practice_over());
            t.take(e.practice_stop());
            check(t.layers.empty() && e.view().title.empty() && !e.practice_over());
            // again, and fixed: safe at once, back to normal, and nothing left after the stop (a sequel neither)
            out.clear();
            check(e.practice(f.id, out));
            t.take(out);
            const sw::EngineView w = e.view();
            const std::vector<sw::QuickOption> o = e.quick_options();
            check(w.fault && w.stage == 1 && o.size() == 3 && !o[0].used && !o[1].used && !o[2].used);
            int fix = 0;
            for (const sw::Fault &x : d.faults)
                if (x.name == f.name && std::count(x.eras.begin(), x.eras.end(), ed.era)) fix = x.fix_value;
            t.take(e.row(w.row, fix));
            check(!e.view().fault && e.view().safe && !e.practice_over());
            t.take(e.row(w.row, 0));
            check(e.practice_over() && e.view().title.empty());
            t.take(e.practice_stop());
            check(t.layers.empty());
            // its mistakes: worse, as in a race
            out.clear();
            e.practice(f.id, out);
            t.take(out);
            for (const sw::QuickOption &x : e.quick_options())
                if (x.row == e.view().row && x.value != fix) {
                    t.take(e.row(x.row, x.value));
                    check(e.view().stage == 2);
                    break;
                }
            t.take(e.finish());
            check(t.layers.empty() && t.retires == 0);
        }
    if (played + refused != 176 || played < 60) std::printf("  practice: %d played, %d refused\n", played, refused);
    check(played + refused == 176 && played >= 60);
    { // another one while one is on: it takes its place and leaves nothing behind; the row left on a fix goes back
        Engine e(d, spec(sb::Era::hybrid_2014));
        Tracker t;
        std::vector<Action> out;
        check(e.practice("bbw", out));
        t.take(out);
        t.take(e.row(Row::brake, 1));
        out.clear();
        check(e.practice("brake_temp", out));
        t.take(out);
        check(e.view().name == "BRAKE TEMP" && t.on("brake_temp/1") && !t.on("bbw/cost") && !t.on("bbw/1"));
        check(find_act(out, Act::row_value) != nullptr);
        t.take(e.row(Row::brake, 3));
        check(e.view().safe);
        t.take(e.finish());
        check(t.layers.empty());
    }
    { // random: one the car can have, and not always the same
        std::set<std::string> names;
        Engine e(d, spec(sb::Era::v8_2008));
        for (int i = 0; i < 40; ++i) {
            std::vector<Action> out;
            check(e.practice("", out));
            names.insert(e.view().name);
            const sw::Fault *f = nullptr;
            for (const sw::Fault &x : d.faults)
                if (x.name == e.view().name) f = &x;
            check(f && (f->needs & ~sw::find_era(d, sb::Era::v8_2008)->systems) == 0);
        }
        check(names.size() >= 4);
        std::vector<Action> out;
        check(!e.practice("no_such", out) && !Engine(d, tspec(Kind::race, 10, 1)).practice("bbw", out) && out.empty());
    }
}

// The voice (24 Dec): every line of the engineer's is made of parts that spoken_lines() lists, and each can be said.
void spoken_tests()
{
    const sw::Data d = shipped_data();
    const std::vector<std::string> lines = sw::spoken_lines(d);
    const std::set<std::string> known(lines.begin(), lines.end());
    check(known.size() == lines.size() && lines.size() > 150);
    for (const std::string &l : lines) {
        bool ok = !l.empty() && l.size() <= 60 && (l.back() == '.' || l.back() == '?');
        for (char ch : l) ok = ok && ((ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') || ch == ' ' || ch == '\'' || ch == ',' || ch == '.' || ch == '-');
        if (!ok) std::printf("  not sayable (%zu): %s\n", l.size(), l.c_str());
        check(ok);
    }
    std::set<std::string> said;
    auto listen = [&](const std::vector<Action> &acts) {
        for (const Action &a : acts) {
            check((a.act == Act::message) == !a.say.empty());
            if (a.act != Act::message) continue;
            std::string all;
            for (const std::string &s : a.say) {
                all += (all.empty() ? "" : " ") + s;
                if (!known.count(s)) std::printf("  unknown line: %s\n", s.c_str());
                check(known.count(s) == 1);
                said.insert(s);
            }
            check(all == a.text && a.say.size() <= 2);
        }
    };
    int n = 0;
    for (const sw::EraData &ed : d.eras)
        for (uint64_t seed = 1; seed <= 300; ++seed) {
            sw::SessionSpec s = tgrid((Kind)(seed % 3), 3 + int(seed % 40), seed, {}, 3, ed.era);
            for (sw::CarSpec &c : s.cars) c.systems = ed.systems;
            s.settings.frequency = sw::Freq::many;
            s.settings.hints = sw::Hints(seed / 3 % 3);
            s.settings.retirements = seed / 9 % 2;
            s.intro = seed % 10 == 0;
            s.quick_button = seed % 20 == 0;
            if (seed % 7 == 0) s.kind = Kind::practice;
            Engine e(d, s);
            uint64_t r = seed * 31;
            for (int lap = 1; lap <= s.laps + 1; ++lap)
                for (int k = 0; k < 3; ++k) {
                    listen(e.progress(0, lap, k));
                    const uint64_t x = test_rng(r) % 100;
                    const std::vector<sw::QuickOption> o = e.quick_options();
                    if (x < 25 && !o.empty()) listen(e.row(o[test_rng(r) % o.size()].row, o[test_rng(r) % o.size()].value));
                    else if (x < 32) listen(e.ask());
                    else if (x < 36) listen(e.pit_served(0));
                    else if (x < 45 && s.kind == Kind::practice) {
                        std::vector<Action> a;
                        e.practice("", a);
                        listen(a);
                    }
                }
            listen(e.finish());
            n++;
        }
    check(n == 2400);
    if (said.size() < known.size())
        for (const std::string &l : lines)
            if (!said.count(l)) std::printf("  never said: %s\n", l.c_str());
    check(said.size() == known.size()); // and none is recorded for nothing
}

// The final review (24 Dec): the finish line, two faults at once, the options' rows.
void review_tests()
{
    using sw::Row;
    const sw::Data d = shipped_data();
    auto spec = [&](sb::Era era, Kind kind, int laps, uint64_t seed) {
        sw::SessionSpec s = tgrid(kind, laps, seed, {}, 5, era);
        for (sw::CarSpec &c : s.cars) c.systems = sw::find_era(d, era)->systems;
        s.settings.frequency = sw::Freq::many;
        s.settings.retirements = true;
        return s;
    };
    // tick N of a race of N laps is the finish line (the game's lap counter is 0 on lap 1): nothing gets worse there,
    // nobody is out of the race on taking the flag
    int was_due = 0;
    for (const sw::EraData &era : d.eras)
        for (int laps : {3, 5, 10, 30})
            for (uint64_t seed = 1; seed <= 60; ++seed) {
                Engine e(d, spec(era.era, seed % 2 ? Kind::race : Kind::sprint, laps, seed));
                for (int lap = 1; lap < laps; ++lap)
                    for (int c = 0; c < 5; ++c) e.progress(c, lap, 0);
                const sw::EngineView before = e.view();
                was_due += before.fault && before.left == 1;
                const int score = e.debrief().score;
                for (int c = 0; c < 5; ++c) check(e.progress(c, laps, 0).empty());
                check(e.view().stage == before.stage && e.view().fault == before.fault && e.debrief().score <= score);
                for (int c = 0; c < 5; ++c) check(e.progress(c, laps + 1, 0).empty());
            }
    check(was_due > 50); // it would have
    // a fault that comes back while another one gives its sign: the options and ASK are about the one on the card
    int both = 0, shared = 0, two = 0;
    for (const sw::EraData &era : d.eras)
        for (uint64_t seed = 1; seed <= 400; ++seed) {
            Engine e(d, spec(era.era, Kind::race, 40, seed));
            std::vector<std::string> mine;
            for (const sw::Planned &p : e.planned())
                if (p.car == 0) mine.push_back(p.fault);
            if (mine.size() < 2) continue;
            two++;
            std::set<int> rows;
            for (const std::string &id : mine) rows.insert((int)fault_by_id(d, id)->row);
            const sw::Fault *first = nullptr;
            for (int lap = 1; lap < 40; ++lap) {
                e.progress(0, lap, 0);
                sw::EngineView v = e.view();
                if (v.fault && !v.no_fix) {
                    for (const std::string &id : mine)
                        if (fault_by_id(d, id)->name == v.name) first = fault_by_id(d, id);
                    // no option touches a row that another fault of the car uses
                    for (const sw::QuickOption &o : e.quick_options())
                        if (o.row != v.row) shared += (int)rows.count((int)o.row);
                    e.row(v.row, first->fix_value);
                } else if (v.warning && first && first->name != v.name) {
                    e.row(first->row, 0); // off the first one's fix, too early or not
                    v = e.view();
                    if (!v.fault) break; // it was safe already
                    both++;
                    bool good = false;
                    for (const sw::QuickOption &o : e.quick_options()) good |= o.row == v.row && o.value == first->fix_value;
                    check(v.name == first->name && good);
                    e.ask();
                    check(e.view().line == std::string(sw::row_label(first->row)) + ": " +
                                               sw::value_label(era.rows[(int)first->row][first->fix_value]));
                    break;
                }
            }
        }
    check(both > 20 && two > 500);
    check(shared == 0);
}

void engine_tests()
{
    brief_tests();
    review_tests();
    spoken_tests();
    practice_tests();
    warning_tests();
    quick_tests();
    first_race_tests();
    using sw::Row;
    using sw::Sys;
    const sw::Data four = tdata({tfault("brk", Row::brake, sw::bit(Sys::bbw)), tfault("nrg", Row::energy, sw::bit(Sys::ers)),
                                 tfault("ecu", Row::ecu, sw::bit(Sys::sensors)), tfault("col", Row::cooling, sw::bit(Sys::engine))});
    const sw::Data one = tdata({tfault("brk", Row::brake, sw::bit(Sys::bbw))});

    // --- the draw: how many ------------------------------------------------------------------------------------
    {
        auto histogram = [&](const sw::Data &d, Kind kind, sw::Settings st, int out[5]) {
            for (int i = 0; i < 5; ++i) out[i] = 0;
            for (uint64_t seed = 1; seed <= 20000; ++seed) {
                Engine e(d, tspec(kind, 50, seed, st));
                out[std::min(4, n_planned(e))]++;
            }
        };
        auto close_to = [](int count, double p, double tol) { return std::fabs(count / 20000.0 - p) <= tol; };
        auto mean = [](const int h[5]) { return (h[1] + 2.0 * h[2] + 3.0 * h[3] + 4.0 * h[4]) / 20000.0; };
        int h[5];
        histogram(four, Kind::race, {}, h); // Normal: 0-2, P 0.35/0.45/0.20
        check(close_to(h[0], 0.35, 0.015) && close_to(h[1], 0.45, 0.015) && close_to(h[2], 0.20, 0.015) && h[3] == 0 && h[4] == 0);
        const double normal_mean = mean(h);
        sw::Settings few;
        few.frequency = sw::Freq::few; // half as likely, at most 1
        histogram(four, Kind::race, few, h);
        check(close_to(h[1], 0.325, 0.015) && h[2] == 0 && h[3] == 0);
        sw::Settings many;
        many.frequency = sw::Freq::many; // up to 3
        histogram(four, Kind::race, many, h);
        check(h[3] > 0 && h[4] == 0 && mean(h) > normal_mean + 0.2);
        histogram(four, Kind::qualifying, {}, h); // qualifying and sprint: at most 1
        check(h[2] == 0 && close_to(h[1], 0.65, 0.015));
        histogram(four, Kind::sprint, many, h);
        check(h[2] == 0 && h[3] == 0 && h[1] > 0);
        histogram(four, Kind::other, many, h); // practice, time trial: never
        check(h[0] == 20000);
        histogram(tdata(four.faults, 1.2f), Kind::race, {}, h); // x the era's reliability
        check(std::fabs(mean(h) - normal_mean * 1.2) < 0.03);
        sw::Settings hi, lo;
        hi.trust = 80;
        lo.trust = 20;
        histogram(four, Kind::race, hi, h); // trust >= 70: x0.8
        check(std::fabs(mean(h) - normal_mean * 0.8) < 0.03);
        histogram(four, Kind::race, lo, h); // trust <= 30: x1.25
        check(std::fabs(mean(h) - normal_mean * 1.25) < 0.03);
        // Task 9: the edges themselves (70 and 30 shift, 69 and 31 do not); the same multipliers as before
        hi.trust = 70;
        lo.trust = 30;
        histogram(four, Kind::race, hi, h);
        check(std::fabs(mean(h) - normal_mean * 0.8) < 0.03);
        histogram(four, Kind::race, lo, h);
        check(std::fabs(mean(h) - normal_mean * 1.25) < 0.03);
        hi.trust = 69;
        lo.trust = 31;
        histogram(four, Kind::race, hi, h);
        check(std::fabs(mean(h) - normal_mean) < 1e-9);
        histogram(four, Kind::race, lo, h);
        check(std::fabs(mean(h) - normal_mean) < 1e-9);
        // trust -1 is not career mode (not "<= 30")
        sw::Settings none;
        none.trust = -1;
        histogram(four, Kind::race, none, h);
        check(std::fabs(mean(h) - normal_mean) < 1e-9);
    }
    // --- the draw: which, and only for the player ----------------------------------------------------------------
    {
        bool distinct = true, ai = false;
        for (uint64_t seed = 1; seed <= 3000; ++seed) {
            sw::Settings many;
            many.frequency = sw::Freq::many;
            many.rivals = false; // the AI cars' draw is rival_tests()
            Engine e(four, tspec(Kind::race, 50, seed, many));
            std::set<std::string> ids;
            std::set<int> rows;
            for (const sw::Planned &p : e.planned()) {
                if (p.car != 0) ai = true;
                ids.insert(p.fault);
                for (const sw::Fault &f : four.faults)
                    if (f.id == p.fault) rows.insert((int)f.row);
            }
            if (ids.size() != e.planned().size() || rows.size() != e.planned().size()) distinct = false;
        }
        check(distinct);
        check(!ai);
        // only faults whose needs the car has: no ERS on the car -> never "nrg"
        bool nrg = false;
        for (uint64_t seed = 1; seed <= 3000; ++seed) {
            Engine e(four, tspec(Kind::race, 50, seed, {}, kAllSystems & ~sw::bit(Sys::ers)));
            for (const sw::Planned &p : e.planned())
                if (p.fault == "nrg") nrg = true;
        }
        check(!nrg);
        // only faults of the car's era
        int other_era = 0;
        for (uint64_t seed = 1; seed <= 2000; ++seed)
            other_era += n_planned(Engine(four, tspec(Kind::race, 50, seed, {}, kAllSystems, sb::Era::v8_2008)));
        check(other_era == 0);
    }
    // --- the shipped catalogue: eras, systems, unknown cars ----------------------------------------------------
    {
        const sw::Data real = real_data();
        const uint32_t no_ers = kAllSystems & ~(sw::bit(Sys::ers) | sw::bit(Sys::kers) | sw::bit(Sys::mguh));
        bool ers_on_no_ers = false, wrong_era = false, unknown_bad = false, saw_ers = false, saw_unknown = false;
        for (uint64_t seed = 1; seed <= 4000; ++seed) {
            sw::Settings many;
            many.frequency = sw::Freq::many;
            for (sb::Era era : {sb::Era::v8_2008, sb::Era::kers_2009, sb::Era::v8_2010, sb::Era::kers_drs_2011,
                                  sb::Era::hybrid_2014, sb::Era::ground_2022, sb::Era::hybrid_2025, sb::Era::active_2026}) {
                Engine a(real, tspec(Kind::race, 50, seed, many, no_ers, era));
                for (const sw::Planned &p : a.planned()) {
                    const sw::Fault *f = fault_by_id(real, p.fault);
                    if (f && (f->needs & (sw::bit(Sys::ers) | sw::bit(Sys::kers) | sw::bit(Sys::mguh)))) ers_on_no_ers = true;
                    if (f && std::find(f->eras.begin(), f->eras.end(), era) == f->eras.end()) wrong_era = true;
                }
                Engine b(real, tspec(Kind::race, 50, seed, many, kAllSystems, era));
                for (const sw::Planned &p : b.planned()) {
                    const sw::Fault *f = fault_by_id(real, p.fault);
                    if (f && (f->needs & sw::bit(Sys::ers))) saw_ers = true;
                    if (f && std::find(f->eras.begin(), f->eras.end(), era) == f->eras.end()) wrong_era = true;
                }
            }
            // Ruling 6: an unknown car gets only faults needing common systems (never porpoising, refuel, ERS...)
            Engine u(real, tspec(Kind::race, 50, seed, many, kAllSystems, sb::Era::unknown));
            for (const sw::Planned &p : u.planned()) {
                saw_unknown = true;
                const sw::Fault *f = fault_by_id(real, p.fault);
                if (!f || f->needs == 0 || (f->needs & ~kCommon)) unknown_bad = true;
            }
        }
        check(!ers_on_no_ers);
        check(!wrong_era);
        check(saw_ers);
        check(saw_unknown && !unknown_bad);
    }
    // --- when: 10 %-80 % of the session, stages scaled, never on the last lap ----------------------------------
    {
        int lo = 1000, hi = -1;
        bool scaled50 = true, scaled30 = true;
        for (uint64_t seed = 1; seed <= 4000; ++seed) {
            Engine e(one, tspec(Kind::race, 50, seed));
            for (const sw::Planned &p : e.planned()) {
                lo = std::min(lo, p.start), hi = std::max(hi, p.start);
                if (p.after != std::vector<int>{0, 3, 3, 3} || p.first_stage != 0) scaled50 = false;
            }
            Engine f(one, tspec(Kind::race, 30, seed));
            for (const sw::Planned &p : f.planned())
                if (p.after != std::vector<int>{0, 2, 2, 2}) scaled30 = false;
        }
        check(lo == 5 && hi == 40);
        check(scaled50 && scaled30);
        // 5 laps, 4 stages: one lap per stage, starts on lap 1 or 2 so the last stage still comes by lap 5
        std::set<int> starts;
        bool ok5 = true;
        for (uint64_t seed = 1; seed <= 2000; ++seed) {
            Engine e(one, tspec(Kind::race, 5, seed));
            for (const sw::Planned &p : e.planned()) {
                starts.insert(p.start);
                if (p.after != std::vector<int>{0, 1, 1, 1} || p.first_stage != 0) ok5 = false;
            }
        }
        check(ok5 && starts == std::set<int>{1, 2});
        // 3 laps: the stages do not all fit, it starts at stage 2; 1 lap: no fault at all
        bool ok3 = true;
        int any3 = 0, any1 = 0;
        for (uint64_t seed = 1; seed <= 2000; ++seed) {
            Engine e(one, tspec(Kind::race, 3, seed));
            for (const sw::Planned &p : e.planned()) {
                any3++;
                if (p.first_stage != 1 || p.start != 1) ok3 = false;
            }
            any1 += n_planned(Engine(one, tspec(Kind::race, 1, seed)));
        }
        check(ok3 && any3 > 0 && any1 == 0);
        // 2 laps: never past stage 2 at the start, even when the last stages cannot all come (P1, 20 Dec)
        bool ok2 = true;
        int any2 = 0;
        for (uint64_t seed = 1; seed <= 2000; ++seed) {
            Engine e(one, tspec(Kind::race, 2, seed));
            for (const sw::Planned &p : e.planned()) {
                any2++;
                if (p.first_stage > 1) ok2 = false;
            }
        }
        check(ok2 && any2 > 0);
        // a 3-stage fault in a short race starts at stage 1: one wrong move still leaves one stage before the last
        {
            const sw::Data three = tdata({tfault("drs", Row::aero, sw::bit(Sys::drs), 3)});
            bool ok = true;
            int any = 0;
            for (uint64_t seed = 1; seed <= 2000; ++seed)
                for (int n_laps : {2, 3}) {
                    Engine e(three, tspec(Kind::race, n_laps, seed));
                    for (const sw::Planned &p : e.planned())
                        if (p.car == 0) {
                            any++;
                            if (p.first_stage != 0) ok = false;
                        }
                }
            check(ok && any > 0);
        }
        // a fault waiting behind another starts at stage 2 at the latest, so one wrong move is not the end (P1)
        {
            sw::Settings many;
            many.frequency = sw::Freq::many;
            const uint64_t qs = seed_where(four, tspec(Kind::race, 3, 0, many), [](const Engine &e) {
                return n_planned(e) >= 2 && e.planned()[0].start == 1 && e.planned()[1].start <= 2;
            });
            Engine e(four, tspec(Kind::race, 3, qs, many));
            Tracker t;
            laps(e, t, 1, 1); // the first one starts at stage 2; the second waits behind it
            check(e.view().fault && e.view().stage == 2);
            const sw::Fault *first = nullptr;
            for (const sw::Fault &f : four.faults)
                if (f.id == e.planned()[0].fault) first = &f;
            check(first != nullptr);
            if (first) t.take(e.row(first->row, first->fix_value)); // fixed on lap 1, as in the 2008 race
            laps(e, t, 2, 2);
            check(e.view().fault && e.view().name != (first ? first->name : "") && e.view().stage == 2);
        }
        // a 5-lap race played with no input: one stage per lap, and the finish comes before the last one
        const uint64_t seed = seed_where(one, tspec(Kind::race, 5, 0), [](const Engine &e) {
            return n_planned(e) == 1 && plan0(e).start == 2;
        });
        Engine e(one, tspec(Kind::race, 5, seed));
        Tracker t;
        check(t.take(e.progress(0, 1, 0)).empty());
        auto a = t.take(e.progress(0, 2, 0));
        check(count_act(a, Act::apply, "brk/1") == 1 && t.on("brk/1"));
        check(e.view().fault && e.view().stage == 1 && e.view().stages == 4 && e.view().left == 1 && !e.view().sectors);
        a = t.take(e.progress(0, 3, 0));
        check(find_act(a, Act::remove, "brk/1") && count_act(a, Act::apply, "brk/2") == 2 && e.view().stage == 2);
        a = t.take(e.progress(0, 4, 0));
        check(t.on("brk/3") && !t.on("brk/2"));
        check(t.take(e.progress(0, 5, 0)).empty());
        check(t.on("brk/3") && !t.on("brk/4") && t.retires == 0);
        t.take(e.finish());
        check(t.layers.empty() && t.unknown_removes == 0);
        check(e.debrief().items.size() == 1 && item0(e).laps_to_fix == -1);
    }
    { // a longer one: the last stage, and then the big pace loss
        const uint64_t seed = seed_where(one, tspec(Kind::race, 10, 0), [](const Engine &e) {
            return n_planned(e) == 1 && plan0(e).start == 2;
        });
        Engine e(one, tspec(Kind::race, 10, seed));
        Tracker t;
        std::vector<Action> a;
        for (int lap = 1; lap < 10 && !t.on("brk/final"); ++lap) a = t.take(e.progress(0, lap, 0));
        check(t.on("brk/4") && t.on("brk/final") && !t.on("brk/3") && t.retires == 0 && e.view().left == 0);
        const Action *fin = find_act(a, Act::apply, "brk/final");
        check(fin && fin->effect.field == "engine.power_scale" && fin->effect.op == 'x' &&
              std::fabs(fin->effect.value - 0.85f) < 1e-6f);
        t.take(e.finish());
        check(t.layers.empty() && t.unknown_removes == 0);
        check(e.debrief().items.size() == 1 && item0(e).laps_to_fix == -1);
        check(e.debrief().score == 100 - 30 - 15);
    }
    // --- qualifying: by sectors, never a retirement -----------------------------------------------------------
    {
        sw::Settings st;
        st.retirements = true;
        const uint64_t seed = seed_where(one, tspec(Kind::qualifying, 4, 0, st), [](const Engine &e) {
            return n_planned(e) == 1;
        });
        Engine e(one, tspec(Kind::qualifying, 4, seed, st));
        const sw::Planned p = plan0(e);
        check(p.after == std::vector<int>{0, 1, 1, 1}); // 12 sectors: 2 * 12 / 30 -> 1
        check(p.start >= 2 && p.start <= 9);
        Tracker t;
        int stage_ticks[5] = {0, 0, 0, 0, 0};
        for (int lap = 1; lap <= 5; ++lap)
            for (int sector = 0; sector < 3; ++sector) {
                t.take(e.progress(0, lap, sector));
                const int tick = (lap - 1) * 3 + sector + 1;
                for (int s = 1; s <= 4; ++s)
                    if (!stage_ticks[s] && t.on("brk/" + std::to_string(s))) stage_ticks[s] = tick;
                if (e.view().fault) check(e.view().sectors);
            }
        check(stage_ticks[1] == p.start && stage_ticks[2] == p.start + 1 && stage_ticks[3] == p.start + 2 &&
              stage_ticks[4] == p.start + 3);
        check(t.retires == 0 && t.on("brk/final"));
        t.take(e.finish());
        check(t.layers.empty());
        // a dsq_if_ignored fault never disqualifies in qualifying either
        sw::Fault dsq = tfault("flow", Row::ecu, 0);
        dsq.dsq_if_ignored = true;
        const sw::Data dd = tdata({dsq});
        int retires = 0;
        for (uint64_t s = 1; s <= 200; ++s) retires += simulate(dd, tspec(Kind::qualifying, 6, s, st), s).retires;
        check(retires == 0);
    }
    // --- no fault: rows do nothing, touches count once per row and lap ------------------------------------------
    {
        const uint64_t seed = seed_where(one, tspec(Kind::race, 20, 0), [](const Engine &e) { return n_planned(e) == 0; });
        Engine e(one, tspec(Kind::race, 20, seed));
        Tracker t;
        laps(e, t, 1, 1);
        check(t.take(e.row(Row::brake, 1)).empty());
        check(t.take(e.row(Row::brake, 2)).empty()); // same row, same lap
        check(t.take(e.row(Row::cooling, 1)).empty());
        check(e.debrief().unrelated_touches == 2);
        laps(e, t, 2, 2);
        check(t.take(e.row(Row::brake, 0)).empty()); // back to normal on another lap: not a second touch
        check(t.take(e.row(Row::status, 0)).empty() && t.take(e.row(Row::ask, 0)).empty()); // not touches
        check(e.debrief().unrelated_touches == 2);
        check(t.take(e.row(Row::brake, 3)).empty()); // a real change on another lap is
        check(e.debrief().unrelated_touches == 3);
        laps(e, t, 3, 20);
        t.take(e.finish());
        check(t.all.empty());
        check(e.debrief().items.empty() && e.debrief().score == 97);
    }
    // a fault planned but not started yet: its row is still an unrelated touch, and does nothing
    {
        const uint64_t seed = seed_where(one, tspec(Kind::race, 30, 0), [](const Engine &e) {
            return n_planned(e) == 1 && plan0(e).start > 5;
        });
        Engine e(one, tspec(Kind::race, 30, seed));
        Tracker t;
        laps(e, t, 1, 1);
        check(t.take(e.row(Row::brake, 1)).empty() && e.debrief().unrelated_touches == 1);
    }

    // a seed with "brk" starting at lap 5 or later of 30 (scaled stages 2/2/2, safe after 2)
    const auto brk_seed = [&](sw::Settings st, Kind kind = Kind::race) {
        return seed_where(one, tspec(kind, 30, 0, st), [](const Engine &e) {
            return n_planned(e) == 1 && plan0(e).start >= 5 && plan0(e).start <= 15;
        });
    };
    // --- the start of a fault: layer, status, the hint of the setting ------------------------------------------
    {
        const uint64_t seed = brk_seed({});
        sw::Settings no_rivals;
        no_rivals.rivals = false; // the player's draw is the same either way
        Engine e(one, tspec(Kind::race, 30, seed, no_rivals));
        const int s = plan0(e).start;
        Tracker t;
        laps(e, t, 1, s - 1);
        check(t.all.empty() && !e.view().fault);
        auto a = t.take(e.progress(0, s, 0));
        check(count_act(a, Act::apply, "brk/1") == 1 && find_act(a, Act::apply, "brk/1")->effect.field == "brakes.pressure");
        const Action *st = find_act(a, Act::status);
        check(st && st->text == "BRK" && st->tone == sw::tone_amber && st->car == 0);
        check(message_is(a, "brk hint"));
        check(e.view().fault && e.view().name == "BRK" && e.view().message == "brk hint" && e.view().left == 2);
        check(count_act(a, Act::pit_hold) == 0);
        // with rivals off the AI car never gets anything
        check(t.take(e.progress(1, s, 0)).empty() && t.take(e.pit_served(1)).empty());
    }
    // --- the fix: stage off, cost on, safe_msg after safe_after laps, back to normal takes the cost off -------
    {
        const uint64_t seed = brk_seed({});
        Engine e(one, tspec(Kind::race, 30, seed));
        const int s = plan0(e).start;
        Tracker t;
        laps(e, t, 1, s);
        auto a = t.take(e.row(Row::brake, 1));
        check(find_act(a, Act::remove, "brk/1") && count_act(a, Act::apply, "brk/cost") == 1);
        check(find_act(a, Act::apply, "brk/cost") && find_act(a, Act::apply, "brk/cost")->effect.field == "engine.power_scale");
        check(message_is(a, "brk fixed") && !t.on("brk/1") && t.on("brk/cost"));
        check(!e.view().fault && e.view().name == "BRK" && !e.view().safe && e.view().message == "brk fixed");
        check(!find_act(a, Act::apply, "brk/sequel"));
        a = laps(e, t, s + 1, s + 1);
        check(a.empty());
        a = laps(e, t, s + 2, s + 2); // safe_after 2
        check(message_is(a, "brk safe") && e.view().safe && e.view().message == "brk safe" && t.on("brk/cost"));
        laps(e, t, s + 3, s + 4); // two laps paying the cost after safe_msg
        a = t.take(e.row(Row::brake, 0));
        check(find_act(a, Act::remove, "brk/cost") && !t.on("brk/cost") && e.view().name.empty());
        laps(e, t, s + 5, 30);
        t.take(e.finish());
        check(t.layers.empty());
        const sw::Debrief &d = e.debrief();
        check(d.items.size() == 1 && d.items[0].fault == "BRK" && d.items[0].laps_to_fix == 0 && d.items[0].wrong == 0 &&
              !d.items[0].asked && !d.items[0].retired && d.items[0].cost_laps_after_safe == 2);
        check(d.items.size() == 1 && !d.items[0].in_box); // fixed on the row and back to NORMAL: not a box reset
        check(d.score == 100 - 2 * 2);
    }
    // leaving the fix before safe_msg re-opens the fault at its stage (no free fix)
    {
        const uint64_t seed = brk_seed({});
        Engine e(one, tspec(Kind::race, 30, seed));
        const int s = plan0(e).start;
        Tracker t;
        laps(e, t, 1, s);
        t.take(e.row(Row::brake, 1));
        auto a = t.take(e.row(Row::brake, 0));
        check(find_act(a, Act::remove, "brk/cost") && t.on("brk/1") && e.view().fault && e.view().stage == 1);
        a = t.take(e.row(Row::brake, 1));
        check(t.on("brk/cost") && !t.on("brk/1"));
        t.take(e.finish());
        check(t.layers.empty() && item0(e).wrong == 0);
    }
    // the sequel: on at the fix, stays after the row goes back, off at finish
    {
        sw::Fault f = tfault("mgk", Row::energy, sw::bit(Sys::ers));
        f.sequel = {fx("ers.max_deploy_power", 's', 0)};
        const sw::Data d = tdata({f});
        const uint64_t seed = seed_where(d, tspec(Kind::race, 30, 0), [](const Engine &e) { return n_planned(e) == 1; });
        Engine e(d, tspec(Kind::race, 30, seed));
        const int s = plan0(e).start;
        Tracker t;
        laps(e, t, 1, s);
        auto a = t.take(e.row(Row::energy, 1));
        check(find_act(a, Act::apply, "mgk/sequel") && find_act(a, Act::apply, "mgk/sequel")->effect.field ==
                                                            "ers.max_deploy_power");
        laps(e, t, s + 1, s + 2);
        t.take(e.row(Row::energy, 0));
        check(t.on("mgk/sequel") && !t.on("mgk/cost"));
        a = t.take(e.finish());
        check(find_act(a, Act::remove, "mgk/sequel") && t.layers.empty());
    }
    // --- a wrong value on the fault's row: one stage worse, every change ------------------------------------------
    {
        const uint64_t seed = brk_seed({});
        Engine e(one, tspec(Kind::race, 30, seed));
        const int s = plan0(e).start;
        Tracker t;
        laps(e, t, 1, s);
        auto a = t.take(e.row(Row::brake, 2));
        check(find_act(a, Act::remove, "brk/1") && count_act(a, Act::apply, "brk/2") == 2 && e.view().stage == 2);
        check(message_is(a, "brk stage 2") && e.view().left == 2); // the stage timer starts again
        check(t.take(e.row(Row::brake, 0)).empty()); // back to normal: not an error
        check(e.view().stage == 2 && item0(e).wrong == 1);
        a = t.take(e.row(Row::brake, 3)); // another wrong value in the same lap: counts again (no brute force)
        check(find_act(a, Act::remove, "brk/2") && t.on("brk/3") && e.view().stage == 3 && item0(e).wrong == 2);
        // an unrelated row does not make it worse
        check(t.take(e.row(Row::cooling, 2)).empty() && e.view().stage == 3 && e.debrief().unrelated_touches == 1);
        t.take(e.finish());
        check(t.layers.empty());
        check(e.debrief().score == 100 - 30 - 20 - 3);
    }
    // --- the box reset of a pit_reset fault ---------------------------------------------------------------------
    {
        sw::Fault f = tfault("hyd", Row::strat, sw::bit(Sys::hydraulics));
        f.pit_reset = true;
        f.fix_value = 4;
        const sw::Data d = tdata({f});
        const uint64_t seed = seed_where(d, tspec(Kind::race, 30, 0), [](const Engine &e) { return n_planned(e) == 1; });
        {
            Engine e(d, tspec(Kind::race, 30, seed));
            const int s = plan0(e).start;
            Tracker t;
            laps(e, t, 1, s - 1);
            check(t.take(e.pit_served(0)).empty()); // no fault yet
            auto a = t.take(e.progress(0, s, 0));
            const Action *ph = find_act(a, Act::pit_hold);
            check(ph && ph->car == 0 && std::fabs(ph->seconds - 6.0f) < 1e-6f); // for the next stop, before it
            a = t.take(e.pit_served(0));
            check(find_act(a, Act::remove, "hyd/1") && !t.on("hyd/1") && !e.view().fault);
            check(!find_act(a, Act::apply, "hyd/cost") && count_act(a, Act::message) == 1);
            check(t.take(e.pit_served(0)).empty());
            a = t.take(e.finish());
            check(count_act(a, Act::pit_hold) == 0 && t.layers.empty()); // the hold was served
            check(item0(e).laps_to_fix == 0);
            check(item0(e).in_box); // the box reset fixed it
        }
        {
            Engine e(d, tspec(Kind::race, 30, seed)); // fixed on the row: the hold is cleared
            const int s = plan0(e).start;
            Tracker t;
            laps(e, t, 1, s);
            auto a = t.take(e.row(Row::strat, 4));
            const Action *ph = find_act(a, Act::pit_hold);
            check(ph && ph->seconds == 0 && t.on("hyd/cost"));
            laps(e, t, s + 1, s + 3); // safe_after 2: safe, then back to NORMAL (done, but not in the box)
            t.take(e.row(Row::strat, 0));
            check(count_act(t.take(e.finish()), Act::pit_hold) == 0);
            check(item0(e).laps_to_fix == 0 && !item0(e).in_box);
        }
        {
            Engine e(d, tspec(Kind::race, 30, seed)); // never served: finish clears the hold
            Tracker t;
            laps(e, t, 1, plan0(e).start);
            auto a = t.take(e.finish());
            const Action *ph = find_act(a, Act::pit_hold);
            check(ph && ph->seconds == 0 && t.layers.empty());
        }
        // a fault without pit_reset is not fixed in the box
        const uint64_t s2 = brk_seed({});
        Engine e(one, tspec(Kind::race, 30, s2));
        Tracker t;
        auto a = laps(e, t, 1, plan0(e).start);
        check(count_act(a, Act::pit_hold) == 0 && t.take(e.pit_served(0)).empty() && e.view().fault);
    }
    // --- the last stage ---------------------------------------------------------------------------------------
    {
        auto run_to_end = [&](const sw::Data &d, Kind kind, bool retirements, Tracker &t) {
            sw::Settings st;
            st.retirements = retirements;
            const uint64_t seed = seed_where(d, tspec(kind, 30, 0, st), [](const Engine &e) {
                return n_planned(e) == 1 && plan0(e).start <= 15;
            });
            Engine e(d, tspec(kind, 30, seed, st));
            const int s = plan0(e).start;
            laps(e, t, 1, s + 5); // stages at s, s+2, s+4, s+6
            check(!t.on(d.faults[0].id + "/4") && t.retires == 0);
            auto a = laps(e, t, s + 6, s + 6);
            const std::string id = d.faults[0].id;
            // after the last stage the row changes nothing on the car; the engineer says it is too late (P2)
            const bool retired = t.retires > 0; // retirements on, or a dsq_if_ignored fault
            if (!retired) {
                check(e.view().no_fix && e.view().message.find(sw::kNoFix) != std::string::npos);
                auto ask = t.take(e.ask());
                check(ask.size() == 1 && ask[0].act == Act::message && ask[0].text.find(sw::kNoFix) != std::string::npos);
            }
            auto ra = t.take(e.row(d.faults[0].row, d.faults[0].fix_value));
            check(count_act(ra, Act::apply) == 0 && count_act(ra, Act::remove) == 0 && count_act(ra, Act::retire) == 0);
            if (retired) check(ra.empty());
            else check(ra.size() == 1 && ra[0].act == Act::message && ra[0].text == sw::kNoFix);
            laps(e, t, s + 7, 30);
            check(item0(e).retired == (t.retires == 1));
            t.take(e.finish());
            check(t.layers.empty());
            return a;
        };
        {
            Tracker t; // retirements on, race: retire
            auto a = run_to_end(one, Kind::race, true, t);
            check(find_act(a, Act::retire) && find_act(a, Act::retire)->car == 0 && !find_act(a, Act::apply, "brk/final"));
            check(t.retires == 1);
        }
        {
            Tracker t; // sprint too
            run_to_end(one, Kind::sprint, true, t);
            check(t.retires == 1);
        }
        {
            Tracker t; // retirements off: the big pace loss until the end
            auto a = run_to_end(one, Kind::race, false, t);
            check(!find_act(a, Act::retire) && find_act(a, Act::apply, "brk/final") && find_act(a, Act::apply, "brk/4"));
            const Action *st = find_act(a, Act::status);
            check(st && st->tone == sw::tone_red);
        }
        sw::Fault dsq = tfault("flow", Row::ecu, sw::bit(Sys::flow_sensor));
        dsq.dsq_if_ignored = true;
        const sw::Data dd = tdata({dsq});
        {
            Tracker t; // dsq_if_ignored: retire even with retirements off (the 2014 rule)
            run_to_end(dd, Kind::race, false, t);
            check(t.retires == 1 && !t.on("flow/final"));
        }
        {
            Tracker t; // ... but never in qualifying
            sw::Settings st;
            const uint64_t seed = seed_where(dd, tspec(Kind::qualifying, 10, 0, st), [](const Engine &e) {
                return n_planned(e) == 1;
            });
            t = simulate(dd, tspec(Kind::qualifying, 10, seed, st), 0);
            check(t.retires == 0);
        }
        // the debrief of a retirement
        Tracker t;
        run_to_end(one, Kind::race, true, t);
    }
    // --- hints: the setting's level; ask() raises it one level and is recorded ---------------------------------
    {
        sw::Settings blind;
        blind.hints = sw::Hints::blind;
        const uint64_t seed = brk_seed(blind);
        Engine e(one, tspec(Kind::race, 30, seed, blind));
        const int s = plan0(e).start;
        Tracker t;
        check(message_is(t.take(e.ask()), "All systems look normal.") && e.debrief().items.empty());
        auto a = laps(e, t, 1, s);
        check(message_is(a, "brk blind") && e.view().message == "brk blind");
        a = t.take(e.ask());
        check(message_is(a, "brk hint") && e.view().message == "brk hint" && item0(e).asked);
        a = t.take(e.ask());
        check(message_is(a, "brk eng"));
        a = t.take(e.ask()); // already the engineer's procedure: repeated, no extra cost
        check(message_is(a, "brk eng"));
        // a later stage keeps the asked level
        a = laps(e, t, s + 1, s + 2);
        check(message_is(a, "brk stage 2 brk eng"));
        t.take(e.row(Row::brake, 1));
        t.take(e.finish());
        check(e.debrief().score == 100 - 5 * 2 - 8 * 2);
    }
    {
        sw::Settings eng;
        eng.hints = sw::Hints::engineer;
        const uint64_t seed = brk_seed(eng);
        Engine e(one, tspec(Kind::race, 30, seed, eng));
        Tracker t;
        auto a = laps(e, t, 1, plan0(e).start);
        check(message_is(a, "brk stage 1 brk eng"));
        a = t.take(e.ask());
        check(message_is(a, "brk stage 1 brk eng") && !item0(e).asked);
        t.take(e.finish());
        check(e.debrief().score == 100 - 30);
    }
    // --- Task 9: the team's trust moves the hint level (>= 70 one level clearer, <= 30 one level poorer, within
    // engineer..blind; -1 is not career mode); ASK ENGINEER still raises it one level on top -------------------------
    {
        // the opening line of the fault for a hints setting and a trust; "" when no brk fault starts
        auto opening = [&](sw::Hints h, int trust, int asks = 0) {
            sw::Settings st;
            st.hints = h;
            st.trust = trust;
            st.rivals = false;
            const uint64_t seed = brk_seed(st);
            Engine e(one, tspec(Kind::race, 30, seed, st));
            Tracker t;
            auto a = laps(e, t, 1, plan0(e).start);
            const Action *m = find_act(a, Act::message);
            std::string out = m ? m->text : "";
            for (int i = 0; i < asks; ++i) {
                a = t.take(e.ask());
                m = find_act(a, Act::message);
                out = m ? m->text : "";
            }
            return out;
        };
        check(opening(sw::Hints::hint, -1) == "brk hint");               // not career mode: the setting
        check(opening(sw::Hints::hint, 50) == "brk hint");
        check(opening(sw::Hints::hint, 69) == "brk hint");
        check(opening(sw::Hints::hint, 70) == "brk stage 1 brk eng");    // >= 70: one level clearer
        check(opening(sw::Hints::hint, 100) == "brk stage 1 brk eng");
        check(opening(sw::Hints::blind, 70) == "brk hint");
        check(opening(sw::Hints::engineer, 90) == "brk stage 1 brk eng"); // never above Engineer
        check(opening(sw::Hints::hint, 31) == "brk hint");
        check(opening(sw::Hints::hint, 30) == "brk blind");              // <= 30: one level poorer
        check(opening(sw::Hints::hint, 0) == "brk blind");
        check(opening(sw::Hints::engineer, 30) == "brk hint");
        check(opening(sw::Hints::blind, 10) == "brk blind");             // never below Blind
        // ASK ENGINEER raises the shifted level one on top
        check(opening(sw::Hints::blind, 10, 1) == "brk hint");
        check(opening(sw::Hints::blind, 10, 2) == "brk eng");
        check(opening(sw::Hints::hint, 30, 1) == "brk hint");
        check(opening(sw::Hints::blind, 70, 1) == "brk eng");
        // at the engineer's level already (trust >= 70 on Hint): asking is free and not recorded
        {
            sw::Settings st;
            st.trust = 75;
            st.rivals = false;
            Engine e(one, tspec(Kind::race, 30, brk_seed(st), st));
            Tracker t;
            laps(e, t, 1, plan0(e).start);
            check(message_is(t.take(e.ask()), "brk stage 1 brk eng") && !item0(e).asked);
        }
    }
    // --- the score, all of it -----------------------------------------------------------------------------------
    {
        sw::Settings blind;
        blind.hints = sw::Hints::blind;
        const uint64_t seed = brk_seed(blind);
        Engine e(one, tspec(Kind::race, 30, seed, blind));
        const int s = plan0(e).start;
        Tracker t;
        laps(e, t, 1, s);
        t.take(e.ask());                // -8
        t.take(e.row(Row::brake, 3));   // -10, stage 2
        t.take(e.row(Row::cooling, 1)); // -3
        laps(e, t, s + 1, s + 1);
        t.take(e.row(Row::brake, 1)); // fixed 1 lap after it started: -5
        laps(e, t, s + 2, s + 4);     // safe at s+3, one lap paying after: -2
        t.take(e.row(Row::brake, 0));
        laps(e, t, s + 5, 30);
        t.take(e.finish());
        const sw::Debrief &d = e.debrief();
        check(d.items.size() == 1 && d.items[0].laps_to_fix == 1 && d.items[0].wrong == 1 && d.items[0].asked &&
              d.items[0].cost_laps_after_safe == 1 && d.unrelated_touches == 1);
        check(d.score == 100 - 8 - 10 - 3 - 5 - 2);
        check(t.layers.empty());
    }
    // --- finish(): nothing stays on; later calls do nothing ----------------------------------------------------
    {
        const uint64_t seed = brk_seed({});
        Engine e(one, tspec(Kind::race, 30, seed));
        Tracker t;
        laps(e, t, 1, plan0(e).start + 2);
        check(!t.layers.empty());
        t.take(e.finish());
        check(t.layers.empty() && t.unknown_removes == 0);
        check(t.take(e.finish()).empty() && t.take(e.progress(0, 29, 0)).empty() && t.take(e.row(Row::brake, 1)).empty());
        check(t.take(e.ask()).empty() && t.take(e.pit_served(0)).empty());
    }
    // --- several faults: never two at once, each on its own row ------------------------------------------------
    {
        sw::Settings many;
        many.frequency = sw::Freq::many;
        many.retirements = true;
        bool overlap = false;
        int multi = 0;
        for (uint64_t seed = 1; seed <= 600; ++seed) {
            Engine e(four, tspec(Kind::race, 50, seed, many));
            if (n_planned(e) < 2) continue;
            multi++;
            Tracker t;
            for (int lap = 1; lap <= 51; ++lap) {
                t.take(e.progress(0, lap, 0));
                int active = 0;
                for (const auto &[k, v] : t.layers) {
                    const size_t slash = k.find('/');
                    const std::string tail = k.substr(slash + 1);
                    if (tail == "1" || tail == "2" || tail == "3") active++;
                }
                if (active > 1) overlap = true;
                const sw::EngineView v = e.view(); // fix whatever is active straight away
                if (v.fault && v.stage < v.stages)
                    for (const sw::Fault &f : four.faults)
                        if (f.name == v.name) t.take(e.row(f.row, f.fix_value));
            }
            t.take(e.finish());
            if (!t.layers.empty()) std::printf("FALLO: seed %llu leaves layers\n", (unsigned long long)seed), failures++;
        }
        check(multi > 50 && !overlap);
    }
    // --- whole sessions with random inputs: determinism, allowed fields, nothing left on ----------------------
    {
        const sw::Data real = real_data();
        int bad = 0, unknown = 0, left = 0, ai_off = 0, ai_on = 0, quali_retires = 0, quali_ai = 0,
            sessions_with_actions = 0, ai_retires_off = 0, ai_retires_on = 0, player_moved = 0, rival_on_player = 0;
        for (uint64_t seed = 1; seed <= 1500; ++seed) {
            sw::Settings st;
            st.frequency = (sw::Freq)(seed % 3);
            st.hints = (sw::Hints)((seed / 3) % 3);
            st.retirements = (seed / 9) % 2;
            st.trust = (int)(seed % 5) * 25 - 1;
            st.rivals = (seed / 18) % 2 == 0;
            const Kind kind = (Kind)(seed % 3);
            const sb::Era eras[] = {sb::Era::v8_2008, sb::Era::hybrid_2014, sb::Era::ground_2022, sb::Era::hybrid_2025,
                                    sb::Era::unknown};
            const sw::SessionSpec s = tgrid(kind, 3 + (int)(seed % 40), seed, st, 5, eras[seed % 5]);
            const Tracker t = simulate(real, s, seed * 7);
            bad += t.bad_fields;
            unknown += t.unknown_removes;
            left += (int)t.layers.size();
            (st.rivals ? ai_on : ai_off) += t.ai_actions;
            (st.retirements ? ai_retires_on : ai_retires_off) += t.ai_retires;
            if (kind == Kind::qualifying) quali_retires += t.retires, quali_ai += t.ai_actions;
            if (!t.all.empty()) sessions_with_actions++;
            for (const Action &x : t.all)
                if (x.car == 0 && (x.act == Act::rival_notice || x.key.find("/rival") != std::string::npos))
                    rival_on_player++;
            if (seed % 50 == 0) check(serial(t.all) == serial(simulate(real, s, seed * 7).all)); // same seed, same actions
            // the player's session is the same with the rivals on or off
            sw::SessionSpec flip = s;
            flip.settings.rivals = !st.rivals;
            if (serial(of_car(t.all, 0)) != serial(of_car(simulate(real, flip, seed * 7).all, 0))) player_moved++;
        }
        check(bad == 0);
        check(unknown == 0);
        check(left == 0); // the AI cars' layers too
        check(ai_off == 0 && ai_on > 0);
        check(ai_retires_off == 0 && ai_retires_on > 0);
        check(quali_retires == 0 && quali_ai == 0);
        check(rival_on_player == 0 && player_moved == 0);
        check(sessions_with_actions > 500);
        // and another seed gives another session
        const sw::SessionSpec a = tspec(Kind::race, 40, 11), b = tspec(Kind::race, 40, 12);
        check(serial(simulate(real, a, 1).all) != serial(simulate(real, b, 1).all) ||
              Engine(real, a).planned().size() + Engine(real, b).planned().size() == 0);
    }
}

// The player's actions over 300 whole sessions of a 5-AI grid with rivals on, as one hash. kPlayerDigest is what the
// engine gave before Task 7 (no rival faults at all): adding the rivals must not change a single player action.
// Task 9 moved it on purpose: the sessions run with trust 24/74/99, whose engineer lines are now one hint level
// poorer/clearer (Ruling 3). Before Task 9: 0x40f70ee67ec5a065 (the same engine with the trust shift left out).
// 20 Dec, after the first game test, moved on purpose again: a fault starts at stage 2 at the latest (P1) and the
// engineer says when it is past saving (P2). Before: 0x5f562b6b68b7b780.
// 24 Dec, moved on purpose: the signs before nine faults. kNoSigns is the same sessions with the signs taken out of the
// catalogue: what 0.1.1 gave (0xf1968d2d60413301), but for the faults that found their row already on their fix
// (Act::row_value: 17 of the 300 sessions; 0x84caa0884ebc7647) and then for the words, rewritten to be said. The voice
// itself moved nothing: with the old words both stayed as they were (0x1774904b93811109 with the signs).
// 24 Dec, the final review, on purpose: the finish line of a race (tick N) is no longer a lap where faults get worse.
// Before: 0x305b23ee64b04c11 and 0x55666ebcaac84b7b. Without that tick, 3000 sessions gave the same as before it.
constexpr uint64_t kPlayerDigest = 0x89260def06e1c876ull;
constexpr uint64_t kNoSigns = 0x20a08da807756d60ull;
uint64_t player_digest(const sw::Data &real)
{
    uint64_t h = 0;
    for (uint64_t seed = 1; seed <= 300; ++seed) {
        sw::Settings st;
        st.frequency = (sw::Freq)(seed % 3);
        st.hints = (sw::Hints)((seed / 3) % 3);
        st.retirements = (seed / 9) % 2;
        st.trust = (int)(seed % 5) * 25 - 1;
        const Kind kind = (Kind)(seed % 3);
        const sb::Era eras[] = {sb::Era::v8_2008, sb::Era::hybrid_2014, sb::Era::ground_2022, sb::Era::hybrid_2025,
                                sb::Era::unknown};
        const Tracker t = simulate(real, tgrid(kind, 3 + (int)(seed % 40), seed, st, 5, eras[seed % 5]), seed * 7);
        h = h * 31 + fnv(serial(of_car(t.all, 0)));
    }
    return h;
}

int n_rival(const Engine &e)
{
    int n = 0;
    for (const sw::Planned &p : e.planned())
        if (p.car != 0) n++;
    return n;
}

const sw::Planned *rival_plan(const Engine &e)
{
    for (const sw::Planned &p : e.planned())
        if (p.car != 0) return &p;
    return nullptr;
}

// The first AI car's plan; a dummy one (and a failure) when there is none.
const sw::Planned &rival0(const Engine &e)
{
    static const sw::Planned dummy{1, "", 5, 0, {0, 2, 2, 2}};
    if (const sw::Planned *p = rival_plan(e)) return *p;
    std::printf("FALLO: no rival planned\n");
    failures++;
    return dummy;
}

const Action *find_car_act(const std::vector<Action> &a, Act k, int car)
{
    for (const Action &x : a)
        if (x.act == k && x.car == car) return &x;
    return nullptr;
}

// Task 7: the rivals' faults.
void rival_tests()
{
    using sw::Row;
    using sw::Sys;
    const std::string dot = "\xC2\xB7";
    auto paced = [](sw::Fault f, float pace) {
        f.rival_pace = pace;
        return f;
    };
    const sw::Data four = tdata({paced(tfault("brk", Row::brake, sw::bit(Sys::bbw)), 0.6f),
                                 paced(tfault("nrg", Row::energy, sw::bit(Sys::ers)), 1.2f),
                                 paced(tfault("ecu", Row::ecu, sw::bit(Sys::sensors)), 0.5f),
                                 paced(tfault("col", Row::cooling, sw::bit(Sys::engine)), 0.7f)});
    const sw::Data one = tdata({paced(tfault("brk", Row::brake, sw::bit(Sys::bbw)), 0.6f)});
    const sw::Data real = real_data();

    // --- the player's draw does not move: same actions as before Task 7 -----------------------------------------
    {
        const uint64_t d = player_digest(real);
        if (d != kPlayerDigest) std::printf("  player digest %016llx\n", (unsigned long long)d);
        check(d == kPlayerDigest);
        sw::Data still = real;
        for (sw::Fault &f : still.faults) f.warning.reset();
        const uint64_t n = player_digest(still);
        if (n != kNoSigns) std::printf("  no-signs digest %016llx\n", (unsigned long long)n);
        check(n == kNoSigns);
    }

    // --- how many: 0-3 per session in Normal, scaled like the player --------------------------------------------
    {
        auto histogram = [&](const sw::Data &d, Kind kind, sw::Settings st, int out[6]) {
            for (int i = 0; i < 6; ++i) out[i] = 0;
            for (uint64_t seed = 1; seed <= 20000; ++seed) out[std::min(5, n_rival(Engine(d, tgrid(kind, 50, seed, st))))]++;
        };
        auto close_to = [](int count, double p, double tol) { return std::fabs(count / 20000.0 - p) <= tol; };
        auto mean = [](const int h[6]) { return (h[1] + 2.0 * h[2] + 3.0 * h[3] + 4.0 * h[4] + 5.0 * h[5]) / 20000.0; };
        int h[6];
        histogram(four, Kind::race, {}, h); // Normal: 0-3, P 0.25/0.40/0.25/0.10
        check(close_to(h[0], 0.25, 0.015) && close_to(h[1], 0.40, 0.015) && close_to(h[2], 0.25, 0.015) &&
              close_to(h[3], 0.10, 0.01) && h[4] == 0 && h[5] == 0);
        const double normal_mean = mean(h);
        sw::Settings few, many;
        few.frequency = sw::Freq::few; // half as likely, at most 1
        many.frequency = sw::Freq::many; // up to 4
        histogram(four, Kind::race, few, h);
        check(close_to(h[1], 0.375, 0.015) && h[2] == 0);
        histogram(four, Kind::race, many, h);
        check(h[4] > 0 && h[5] == 0 && mean(h) > normal_mean + 0.4);
        histogram(four, Kind::sprint, many, h); // sprint: at most 1, like the player
        check(h[1] > 0 && h[2] == 0);
        histogram(four, Kind::qualifying, many, h); // qualifying: the rivals get none
        check(h[0] == 20000);
        histogram(four, Kind::other, many, h);
        check(h[0] == 20000);
        histogram(tdata(four.faults, 1.2f), Kind::race, {}, h); // x the era's reliability
        check(std::fabs(mean(h) - normal_mean * 1.2) < 0.04);
        sw::Settings lo;
        lo.trust = 20; // the team's trust is the player's: it does not move the rivals
        histogram(four, Kind::race, lo, h);
        check(std::fabs(mean(h) - normal_mean) < 1e-9);
        // never two faults on one AI car, and a fault on an AI car only once per session
        bool twice = false;
        for (uint64_t seed = 1; seed <= 3000; ++seed) {
            Engine e(four, tgrid(Kind::race, 50, seed, many));
            std::set<int> cars;
            for (const sw::Planned &p : e.planned())
                if (p.car != 0 && !cars.insert(p.car).second) twice = true;
        }
        check(!twice);
        // a grid of one AI car still gets at most one
        int one_car_max = 0;
        for (uint64_t seed = 1; seed <= 3000; ++seed)
            one_car_max = std::max(one_car_max, n_rival(Engine(four, tgrid(Kind::race, 50, seed, many, 1))));
        check(one_car_max == 1);
    }

    // --- rivals off: nothing is ever drawn for, or done to, an AI car ------------------------------------------
    {
        sw::Settings off;
        off.rivals = false;
        off.frequency = sw::Freq::many;
        off.retirements = true;
        int planned = 0, ai = 0;
        for (uint64_t seed = 1; seed <= 400; ++seed) {
            planned += n_rival(Engine(four, tgrid(Kind::race, 30, seed, off, 5)));
            ai += simulate(four, tgrid(Kind::race, 30, seed, off, 5), seed).ai_actions;
        }
        check(planned == 0 && ai == 0);
    }

    // --- which: the AI car's own era and systems, Ruling 6, never a fault with no rival_pace ------------------
    {
        sw::Settings many;
        many.frequency = sw::Freq::many;
        bool nrg = false, other_era = false, unpaced = false;
        const sw::Data mixed = tdata({paced(tfault("brk", Row::brake, sw::bit(Sys::bbw)), 0.6f),
                                      tfault("zero", Row::ecu, sw::bit(Sys::sensors))}); // rival_pace 0
        for (uint64_t seed = 1; seed <= 3000; ++seed) {
            for (const sw::Planned &p : Engine(four, tgrid(Kind::race, 50, seed, many, 19, sb::Era::hybrid_2014,
                                                           kAllSystems & ~sw::bit(Sys::ers))).planned())
                if (p.fault == "nrg") nrg = true;
            if (n_rival(Engine(four, tgrid(Kind::race, 50, seed, many, 19, sb::Era::v8_2008)))) other_era = true;
            for (const sw::Planned &p : Engine(mixed, tgrid(Kind::race, 50, seed, many)).planned())
                if (p.car != 0 && p.fault == "zero") unpaced = true;
        }
        check(!nrg && !other_era && !unpaced);
        bool unknown_bad = false, saw_unknown = false, ers_bad = false;
        const uint32_t no_ers = kAllSystems & ~(sw::bit(Sys::ers) | sw::bit(Sys::kers) | sw::bit(Sys::mguh));
        for (uint64_t seed = 1; seed <= 1500; ++seed) {
            for (const sw::Planned &p : Engine(real, tgrid(Kind::race, 50, seed, many, 19, sb::Era::unknown)).planned()) {
                if (p.car == 0) continue;
                saw_unknown = true;
                const sw::Fault *f = fault_by_id(real, p.fault);
                if (!f || f->needs == 0 || (f->needs & ~kCommon)) unknown_bad = true;
            }
            for (const sw::Planned &p :
                 Engine(real, tgrid(Kind::race, 50, seed, many, 19, sb::Era::hybrid_2025, no_ers)).planned()) {
                const sw::Fault *f = fault_by_id(real, p.fault);
                if (f && (f->needs & (sw::bit(Sys::ers) | sw::bit(Sys::kers) | sw::bit(Sys::mguh)))) ers_bad = true;
            }
        }
        check(saw_unknown && !unknown_bad && !ers_bad);
    }

    // --- the notice texts and the pace ------------------------------------------------------------------------
    {
        check(sw::rival_issue_text("VER", 0.8f) == "ISSUE " + dot + " VER " + dot + " -0.8 S/LAP");
        check(sw::rival_issue_text("ALO", 1.0f) == "ISSUE " + dot + " ALO " + dot + " -1.0 S/LAP");
        sw::Fault mguk = tfault("mguk", Row::energy, sw::bit(Sys::ers));
        check(sw::rival_retired_text("ALO", mguk) == "RETIRED " + dot + " ALO " + dot + " MGU-K");
        sw::Fault porp = tfault("porpoising_long", Row::strat, 0); // no needs: the fault's name, 10 columns
        check(sw::rival_retired_text("HAM", porp) == "RETIRED " + dot + " HAM " + dot + " PORPOISING");
        check(sw::rival_retired_text("HAM", tfault("x", Row::ecu, sw::bit(Sys::fuel) | sw::bit(Sys::refuel))) ==
              "RETIRED " + dot + " HAM " + dot + " REFUEL"); // the most specific system it needs
        check(std::fabs(sw::rival_scale(0.6f) - 0.94f) < 1e-6f && std::fabs(sw::rival_scale(1.2f) - 0.88f) < 1e-6f);
        check(std::fabs(sw::rival_scale(5.0f) - 0.80f) < 1e-6f && std::fabs(sw::rival_scale(0.05f) - 0.99f) < 1e-6f);
    }

    // --- one rival fault: the pace loss and the notice, then it recovers (retirements off) ---------------------
    const auto rival_seed = [&](Kind kind, sw::Settings st, bool retires = false) {
        return seed_where(one, tgrid(kind, 30, 0, st, 1), [retires](const Engine &e) {
            const sw::Planned *p = rival_plan(e);
            return n_planned(e) == 0 && p && p->start >= 5 && p->start <= 15 && p->retires == retires;
        });
    };
    {
        const uint64_t seed = rival_seed(Kind::race, {});
        Engine e(one, tgrid(Kind::race, 30, seed, {}, 1));
        const sw::Planned p = rival0(e);
        check(p.car == 1 && p.fault == "brk" && p.after == std::vector<int>{0, 2, 2, 2} && p.first_stage == 0);
        Tracker t;
        for (int lap = 1; lap < p.start; ++lap) check(t.take(e.progress(1, lap, 0)).empty());
        auto a = t.take(e.progress(1, p.start, 0));
        const Action *ap = find_act(a, Act::apply, "brk/rival");
        check(count_act(a, Act::apply) == 1 && ap && ap->car == 1 && ap->effect.field == "engine.power_scale" &&
              ap->effect.op == 'x' && std::fabs(ap->effect.value - 0.94f) < 1e-6f);
        const Action *n = find_act(a, Act::rival_notice);
        check(n && n->car == 1 && n->text == "ISSUE " + dot + " R01 " + dot + " -0.6 S/LAP");
        check(n && n->title == "R01 issue" && n->right == "\xE2\x88\x92" "0.6 s"); // the screen's pill
        check(a.size() == 2); // no status, message, row tone or pit hold: those are the player's
        check(!e.view().fault && e.view().name.empty() && e.debrief().items.empty());
        // the player's inputs do nothing to it
        check(t.take(e.row(Row::brake, 1)).empty() && t.take(e.pit_served(1)).empty());
        check(message_is(t.take(e.ask()), "All systems look normal."));
        check(t.on("brk/rival", 1));
        for (int lap = p.start + 1; lap < p.start + 6; ++lap) check(t.take(e.progress(1, lap, 0)).empty());
        a = t.take(e.progress(1, p.start + 6, 0)); // its last stage: it recovers
        check(find_act(a, Act::remove, "brk/rival") && a.size() == 1 && !t.on("brk/rival", 1) && t.retires == 0);
        for (int lap = p.start + 7; lap <= 31; ++lap) check(t.take(e.progress(1, lap, 0)).empty());
        check(t.take(e.finish()).empty() && t.layers.empty() && t.unknown_removes == 0);
        // the rival's fault is not in the player's debrief (the brake row change above is the player's own touch)
        check(e.debrief().items.empty() && e.debrief().unrelated_touches == 1 && e.debrief().score == 99);
    }
    // finish() in the middle takes the rival's layer off
    {
        const uint64_t seed = rival_seed(Kind::race, {});
        Engine e(one, tgrid(Kind::race, 30, seed, {}, 1));
        Tracker t;
        for (int lap = 1; lap <= rival0(e).start + 1; ++lap) t.take(e.progress(1, lap, 0));
        check(t.on("brk/rival", 1));
        auto a = t.take(e.finish());
        check(find_act(a, Act::remove, "brk/rival") && t.layers.empty() && count_act(a, Act::pit_hold) == 0);
    }
    // --- retirements on: the last stage retires it when its draw says so (race and sprint; Ruling 9) -----------
    for (Kind kind : {Kind::race, Kind::sprint}) {
        sw::Settings st;
        st.retirements = true;
        const uint64_t seed = rival_seed(kind, st, true);
        Engine e(one, tgrid(kind, 30, seed, st, 1));
        const sw::Planned p = rival0(e);
        Tracker t;
        for (int lap = 1; lap < p.start + 6; ++lap) t.take(e.progress(1, lap, 0));
        check(t.retires == 0 && t.on("brk/rival", 1));
        auto a = t.take(e.progress(1, p.start + 6, 0));
        const Action *r = find_car_act(a, Act::retire, 1);
        const Action *n = find_act(a, Act::rival_notice);
        check(r && n && n->car == 1 && n->text == "RETIRED " + dot + " R01 " + dot + " BBW");
        check(n && n->title == "R01 out" && n->right == "BRK"); // the screen's pill: the fault's tag
        check(find_act(a, Act::remove, "brk/rival") && t.layers.empty());
        check(!find_act(a, Act::status) && !find_act(a, Act::message));
        for (int lap = p.start + 7; lap <= 31; ++lap) check(t.take(e.progress(1, lap, 0)).empty()); // out
        check(t.take(e.finish()).empty() && t.retires == 1);
        check(e.debrief().items.empty());
    }
    // ... and when it does not, the car recovers even with retirements on
    {
        sw::Settings st;
        st.retirements = true;
        const uint64_t seed = rival_seed(Kind::race, st, false);
        Engine e(one, tgrid(Kind::race, 30, seed, st, 1));
        const sw::Planned p = rival0(e);
        Tracker t;
        for (int lap = 1; lap < p.start + 6; ++lap) t.take(e.progress(1, lap, 0));
        check(t.on("brk/rival", 1));
        auto a = t.take(e.progress(1, p.start + 6, 0));
        check(find_act(a, Act::remove, "brk/rival") && a.size() == 1 && t.retires == 0 && t.layers.empty());
    }
    // Ruling 9: with retirements on, 40 % of the rival faults retire the car; off, none; the start does not move
    {
        sw::Settings on, off;
        on.retirements = true;
        int faults = 0, retiring = 0, moved = 0, off_retiring = 0;
        for (uint64_t seed = 1; seed <= 20000; ++seed) {
            const Engine a(four, tgrid(Kind::race, 50, seed, on)), b(four, tgrid(Kind::race, 50, seed, off));
            for (const sw::Planned &p : a.planned())
                if (p.car != 0) faults++, retiring += p.retires;
            for (const sw::Planned &p : b.planned()) off_retiring += p.car != 0 && p.retires;
            if (a.planned().size() != b.planned().size()) moved++;
            else
                for (size_t i = 0; i < a.planned().size(); ++i)
                    if (a.planned()[i].car != b.planned()[i].car || a.planned()[i].start != b.planned()[i].start ||
                        a.planned()[i].fault != b.planned()[i].fault)
                        moved++;
        }
        check(faults > 10000 && std::fabs(retiring / double(faults) - 0.4) < 0.015);
        check(off_retiring == 0 && moved == 0);
        // what actually happens: the retirements over the rival faults that started, shipped catalogue
        sw::Settings many;
        many.frequency = sw::Freq::many;
        many.retirements = true;
        int started = 0, retired = 0;
        for (uint64_t seed = 1; seed <= 1500; ++seed) {
            const Tracker t = simulate(real, tgrid(Kind::race, 30, seed, many, 19), seed);
            for (const Action &x : t.all)
                if (x.act == Act::rival_notice && x.text.rfind("ISSUE", 0) == 0) started++;
            retired += t.ai_retires;
        }
        check(started > 1000 && std::fabs(retired / double(started) - 0.4) < 0.05);
        // qualifying: never (no rival faults at all)
        int quali = 0;
        for (uint64_t seed = 1; seed <= 2000; ++seed) quali += n_rival(Engine(four, tgrid(Kind::qualifying, 10, seed, many)));
        check(quali == 0);
    }
    // a dsq_if_ignored fault does not retire a rival with retirements off (that rule is the player's)
    {
        sw::Fault f = paced(tfault("flow", Row::ecu, sw::bit(Sys::flow_sensor)), 0.3f);
        f.dsq_if_ignored = true;
        const sw::Data dd = tdata({f});
        int retires = 0, ai = 0;
        sw::Settings many;
        many.frequency = sw::Freq::many;
        for (uint64_t seed = 1; seed <= 400; ++seed) {
            const Tracker t = simulate(dd, tgrid(Kind::race, 30, seed, many, 5), seed);
            retires += t.ai_retires;
            ai += t.ai_actions;
        }
        check(ai > 0 && retires == 0);
    }
    // split screen: a second human (not the player) never gets a rival fault; the AI cars still do
    {
        sw::Settings many;
        many.frequency = sw::Freq::many;
        int human_plans = 0, ai_plans = 0;
        for (uint64_t seed = 1; seed <= 2000; ++seed) {
            sw::SessionSpec s = tgrid(Kind::race, 30, seed, many, 3);
            s.cars[1].human = true;
            Engine e(four, s);
            for (const sw::Planned &p : e.planned()) {
                if (p.car == 1) human_plans++;
                else if (p.car != 0) ai_plans++;
            }
        }
        check(human_plans == 0 && ai_plans > 100);
        int only_human = 0; // the only other car is a human: no rival at all
        for (uint64_t seed = 1; seed <= 2000; ++seed) {
            sw::SessionSpec s = tgrid(Kind::race, 30, seed, many, 1);
            s.cars[1].human = true;
            only_human += n_rival(Engine(four, s));
        }
        check(only_human == 0);
    }
    // a car with no code is "CAR<n>"
    {
        sw::SessionSpec s = tgrid(Kind::race, 30, 0, {}, 1);
        s.cars[1].code.clear();
        s.cars[1].car = 7;
        const uint64_t seed = seed_where(one, s, [](const Engine &e) { return rival_plan(e) != nullptr; });
        s.seed = seed;
        Engine e(one, s);
        Tracker t;
        std::string text;
        for (int lap = 1; lap <= 31 && text.empty(); ++lap) {
            const std::vector<Action> a = t.take(e.progress(7, lap, 0));
            if (const Action *n = find_act(a, Act::rival_notice)) text = n->text;
        }
        check(text == "ISSUE " + dot + " CAR7 " + dot + " -0.6 S/LAP");
    }
    // the shipped catalogue, a 5-lap race: rival faults fit, and come off
    {
        sw::Settings many;
        many.frequency = sw::Freq::many;
        int with = 0, left = 0;
        for (uint64_t seed = 1; seed <= 500; ++seed) {
            const Tracker t = simulate(real, tgrid(Kind::race, 5, seed, many, 19), seed);
            if (t.ai_actions) with++;
            left += (int)t.layers.size();
        }
        check(with > 100 && left == 0);
    }
}
} // namespace

int main()
{
    std::setvbuf(stdout, nullptr, _IONBF, 0); // a crash still shows the failures before it
    check(sb::year_from_id("swofty.swofty-seasons-2014/mercedes") == 2014);
    check(sb::year_from_id("swofty.swofty-seasons-2009-real/v8_ferrari") == 2009);
    check(sb::year_from_id("msyeett.classic-seasons-2015/sw15_ferrari") == 2015);
    check(sb::year_from_id("bydanix.f1-2010-season/redbull") == 2010);
    check(sb::year_from_id("swofty.classic-seasons-2009/ferrari") == 2009);
    check(sb::year_from_id("msyeett.classic-seasons-2012/sw12_mclaren") == 2012);
    check(sb::year_from_id("game/mercedes") == 0 && sb::year_from_id("") == 0);
    check(sb::detect_era({"swofty.swofty-seasons-2009/mclaren", 0, 0, 0}).era == sb::Era::kers_2009);
    check(!sb::detect_era({"swofty.swofty-seasons-2009/mclaren", 0, 0, 0}).has_kers_or_ers);
    check(sb::detect_era({"swofty.swofty-seasons-2009/ferrari", 60000, 0, 400000}).has_kers_or_ers);
    check(sb::detect_era({"", 126300, 0.95f, 4e6}).era == sb::Era::hybrid_2025);
    check(sb::detect_era({"", 350000, 0, 1.3e7}).era == sb::Era::active_2026);
    check(sb::detect_era({"", 0, 0, 0}).era == sb::Era::v8_2008 && sb::detect_era({"", 0, 0, 0}).year == 0);
    check(sb::detect_era({"", -1, -1, -1}).era == sb::Era::unknown);
    check(std::string(sb::detect_era({"swofty.swofty-seasons-2022/redbull", 120000, 0.95f, 4e6}).source) == "id");

    check(sb::detect_era({"foo.classic-2006/x", 0, 0, 0}).era == sb::Era::v8_2008);
    check(std::string(sb::detect_era({"foo.classic-2006/x", 0, 0, 0}).source) == "ers");
    check(sb::detect_era({"foo.classic-2006/x", 0, 0, 0}).year == 0);
    check(sb::detect_era({"foo.classic-2006/x", 126300, 0.95f, 4e6}).era == sb::Era::hybrid_2025);
    check(sb::year_from_id("swofty.swofty-seasons-2014/car_1234") == 2014);
    check(sb::year_from_id("game/car_1234") == 0);
    check(sb::year_from_id("sw14_mercedes") == 2014);
    check(sb::year_from_id("foo.bar-20145/x") == 0);
    // 18 Dec, first in-game run: KERS with no MGU-H (60 kW, 400 kJ) is the 2009-2013 KERS, not "unknown"
    check(sb::detect_era({"", 60000, 0, 400000}).era == sb::Era::kers_drs_2011);
    check(std::string(sb::detect_era({"", 60000, 0, 400000}).source) == "ers");
    // the session's content id gives the season when the car's vehicle id does not
    {
        sb::CarFacts f{"", -1, -1, -1, "swofty.swofty-seasons-2009/sw_2009"};
        check(sb::detect_era(f).era == sb::Era::kers_2009 && sb::detect_era(f).year == 2009);
        check(std::string(sb::detect_era(f).source) == "content");
        sb::CarFacts g{"swofty.swofty-seasons-2014/mercedes", 120000, 0.95f, 4e6, "swofty.swofty-seasons-2009/sw_2009"};
        check(sb::detect_era(g).era == sb::Era::hybrid_2014 && std::string(sb::detect_era(g).source) == "id");
        sb::CarFacts h{"", 126300, 0.95f, 4e6, "game/f1_2025"};
        check(sb::detect_era(h).era == sb::Era::hybrid_2025 && std::string(sb::detect_era(h).source) == "ers");
    }
    // a grid where some cars have KERS and others none is 2009 (2010: nobody, 2011-2013: everybody)
    {
        sb::CarFacts kers{"", 60000, 0, 400000}, none{"", -1, -1, -1}, zero{"", 0, 0, 0}, hyb{"", 126300, 0.95f, 4e6};
        check(sb::grid_era({kers, none, kers}) == sb::Era::kers_2009);
        check(sb::grid_era({kers, zero}) == sb::Era::kers_2009);
        check(sb::grid_era({kers, kers}) == sb::Era::unknown);
        check(sb::grid_era({none, none}) == sb::Era::unknown);
        check(sb::grid_era({hyb, none}) == sb::Era::unknown);
        check(sb::grid_era({}) == sb::Era::unknown);
    }

    // era names both ways
    for (sb::Era e : {sb::Era::v8_2008, sb::Era::kers_2009, sb::Era::v8_2010, sb::Era::kers_drs_2011,
                      sb::Era::hybrid_2014, sb::Era::ground_2022, sb::Era::hybrid_2025, sb::Era::active_2026})
        check(sb::era_from_name(sb::era_name(e)) == e);
    check(sb::era_from_name("unknown") == sb::Era::unknown && sb::era_from_name("hybrid_2099") == sb::Era::unknown);
    check(sb::era_from_name("") == sb::Era::unknown && sb::era_from_name("HYBRID_2014") == sb::Era::unknown);

    data_tests();
    engine_tests();
    rival_tests();

    std::printf("engine_test: %d fallos\n", failures);
    return failures ? 1 : 0;
}
