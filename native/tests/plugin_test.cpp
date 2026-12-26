// SWITCHBOARD's game layer tests (Tasks 4-5): the pure game logic (src/game.cpp) driven with a fake GameIo (Ruling 4:
// the SDK fakes cannot drive cars::live layers or sessions on the host), the real Engine and the real data.
// Prints "plugin_test: N fallos"; exit code 1 on failures.
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <map>
#include <set>
#include <sstream>
#include <string>
#include <vector>

#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#include "../src/data.hpp"
#include "../src/debrief.hpp"
#include "../src/draw.hpp"
#include "../src/engine.hpp"
#include "../src/era.hpp"
#include "../src/game.hpp"
#include "../src/screen.hpp"
#include "../src/trust.hpp"
#include "../src/voice.hpp"
#include "swofty/json.hpp"

namespace {
int failures = 0;

void check_impl(bool ok, const char *what, int line)
{
    if (!ok) {
        failures++;
        std::printf("FALLO (linea %d): %s\n", line, what);
    }
}
} // namespace

#define check(...) check_impl((__VA_ARGS__), #__VA_ARGS__, __LINE__)

namespace {

using sw::Row;

std::string read_file(const std::filesystem::path &p)
{
    std::ifstream in(p, std::ios::binary);
    std::ostringstream ss;
    ss << in.rdbuf();
    return ss.str();
}

// switchboard\ (the exe is switchboard\native\build\plugin_test.exe)
std::filesystem::path addon_dir()
{
    wchar_t buf[MAX_PATH * 4] = {};
    GetModuleFileNameW(nullptr, buf, (DWORD)std::size(buf));
    return std::filesystem::path(buf).parent_path().parent_path().parent_path();
}

sw::Data real_data()
{
    // the files load_data() reads: eras, teams, then every faults/*.json
    std::vector<std::string> texts;
    const std::filesystem::path dir = addon_dir();
    texts.push_back(read_file(dir / sw::kDataEras));
    texts.push_back(read_file(dir / sw::kDataTeams));
    for (const auto &entry : std::filesystem::directory_iterator(dir / sw::kDataFaults))
        if (entry.path().extension() == ".json") texts.push_back(read_file(entry.path()));
    std::vector<std::string_view> views(texts.begin(), texts.end());
    std::vector<std::string> errors;
    sw::Data d = sw::load(views, errors);
    for (const std::string &e : errors) std::printf("data error: %s\n", e.c_str());
    check(errors.empty());
    return d;
}

std::string fmt_effect(const sw::EffectSpec &e)
{
    char b[96];
    std::snprintf(b, sizeof b, "%s %c %g", e.field.c_str(), e.op, double(e.value));
    return b;
}

// The fake game: records every call, keeps the layers on each car.
struct FakeIo : sw::GameIo {
    std::map<std::pair<int, std::string>, std::vector<sw::EffectSpec>> on; // (car, key) -> fields on the car
    std::vector<std::string> history;                                      // "apply c key f op v" / "remove c key"
    std::string text[sw::row_count];
    int tone[sw::row_count] = {};
    int value[sw::row_count] = {};
    int mfd_calls = 0;
    std::map<int, float> hold; // car -> armed seconds
    std::map<int, uint32_t> serves;
    std::vector<std::string> pit; // "set c s"
    std::vector<int> dsq;
    std::vector<std::string> radios;
    std::vector<std::vector<std::string>> clips; // of each radio call
    std::vector<uint32_t> cancelled;
    std::string radio_result = "ok"; // for a line with clips; without them it is ok
    uint32_t radio_id = 0;
    std::vector<std::string> logs;
    std::string apply_result = "ok";
    int hold_late = 0;   // the next this many pit holds (seconds > 0) answer "late" and do not arm
    int serves_reads = 0; // pit_serves calls
    bool echo = false;

    std::string layer_add(int car, const std::string &key, const sw::EffectSpec &e) override
    {
        if (apply_result != "ok") return apply_result;
        on[{car, key}].push_back(e);
        history.push_back("apply " + std::to_string(car) + " " + key + " " + fmt_effect(e));
        return "ok";
    }
    int layer_drop(int car, const std::string &key) override
    {
        auto it = on.find({car, key});
        if (it == on.end()) return 0;
        const int n = (int)it->second.size();
        on.erase(it);
        history.push_back("remove " + std::to_string(car) + " " + key);
        return n;
    }
    std::string row_value(Row r, int index) override
    {
        mfd_calls++;
        value[(int)r] = index;
        text[(int)r].clear(); // set_value ends a set_text
        return "ok";
    }
    std::string row_text(Row r, const std::string &t) override
    {
        mfd_calls++;
        text[(int)r] = t;
        return "ok";
    }
    std::string row_tone(Row r, int t) override
    {
        mfd_calls++;
        tone[(int)r] = t;
        return "ok";
    }
    std::string pit_hold_set(int car, float seconds) override
    {
        char b[48];
        std::snprintf(b, sizeof b, "set %d %g", car, double(seconds));
        pit.push_back(b);
        if (seconds > 0 && hold_late > 0) {
            hold_late--;
            return "late";
        }
        if (seconds > 0) hold[car] = seconds;
        else hold.erase(car);
        return "ok";
    }
    std::optional<uint32_t> pit_serves(int car) override
    {
        serves_reads++;
        return serves[car];
    }
    std::string disqualify(int car) override
    {
        dsq.push_back(car);
        return "ok";
    }
    sw::RadioPost radio(int, const std::string &t, const std::vector<std::string> &c) override
    {
        radios.push_back(t);
        clips.push_back(c);
        if (!c.empty() && radio_result != "ok") return {radio_result, 0};
        return {"ok", ++radio_id};
    }
    std::string radio_cancel(uint32_t id) override
    {
        cancelled.push_back(id);
        return "ok";
    }
    void log(const std::string &line) override
    {
        logs.push_back(line);
        if (echo) std::printf("  [switchboard] %s\n", line.c_str());
    }
    bool logged(std::string_view what) const
    {
        for (const std::string &l : logs)
            if (l.find(what) != std::string::npos) return true;
        return false;
    }
};

sw::CarInput car(int idx, bool player, const char *vehicle, float ers, float mguh, float limit, const char *code = "AAA")
{
    sw::CarInput c;
    c.car = idx;
    c.player = player;
    c.vehicle_id = vehicle;
    c.ers_max_deploy = ers;
    c.mguh_efficiency = mguh;
    c.deploy_limit = limit;
    c.code = code;
    return c;
}

// A 2014 grid: the player (car 0) and two AI cars.
sw::SessionInput race_input(int laps, int64_t start_time)
{
    sw::SessionInput in;
    in.kind = sw::Kind::race;
    in.laps = laps;
    in.content_id = "swofty.swofty-seasons-2014/sw_2014";
    in.track = "Monza";
    in.start_time = start_time;
    in.cars.push_back(car(0, true, "swofty.swofty-seasons-2014/mercedes", 120000, 0.95f, 4e6f, "HAM"));
    in.cars.push_back(car(1, false, "swofty.swofty-seasons-2014/ferrari", 120000, 0.95f, 4e6f, "ALO"));
    in.cars.push_back(car(2, false, "swofty.swofty-seasons-2014/redbull", 120000, 0.95f, 4e6f, "VET"));
    return in;
}

// The engine's own apply/remove lines, in the fake's format, for the same session and laps.
std::vector<std::string> engine_lines(const std::vector<sw::Action> &acts)
{
    std::vector<std::string> out;
    for (const sw::Action &a : acts) {
        if (a.act == sw::Act::apply)
            out.push_back("apply " + std::to_string(a.car) + " " + a.key + " " + fmt_effect(a.effect));
        else if (a.act == sw::Act::remove)
            out.push_back("remove " + std::to_string(a.car) + " " + a.key);
    }
    return out;
}

// The first start time in 1..5000 whose draw gives the player a fault that starts (stages count > 1).
int64_t seed_with_fault(const sw::Data &d, sw::SessionInput in, const char *fault_id = nullptr)
{
    for (int64_t t = 1; t <= 5000; ++t) {
        in.start_time = t;
        FakeIo io;
        sw::Game g(io);
        g.set_data(&d);
        g.open();
        g.start(in);
        if (!g.engine()) return 0;
        for (const sw::Planned &p : g.engine()->planned())
            if (p.car == 0 && (!fault_id || p.fault == fault_id)) return t;
    }
    return 0;
}

// The player (car 0) has a layer on.
bool player_layer(const FakeIo &io)
{
    for (const auto &kv : io.on)
        if (kv.first.first == 0) return true;
    return false;
}

// One lap of frames: sectors 0, 1, 2 of `lap` for every car, 1 s apart.
void drive_lap(sw::Game &g, const sw::SessionInput &in, int lap)
{
    for (int s = 0; s < 3; ++s) {
        std::vector<sw::CarLap> laps;
        for (const sw::CarInput &c : in.cars) laps.push_back({c.car, lap, s});
        g.frame(1.0, laps);
    }
}

// ---------------------------------------------------------------------------------------------------------------
const std::string kMinus = "\xE2\x88\x92"; // −

// What the Game's screen shows.
bool shows(const sw::Game &g, sw::Form f, const std::string &title, const std::string &right)
{
    const sw::ScreenModel &m = g.screen();
    const bool ok = m.form == f && m.title == title && m.right == right;
    if (!ok) std::printf("  screen: %s \"%s\" \"%s\"\n", sw::form_name(m.form), m.title.c_str(), m.right.c_str());
    return ok;
}

void debounce_tests()
{
    sw::RowDebounce d;
    d.reset();
    check(d.due(10).empty());
    d.change(Row::brake, 1, 0.0);
    check(d.due(1.4).empty());
    auto due = d.due(1.5);
    check(due.size() == 1 && due[0].first == Row::brake && due[0].second == 1);
    check(d.due(5).empty()); // delivered once
    // passing through values: only the last one, 1.5 s after it
    d.change(Row::energy, 1, 10.0);
    d.change(Row::energy, 2, 10.5);
    d.change(Row::energy, 3, 11.0);
    check(d.due(12.4).empty());
    due = d.due(12.5);
    check(due.size() == 1 && due[0].first == Row::energy && due[0].second == 3);
    // back to the delivered value before it settles: nothing
    d.change(Row::brake, 2, 20.0);
    d.change(Row::brake, 1, 20.5);
    check(d.due(30).empty());
    // two rows at once, in row order
    d.change(Row::cooling, 1, 40.0);
    d.change(Row::brake, 0, 40.2);
    due = d.due(42.0);
    check(due.size() == 2 && due[0].first == Row::brake && due[0].second == 0 && due[1].first == Row::cooling);
    d.reset();
    d.change(Row::brake, 0, 50.0); // reset delivers 0: back to 0 is no change
    check(d.due(60).empty());
}

void helper_tests()
{
    const uint64_t a = sw::session_seed("c", "t", sw::Kind::race, 100, 0);
    check(a == sw::session_seed("c", "t", sw::Kind::race, 100, 0));
    check(a != sw::session_seed("d", "t", sw::Kind::race, 100, 0));
    check(a != sw::session_seed("c", "u", sw::Kind::race, 100, 0));
    check(a != sw::session_seed("c", "t", sw::Kind::sprint, 100, 0));
    check(a != sw::session_seed("c", "t", sw::Kind::race, 101, 0));
    check(a != sw::session_seed("c", "t", sw::Kind::race, 100, 1));

    sw::Settings s = sw::settings_from("engineer", "many", false, true);
    check(s.hints == sw::Hints::engineer && s.frequency == sw::Freq::many && !s.rivals && s.retirements && s.trust == -1);
    s = sw::settings_from("blind", "few", true, false);
    check(s.hints == sw::Hints::blind && s.frequency == sw::Freq::few);
    s = sw::settings_from("bogus", "", true, false); // unknown -> the manifest defaults
    check(s.hints == sw::Hints::hint && s.frequency == sw::Freq::normal);

    check(sw::kind_from_live_type(15) == sw::Kind::race && sw::kind_from_live_type(17) == sw::Kind::race);
    check(sw::kind_from_live_type(5) == sw::Kind::qualifying && sw::kind_from_live_type(13) == sw::Kind::qualifying);
    for (unsigned p = 1; p <= 4; ++p) check(sw::kind_from_live_type(p) == sw::Kind::practice);
    check(sw::kind_from_live_type(18) == sw::Kind::other);
    check(sw::kind_from_live_type(0) == sw::Kind::other);
    check(sw::systems_text(0) == "none");
    check(sw::systems_text(sw::bit(sw::Sys::engine) | sw::bit(sw::Sys::ers)) == "engine+ers");
}

void car_spec_tests(const sw::Data &d)
{
    using sw::Sys;
    using sw::bit;
    // 2014 by vehicle id: the era's systems, refuel never (not in the era anyway)
    {
        sw::SessionInput in = race_input(10, 1);
        std::vector<std::string> lines;
        auto specs = sw::car_specs(d, in, &lines);
        check(specs.size() == 3 && specs[0].player && !specs[1].player && specs[0].code == "HAM");
        check(specs[0].era == sb::Era::hybrid_2014);
        const sw::EraData *ed = sw::find_era(d, sb::Era::hybrid_2014);
        check(ed && specs[0].systems == ed->systems);
        check(lines.size() == 3 && lines[0].find("car 0 player 1 code HAM") == 0 && lines[0].find("source id") != std::string::npos);
        check(!specs[0].human && !specs[1].human && !specs[2].human);
    }
    // split screen: a second human's car keeps its flag (the engine keeps it out of the rivals' draw)
    {
        sw::SessionInput in = race_input(10, 1);
        in.cars[1].human = true;
        auto specs = sw::car_specs(d, in);
        check(specs.size() == 3 && specs[1].human && !specs[1].player && !specs[0].human && !specs[2].human);
    }
    // the team id gives the year when the vehicle id does not
    {
        sw::SessionInput in = race_input(10, 1);
        in.content_id.clear();
        in.cars[0].vehicle_id = "game/car_7";
        in.cars[0].team_id = "swofty.swofty-seasons-2022/redbull";
        std::vector<std::string> lines;
        auto specs = sw::car_specs(d, in, &lines);
        check(specs[0].era == sb::Era::ground_2022);
        check(lines[0].find("source team") != std::string::npos);
    }
    // a hybrid car whose ERS facts say no MGU-H loses mguh; one with no ERS at all loses ers/kers/mguh
    {
        sw::SessionInput in = race_input(10, 1);
        in.cars[1].mguh_efficiency = 0;
        in.cars[2].ers_max_deploy = 0;
        auto specs = sw::car_specs(d, in);
        check((specs[1].systems & bit(Sys::mguh)) == 0 && (specs[1].systems & bit(Sys::ers)) != 0);
        check((specs[2].systems & (bit(Sys::ers) | bit(Sys::mguh) | bit(Sys::kers))) == 0);
        check((specs[2].systems & bit(Sys::bbw)) != 0); // the rest of the era stays
        // unreadable facts (-1) keep the era's systems
        in.cars[1].mguh_efficiency = -1;
        specs = sw::car_specs(d, in);
        check((specs[1].systems & bit(Sys::mguh)) != 0);
    }
    // 2008: refuel only when the rules say the session refuels
    {
        sw::SessionInput in = race_input(10, 1);
        in.content_id = "swofty.swofty-seasons-2008/sw_2008";
        for (auto &c : in.cars) c.vehicle_id = "swofty.swofty-seasons-2008/ferrari", c.ers_max_deploy = 0;
        auto specs = sw::car_specs(d, in);
        check(specs[0].era == sb::Era::v8_2008 && (specs[0].systems & bit(Sys::refuel)) == 0);
        in.refuel = false;
        check((sw::car_specs(d, in)[0].systems & bit(Sys::refuel)) == 0);
        in.refuel = true;
        check((sw::car_specs(d, in)[0].systems & bit(Sys::refuel)) != 0);
    }
    // unknown era (ERS unreadable, no year): common systems only, v8_2008 texts
    {
        sw::SessionInput in = race_input(10, 1);
        in.content_id.clear();
        for (auto &c : in.cars) c.vehicle_id = "", c.ers_max_deploy = c.mguh_efficiency = c.deploy_limit = -1;
        auto specs = sw::car_specs(d, in);
        check(specs[0].era == sb::Era::unknown);
        check(specs[0].systems == (bit(Sys::engine) | bit(Sys::brakes) | bit(Sys::hydraulics) | bit(Sys::fuel) | bit(Sys::sensors)));
        check(sw::texts_era(d, sb::Era::unknown) == sw::find_era(d, sb::Era::v8_2008));
        check(sw::texts_era(d, sb::Era::hybrid_2014) == sw::find_era(d, sb::Era::hybrid_2014));
    }
    // a 2009 grid (KERS cars and cars without, no ids): grid_era; the car without KERS has no kers system
    {
        sw::SessionInput in = race_input(10, 1);
        in.content_id.clear();
        in.cars[0] = car(0, true, "", 60000, 0, 400000);
        in.cars[1] = car(1, false, "", 0, 0, 0);
        in.cars[2] = car(2, false, "", 60000, 0, 400000);
        std::vector<std::string> lines;
        auto specs = sw::car_specs(d, in, &lines);
        check(specs[0].era == sb::Era::kers_2009 && specs[1].era == sb::Era::kers_2009);
        check(lines[0].find("source grid") != std::string::npos);
        check((specs[1].systems & bit(Sys::kers)) == 0);
        check((specs[0].systems & bit(Sys::kers)) != 0);
    }
    // team_systems add what the ERS does not tell
    {
        sw::Data d2 = d;
        d2.team_systems["2014/mercedes"] = bit(Sys::fduct);
        sw::SessionInput in = race_input(10, 1);
        in.cars[0].team_id = "swofty.swofty-seasons-2014/mercedes";
        auto specs = sw::car_specs(d2, in);
        check((specs[0].systems & bit(Sys::fduct)) != 0);
        check((specs[1].systems & bit(Sys::fduct)) == 0);
    }
}

// Task 6: every era and the season packs, through car_specs and the real Engine with the real data.
// A one-car race of `year` for the player: vehicle id "<pack>/<team>", the given ERS facts.
sw::SessionInput year_input(const std::string &vehicle, float ers, float mguh, float limit)
{
    sw::SessionInput in;
    in.kind = sw::Kind::race;
    in.laps = 50;
    in.track = "Monza";
    in.cars.push_back(car(0, true, vehicle.c_str(), ers, mguh, limit, "PLY"));
    in.settings.frequency = sw::Freq::many;
    return in;
}

// The fault ids the Engine ever plans for the player of `in` over `seeds` seeds.
std::set<std::string> drawn(const sw::Data &d, const sw::SessionInput &in, int seeds = 3000)
{
    std::set<std::string> ids;
    sw::SessionSpec spec;
    spec.kind = in.kind;
    spec.laps = in.laps;
    spec.settings = in.settings;
    spec.cars = sw::car_specs(d, in);
    for (uint64_t seed = 1; seed <= uint64_t(seeds); ++seed) {
        spec.seed = seed;
        sw::Engine e(d, spec);
        for (const sw::Planned &p : e.planned()) ids.insert(p.fault);
    }
    return ids;
}

bool any_needs(const sw::Data &d, const std::set<std::string> &ids, uint32_t systems)
{
    for (const sw::Fault &f : d.faults)
        if (ids.count(f.id) && (f.needs & systems)) return true;
    return false;
}

// The installed season packs, with their real ids (read from %LOCALAPPDATA%\swofty\addons\<pack>\registry\
// content.json "vehicle" and "team.identity", and bydanix's registry\teams.json "team.identity", on 20 Dec).
// For each id: does the car get `sys`? `by_team`: the id is the participant's team id (vehicle id unknown).
std::set<std::string> with_system(const sw::Data &d, const std::string &pack, const std::vector<std::string> &ids,
                                  bool by_team, float ers, uint32_t sys)
{
    std::set<std::string> out;
    for (const std::string &id : ids) {
        sw::SessionInput in = year_input(by_team ? "" : pack + "/" + id, ers, ers > 0 ? 0 : ers, ers > 0 ? 4e5f : ers);
        if (by_team) in.cars[0].team_id = pack + "/" + id;
        if (sw::car_specs(d, in)[0].systems & sys) out.insert(id);
    }
    return out;
}

void pack_tests(const sw::Data &d)
{
    using sw::Sys;
    using sw::bit;
    const uint32_t kers = bit(Sys::kers), fduct = bit(Sys::fduct);
    using Set = std::set<std::string>;
    // SWOFTY 2009: KERS engine sounds on mclaren, ferrari, sauber (BMW) and lotus (Renault); the rest *_nokers
    {
        const std::string pack = "swofty.swofty-seasons-2009";
        const std::vector<std::string> v{"mercedes", "redbull", "mclaren", "ferrari", "haas",
                                         "sauber", "williams", "lotus", "force_india", "toro_rosso"};
        const Set want{"mclaren", "ferrari", "sauber", "lotus"};
        check(with_system(d, pack, v, false, -1, kers) == want);
        std::vector<std::string> t;
        for (const std::string &x : v) t.push_back("sw09_" + x);
        check(with_system(d, pack, t, true, -1, kers) == Set({"sw09_mclaren", "sw09_ferrari", "sw09_sauber", "sw09_lotus"}));
        // a real KERS reading (60 kW) gives it whatever the team
        check(with_system(d, pack, v, false, 60000, kers).size() == v.size());
    }
    // SWOFTY 2010: F-duct for all but caterham (Lotus Racing), hrt and haas (Virgin); lotus is Renault; no KERS
    {
        const std::string pack = "swofty.swofty-seasons-2010";
        const std::vector<std::string> v{"redbull", "mclaren", "ferrari",     "mercedes", "lotus", "williams",
                                         "force_india", "sauber", "toro_rosso", "caterham", "hrt",   "haas"};
        const Set want{"redbull", "mclaren", "ferrari", "mercedes", "lotus", "williams", "force_india", "sauber", "toro_rosso"};
        check(with_system(d, pack, v, false, -1, fduct) == want);
        std::vector<std::string> t;
        Set want_t;
        for (const std::string &x : v) t.push_back("sw10_" + x);
        for (const std::string &x : want) want_t.insert("sw10_" + x);
        check(with_system(d, pack, t, true, -1, fduct) == want_t);
        check(with_system(d, pack, v, false, 60000, kers).empty());
    }
    // bydanix 2010 (team ids; its database cars' vehicle ids are not known): F-duct for all but lotus (Lotus Racing),
    // hrt and virgin. A vehicle id with its short names (forceindia, tororosso, lotus) by the short keys.
    {
        const std::string pack = "bydanix.f1-2010-season";
        std::vector<std::string> t;
        for (const char *x : {"redbull", "mclaren", "ferrari", "mercedes", "renault", "forceindia", "sauber", "tororosso",
                              "williams", "lotus", "hrt", "virgin"})
            t.push_back(std::string("bdy_s5_team_") + x);
        Set want;
        for (size_t i = 0; i < 9; ++i) want.insert(t[i]);
        check(with_system(d, pack, t, true, -1, fduct) == want);
        check(with_system(d, pack, {"forceindia", "tororosso", "lotus", "hrt", "virgin"}, false, -1, fduct) ==
              Set({"forceindia", "tororosso"}));
        check(with_system(d, pack, t, true, 60000, kers).empty());
    }
    // SWOFTY 2011: caterham, hrt and haas have no KERS (-1 or 0); the rest have the KERS reading
    {
        const std::string pack = "swofty.swofty-seasons-2011";
        const std::vector<std::string> with{"redbull", "mclaren", "ferrari", "mercedes", "lotus",
                                            "williams", "force_india", "sauber", "toro_rosso"};
        const std::vector<std::string> without{"caterham", "hrt", "haas"};
        check(with_system(d, pack, with, false, 60000, kers).size() == with.size());
        check(with_system(d, pack, without, false, -1, kers).empty());
        check(with_system(d, pack, without, false, 0, kers).empty());
        check(with_system(d, pack, with, false, 60000, bit(Sys::drs)).size() == with.size());
    }
    // SWOFTY 2012 and 2013: every car KERS (all KERS engine sounds) and DRS
    for (const char *pack : {"swofty.swofty-seasons-2012", "swofty.swofty-seasons-2013"}) {
        const std::vector<std::string> v{"redbull", "ferrari", "mclaren", "lotus", "mercedes", "sauber",
                                         "force_india", "williams", "toro_rosso", "caterham", "haas", "hrt"};
        check(with_system(d, pack, v, false, 60000, kers | bit(Sys::drs)).size() == v.size());
        check(sw::car_specs(d, year_input(std::string(pack) + "/hrt", 60000, 0, 4e5f))[0].era == sb::Era::kers_drs_2011);
    }
    // bydanix 2012 (team ids bdx_s5_team_*): 2011-2013 era; KERS by the ERS facts, also the game's own hybrid ERS
    {
        const std::string pack = "bydanix.f1-2012-season";
        std::vector<std::string> t;
        for (const char *x : {"redbull", "mclaren", "ferrari", "mercedes", "lotus", "forceindia", "sauber", "tororosso",
                              "williams", "caterham", "hrt", "marussia"})
            t.push_back(std::string("bdx_s5_team_") + x);
        for (const std::string &id : t) {
            sw::SessionInput in = year_input("", 126300, 0.95f, 4e6f);
            in.cars[0].team_id = pack + "/" + id;
            const auto specs = sw::car_specs(d, in);
            check(specs[0].era == sb::Era::kers_drs_2011 && (specs[0].systems & kers) && (specs[0].systems & bit(Sys::drs)));
            check((specs[0].systems & (bit(Sys::ers) | bit(Sys::mguh))) == 0);
        }
    }
}

void era_tests(const sw::Data &d)
{
    using sw::Sys;
    using sw::bit;
    const uint32_t kers = bit(Sys::kers);
    // every era has its data now
    for (sb::Era e : {sb::Era::v8_2008, sb::Era::kers_2009, sb::Era::v8_2010, sb::Era::kers_drs_2011,
                      sb::Era::hybrid_2014, sb::Era::ground_2022, sb::Era::hybrid_2025, sb::Era::active_2026})
        if (!sw::find_era(d, e)) std::printf("FALLO: no era data for %s\n", sb::era_name(e)), failures++;
    // the 2009 teams that ran KERS come from team_systems
    check(d.team_systems.count("2009/ferrari") && (d.team_systems.at("2009/ferrari") & kers));
    check(d.team_systems.count("2009/mclaren") && d.team_systems.count("2009/renault") && d.team_systems.count("2009/sauber"));
    check(d.team_systems.count("2010/mclaren") && (d.team_systems.at("2010/mclaren") & bit(Sys::fduct)));

    // 2009, a car without KERS (no ERS block: -1, as the 2009 grid of the first in-game run): never a KERS fault
    {
        const sw::SessionInput in = year_input("swofty.swofty-seasons-2009/toro_rosso", -1, -1, -1);
        const auto specs = sw::car_specs(d, in);
        check(specs[0].era == sb::Era::kers_2009 && (specs[0].systems & kers) == 0);
        const auto ids = drawn(d, in);
        check(!ids.empty() && !any_needs(d, ids, kers));
        // nor with the ERS facts saying 0
        check(!any_needs(d, drawn(d, year_input("swofty.swofty-seasons-2009/brawn", 0, 0, 0)), kers));
    }
    // 2009, a car whose ERS shows KERS (60 kW, no MGU-H): it can get one
    {
        const sw::SessionInput in = year_input("swofty.swofty-seasons-2009/williams", 60000, 0, 400000);
        check((sw::car_specs(d, in)[0].systems & kers) != 0);
        check(any_needs(d, drawn(d, in), kers));
    }
    // 2009, a KERS team by team_systems with the ERS unreadable: KERS too (vehicle id key, and team id key)
    {
        sw::SessionInput in = year_input("swofty.swofty-seasons-2009/ferrari", -1, -1, -1);
        check((sw::car_specs(d, in)[0].systems & kers) != 0);
        check(any_needs(d, drawn(d, in), kers));
        in.cars[0].vehicle_id = "game/car_3";
        in.cars[0].team_id = "swofty.swofty-seasons-2009/mclaren";
        check(sw::car_specs(d, in)[0].era == sb::Era::kers_2009 && (sw::car_specs(d, in)[0].systems & kers) != 0);
    }
    // 2010: nobody has KERS, whatever the ERS facts say; F-duct only for the teams that ran it; the front flap for all
    {
        for (float ers : {-1.0f, 0.0f, 60000.0f}) {
            const sw::SessionInput in = year_input("swofty.swofty-seasons-2010/mclaren", ers, 0, 400000);
            const auto specs = sw::car_specs(d, in);
            check(specs[0].era == sb::Era::v8_2010 && (specs[0].systems & kers) == 0);
            check(!any_needs(d, drawn(d, in, 1500), kers));
        }
        const auto mclaren = sw::car_specs(d, year_input("swofty.swofty-seasons-2010/mclaren", -1, -1, -1));
        const auto hrt = sw::car_specs(d, year_input("swofty.swofty-seasons-2010/hrt", -1, -1, -1));
        check((mclaren[0].systems & bit(Sys::fduct)) != 0 && (hrt[0].systems & bit(Sys::fduct)) == 0);
        check((hrt[0].systems & bit(Sys::front_flap)) != 0);
        check(!any_needs(d, drawn(d, year_input("swofty.swofty-seasons-2010/hrt", -1, -1, -1)), bit(Sys::fduct)));
        check(any_needs(d, drawn(d, year_input("swofty.swofty-seasons-2010/mclaren", -1, -1, -1)), bit(Sys::fduct)));
    }
    // 2011-2013: KERS and DRS for every team
    {
        const sw::SessionInput in = year_input("swofty.swofty-seasons-2012/lotus", 60000, 0, 400000);
        const auto specs = sw::car_specs(d, in);
        check(specs[0].era == sb::Era::kers_drs_2011 && (specs[0].systems & kers) && (specs[0].systems & bit(Sys::drs)));
        const auto ids = drawn(d, in);
        check(any_needs(d, ids, kers) && any_needs(d, ids, bit(Sys::drs)));
    }
    // 2026 (the F1 26 box, by its ERS facts or a year id): active aero, never an MGU-H fault, even if the facts say one
    {
        for (const char *vehicle : {"", "swofty.swofty-seasons-2026/mclaren"})
            for (float mguh : {0.0f, 0.95f, -1.0f}) {
                const sw::SessionInput in = year_input(vehicle, 350000, mguh, 1.3e7f);
                const auto specs = sw::car_specs(d, in);
                if (mguh <= 0) check(specs[0].era == sb::Era::active_2026);
                if (specs[0].era != sb::Era::active_2026) continue;
                check((specs[0].systems & bit(Sys::mguh)) == 0);
                const auto ids = drawn(d, in, 1500);
                check(!any_needs(d, ids, bit(Sys::mguh)) && any_needs(d, ids, bit(Sys::active_aero)));
            }
    }
    // 2011-2013: a car with no ERS block (-1; SWOFTY 2011 ships caterham, hrt and haas without KERS) or none fitted
    // (0) has no KERS and never gets a KERS fault
    for (float ers : {-1.0f, 0.0f}) {
        const sw::SessionInput in = year_input("swofty.swofty-seasons-2011/hrt", ers, ers, ers);
        const auto specs = sw::car_specs(d, in);
        check(specs[0].era == sb::Era::kers_drs_2011 && (specs[0].systems & kers) == 0);
        const auto ids = drawn(d, in);
        check(!ids.empty() && !any_needs(d, ids, kers) && any_needs(d, ids, bit(Sys::drs)));
    }
    pack_tests(d);
    // the stock F1 25 game (no year in any id): 2025 by its ERS
    check(sw::car_specs(d, year_input("", 126300, 0.95f, 4e6f))[0].era == sb::Era::hybrid_2025);
    // packs by other authors give the year; a pack with no year uses the ERS facts
    check(sw::car_specs(d, year_input("swofty.classic-seasons-2009/ferrari", -1, -1, -1))[0].era == sb::Era::kers_2009);
    check(sw::car_specs(d, year_input("msyeett.classic-seasons-2011/sw11_ferrari", 60000, 0, 4e5f))[0].era ==
          sb::Era::kers_drs_2011);
    check(sw::car_specs(d, year_input("bydanix.f1-2010-season/redbull", -1, -1, -1))[0].era == sb::Era::v8_2010);
    check(sw::car_specs(d, year_input("someone.old-cars/ferrari", 60000, 0, 4e5f))[0].era == sb::Era::kers_drs_2011);

    // every season 2008-2026 has at least 3 faults the player can get, with the plainest car of that year (a team
    // no team_systems entry names, the ERS facts of the era's stock car, no refuelling)
    for (int year = 2008; year <= 2026; ++year) {
        float ers = -1, mguh = -1, limit = -1;
        if (year >= 2011 && year <= 2013) ers = 60000, mguh = 0, limit = 400000;
        if (year >= 2014 && year <= 2025) ers = 126300, mguh = 0.95f, limit = 4e6f;
        if (year == 2026) ers = 350000, mguh = 0, limit = 1.3e7f;
        const sw::SessionInput in =
            year_input("swofty.swofty-seasons-" + std::to_string(year) + "/plain_team", ers, mguh, limit);
        const size_t n = drawn(d, in, 2000).size();
        if (n < 3) std::printf("FALLO: %d has %zu possible faults for the player\n", year, n), failures++;
    }
}

// The plan's integration test: a 5-lap race with a fixed seed applies and removes the same layers the engine says,
// and none is left at the end; a restart in the middle takes them all off.
void race_tests(const sw::Data &d)
{
    sw::SessionInput in = race_input(5, 0);
    in.settings.frequency = sw::Freq::many;
    in.start_time = seed_with_fault(d, in);
    check(in.start_time > 0);
    if (!in.start_time) return;

    FakeIo io;
    io.echo = std::getenv("SB_ECHO") != nullptr; // SB_ECHO=1: print this race's log lines
    sw::Game g(io);
    g.set_data(&d);
    g.open();
    g.start(in);
    check(g.running() && !g.reduced());
    check(io.logged("engine on planned"));
    check(io.logged("session kind race laps 5 track Monza"));
    // every row shows its 2014 text, at value 0
    const sw::EraData *ed = sw::find_era(d, sb::Era::hybrid_2014);
    for (int r = 0; r < sw::row_count; ++r) {
        check(io.text[r] == ed->rows[r][0]);
        check(io.value[r] == 0);
    }

    // the reference: the same spec, the same progress, the engine alone
    sw::Engine ref(d, g.spec());
    std::vector<std::string> want;
    g.race_started();
    for (int lap = 1; lap <= 5; ++lap) {
        drive_lap(g, in, lap);
        for (int s = 0; s < 3; ++s)
            for (const sw::CarInput &c : in.cars) {
                auto l = engine_lines(ref.progress(c.car, lap, s));
                want.insert(want.end(), l.begin(), l.end());
            }
    }
    check(!want.empty());
    g.end("end");
    auto l = engine_lines(ref.finish());
    want.insert(want.end(), l.begin(), l.end());
    check(io.history == want);
    if (io.history != want) {
        std::printf("  got %zu lines, want %zu\n", io.history.size(), want.size());
        for (size_t i = 0; i < std::max(io.history.size(), want.size()); ++i)
            std::printf("  %-50s | %s\n", i < io.history.size() ? io.history[i].c_str() : "-",
                        i < want.size() ? want[i].c_str() : "-");
    }
    check(io.on.empty());
    check(io.hold.empty());
    check(g.layers_on() == 0 && !g.running());
    check(io.logged("session end reason end layers_left 0 holds_left 0"));
    check(io.logged("fault start car 0 stage"));
    check(io.logged("layer apply car 0 key "));
    check(io.logged("layer remove car 0 key "));
    check(!io.radios.empty());

    // a restart in the middle: lap 1 again after the fault is on -> every layer off, a new engine, another seed
    {
        FakeIo io2;
        sw::Game g2(io2);
        g2.set_data(&d);
        g2.open();
        g2.start(in);
        g2.race_started();
        const uint64_t seed1 = g2.spec().seed;
        int lap = 1;
        for (; lap <= 5 && !player_layer(io2); ++lap) drive_lap(g2, in, lap); // the player's fault (rivals may be on first)
        check(player_layer(io2));
        std::vector<std::pair<int, std::string>> before;
        for (const auto &kv : io2.on) before.push_back(kv.first);
        const size_t mark = io2.history.size();
        drive_lap(g2, in, 1); // the race restarts
        check(io2.logged("restart tick"));
        check(io2.logged("session end reason restart layers_left 0"));
        check(g2.restarts() == 1 && g2.running());
        check(g2.spec().seed != seed1);
        // every layer of the first run came off right after the restart, before the new run's first apply
        for (const auto &k : before) {
            const std::string want = "remove " + std::to_string(k.first) + " " + k.second;
            bool removed = false;
            for (size_t i = mark; i < io2.history.size() && io2.history[i].rfind("apply", 0) != 0; ++i)
                if (io2.history[i] == want) removed = true;
            check(removed);
        }
        check(g2.layers_on() == io2.on.size());
        g2.end("end");
        check(io2.on.empty() && io2.hold.empty());
    }
    // session.start again (a restart the game announces) and session.unload in the middle: all off
    {
        FakeIo io3;
        sw::Game g3(io3);
        g3.set_data(&d);
        g3.open();
        g3.start(in);
        g3.race_started();
        for (int lap = 1; lap <= 5 && !player_layer(io3); ++lap) drive_lap(g3, in, lap);
        check(player_layer(io3));
        g3.open(); // session.start
        check(io3.on.empty() && !g3.running());
        check(io3.logged("session end reason start layers_left 0"));
        g3.start(in);
        g3.race_started();
        for (int lap = 1; lap <= 5 && io3.on.empty(); ++lap) drive_lap(g3, in, lap);
        g3.end("unload");
        check(io3.on.empty() && io3.hold.empty());
    }
}

// A tiny catalogue: one hybrid_2014 BBW-like fault on the brake row, fix value 2, optionally a pit reset.
sw::Data tiny_data(const sw::Data &real, bool pit_reset, bool dsq)
{
    std::string fault =
        R"({"id":"t_bbw","name":"T BBW","title":"T BBW","tag":"BBW","hint_short":"Rear locking","row":"brake","eras":["hybrid_2014"],"needs":["bbw"],"weight":1,)"
        R"("rival_pace":0.5,"stages":[{"after":0,"effects":[{"field":"brakes.pressure","op":"x","value":0.9}],)"
        R"("message":"m1","short":"s1"},{"after":6,"effects":[{"field":"brakes.pressure","op":"x","value":0.8}],"message":"m2","short":"s2"},)"
        R"({"after":6,"effects":[{"field":"brakes.bias","op":"x","value":0.9}],"retire":true,"message":"m3","short":"s3"}],)"
        R"("fix_value":2,"fix_cost":[{"field":"brakes.pressure","op":"x","value":0.95}],"safe_after":3,)";
    if (pit_reset) fault += R"("pit_reset":true,)";
    if (dsq) fault += R"("dsq_if_ignored":true,)";
    fault += R"("hints":["BRAKE SYSTEM -> BACKUP","Rear locking","BRAKE SYSTEM"],"fixed_msg":"fixed","safe_msg":"safe"})";
    std::string text = R"({"faults":[)" + fault + "]}";
    std::vector<std::string> errors;
    sw::Data d = sw::load({std::string_view(text)}, errors);
    for (const std::string &e : errors) std::printf("tiny data error: %s\n", e.c_str());
    check(errors.empty() && d.faults.size() == 1);
    d.eras = real.eras;
    return d;
}

// Drives laps until the player's fault is on; returns the lap it started on (0 if it never did).
int until_fault(sw::Game &g, FakeIo &io, const sw::SessionInput &in, int laps)
{
    for (int lap = 1; lap <= laps; ++lap) {
        drive_lap(g, in, lap);
        if (player_layer(io)) return lap;
    }
    return 0;
}

void row_tests(const sw::Data &real)
{
    const sw::Data d = tiny_data(real, false, false);
    sw::SessionInput in = race_input(30, 0);
    in.settings.frequency = sw::Freq::many;
    in.start_time = seed_with_fault(d, in, "t_bbw");
    check(in.start_time > 0);
    if (!in.start_time) return;
    const sw::EraData *ed = sw::find_era(d, sb::Era::hybrid_2014);

    // passing through BACKUP's neighbours to the fix within 1.5 s fixes it, with no wrong change
    {
        FakeIo io;
        sw::Game g(io);
        g.set_data(&d);
        g.open();
        g.start(in);
        g.race_started();
        int lap = until_fault(g, io, in, 30);
        check(lap > 0);
        check(io.on.count({0, "t_bbw/1"}) == 1);
        check(io.text[(int)Row::status] == "T BBW" && io.tone[(int)Row::status] == sw::tone_amber);
        g.mfd_row(Row::brake, 1, false);
        check(io.text[(int)Row::brake] == ed->rows[(int)Row::brake][1]); // the era text at once
        g.frame(0.5, {});
        g.mfd_row(Row::brake, 2, false);
        check(io.text[(int)Row::brake] == ed->rows[(int)Row::brake][2]);
        g.frame(1.0, {});
        check(io.on.count({0, "t_bbw/1"}) == 1); // not settled yet
        g.frame(0.6, {});
        check(io.on.count({0, "t_bbw/1"}) == 0 && io.on.count({0, "t_bbw/cost"}) == 1);
        check(io.logged("row settled brake value 2"));
        check(!io.logged("row settled brake value 1"));
        check(io.logged("fault fix car 0"));
        check(g.engine()->debrief().items.size() == 1 && g.engine()->debrief().items[0].wrong == 0);
        check(io.text[(int)Row::status] == "T BBW" && io.tone[(int)Row::status] == sw::tone_green);
        g.end("end");
        check(io.on.empty());
    }
    // a wrong value that settles makes it one stage worse
    {
        FakeIo io;
        sw::Game g(io);
        g.set_data(&d);
        g.open();
        g.start(in);
        g.race_started();
        check(until_fault(g, io, in, 30) > 0);
        g.mfd_row(Row::brake, 1, false);
        g.frame(1.6, {});
        check(io.on.count({0, "t_bbw/2"}) == 1 && io.on.count({0, "t_bbw/1"}) == 0);
        check(io.logged("fault stage car 0 stage 2/3"));
        g.end("end");
        check(io.on.empty());
    }
    // ASK ENGINEER: straight to the engine (no debounce), a radio line
    {
        FakeIo io;
        sw::Game g(io);
        g.set_data(&d);
        g.open();
        g.start(in);
        g.race_started();
        check(until_fault(g, io, in, 30) > 0);
        const size_t radios = io.radios.size();
        g.mfd_row(Row::ask, 0, true);
        check(io.radios.size() == radios + 1 && io.radios.back() == "BRAKE SYSTEM -> BACKUP");
        check(io.logged("ask"));
        g.end("end");
    }
    // rows in a session with no engine (practice): only the texts
    {
        FakeIo io;
        sw::Game g(io);
        g.set_data(&d);
        g.open();
        sw::SessionInput p = in;
        p.kind = sw::Kind::other;
        g.start(p);
        check(!g.running() && io.logged("engine off reason practice"));
        check(io.text[(int)Row::status] == "STANDBY");
        g.mfd_row(Row::brake, 3, false);
        check(io.text[(int)Row::brake] == ed->rows[(int)Row::brake][3]);
        g.frame(2, {});
        check(io.history.empty());
    }
}

int count_logs(const FakeIo &io, std::string_view what);

// One frame with every car at (lap, sector).
void frame_at(sw::Game &g, const sw::SessionInput &in, int lap, int sector)
{
    std::vector<sw::CarLap> laps;
    for (const sw::CarInput &c : in.cars) laps.push_back({c.car, lap, sector});
    g.frame(1.0, laps);
}

// The player's layers (car 0): the keys on the car.
std::set<std::string> player_keys(const FakeIo &io)
{
    std::set<std::string> out;
    for (const auto &kv : io.on)
        if (kv.first.first == 0) out.insert(kv.first.second);
    return out;
}

// Ruling 13: a run restarts only when the player's lap drops to 1 or by 2 laps or more; a sector back (qualifying) or
// one lap back (a flashback across the line) keeps the run and its fault.
void restart_tests(const sw::Data &real)
{
    const sw::Data d = tiny_data(real, false, false);
    // qualifying: a flashback of one sector keeps the fault
    {
        sw::SessionInput q = race_input(30, 0);
        q.kind = sw::Kind::qualifying;
        q.laps = 0;
        q.settings.frequency = sw::Freq::many;
        q.start_time = seed_with_fault(d, q, "t_bbw");
        check(q.start_time > 0);
        FakeIo io;
        sw::Game g(io);
        g.set_data(&d);
        g.open();
        g.start(q);
        int at_lap = 0, at_sec = 0;
        for (int lap = 1; lap <= 10 && !at_lap; ++lap)
            for (int s = 0; s < 3 && !at_lap; ++s) {
                frame_at(g, q, lap, s);
                if (player_layer(io)) at_lap = lap, at_sec = s;
            }
        check(at_lap > 0);
        if (at_sec == 0) frame_at(g, q, at_lap, at_sec = 1); // one sector on, so the flashback stays in this lap
        const std::set<std::string> keys = player_keys(io);
        check(!keys.empty());
        frame_at(g, q, at_lap, at_sec - 1); // the flashback
        check(!io.logged("restart tick") && g.restarts() == 0 && g.running());
        check(player_keys(io) == keys);
        check(g.engine()->debrief().items.size() == 1 && g.engine()->view().name == "T BBW");
        frame_at(g, q, at_lap, at_sec); // driving on: the same run
        frame_at(g, q, at_lap, 2);
        check(g.restarts() == 0 && g.running() && !player_keys(io).empty());
        g.end("end");
        check(io.on.empty() && g.debrief() && g.debrief()->items.size() == 1);
    }
    // race: one lap back keeps the run; two laps back and back to lap 1 start it again
    {
        sw::SessionInput in = race_input(30, 0);
        in.settings.frequency = sw::Freq::many;
        in.start_time = seed_with_fault(d, in, "t_bbw");
        check(in.start_time > 0);
        FakeIo io;
        sw::Game g(io);
        g.set_data(&d);
        g.open();
        g.start(in);
        g.race_started();
        const int lap = until_fault(g, io, in, 30);
        check(lap > 0);
        const int L = std::max(lap, 3);
        for (int l = lap + 1; l <= L; ++l) drive_lap(g, in, l);
        const std::set<std::string> keys = player_keys(io);
        check(!keys.empty());
        drive_lap(g, in, L - 1); // a flashback across the line
        check(!io.logged("restart tick") && g.restarts() == 0 && g.running());
        check(player_keys(io) == keys && g.engine()->debrief().items.size() == 1);
        drive_lap(g, in, L);
        drive_lap(g, in, L + 1);
        check(g.restarts() == 0 && g.running());
        drive_lap(g, in, L - 1); // two laps back: a restart
        check(io.logged("restart tick") && g.restarts() == 1 && g.running());
        check(io.logged("session end reason restart layers_left 0"));
        g.end("end");
        check(io.on.empty());
    }
    // race: back to lap 1 from lap 2 (one lap, but to the start) is a restart
    {
        sw::SessionInput in = race_input(30, 0);
        in.settings.frequency = sw::Freq::many;
        in.start_time = seed_with_fault(d, in, "t_bbw");
        FakeIo io;
        sw::Game g(io);
        g.set_data(&d);
        g.open();
        g.start(in);
        g.race_started();
        drive_lap(g, in, 1);
        drive_lap(g, in, 2);
        drive_lap(g, in, 1);
        check(io.logged("restart tick") && g.restarts() == 1 && g.running());
        g.end("end");
        check(io.on.empty());
    }
}

void pit_tests(const sw::Data &real)
{
    const sw::Data d = tiny_data(real, true, false);
    sw::SessionInput in = race_input(30, 0);
    in.settings.frequency = sw::Freq::many;
    in.start_time = seed_with_fault(d, in, "t_bbw");
    check(in.start_time > 0);
    if (!in.start_time) return;
    FakeIo io;
    sw::Game g(io);
    g.set_data(&d);
    g.open();
    g.start(in);
    g.race_started();
    const int lap = until_fault(g, io, in, 30);
    check(lap > 0);
    check(io.hold.count(0) == 1 && io.hold[0] == 6.0f);
    check(io.logged("pit_hold set car 0 seconds 6 result ok serves 0"));
    g.frame(1, {});
    check(io.hold.count(0) == 1); // not served yet
    io.serves[0] = 1; // the stop held the car to the end
    const int reads = io.serves_reads;
    g.frame(0.1, {});
    check(io.serves_reads - reads == 1); // one read per hold and frame: the served line logs that same value
    check(io.hold.count(0) == 0);  // one-shot: disarmed after the stop
    check(io.pit.back() == "set 0 0");
    check(io.on.count({0, "t_bbw/1"}) == 0);
    check(io.logged("pit_hold served car 0 serves 1"));
    check(io.logged("pit_hold clear car 0 result ok (served)"));
    check(io.logged("fault clear car 0"));
    check(io.text[(int)Row::status] == "OK");
    g.frame(1, {});
    check(io.hold.empty() && g.holds_on() == 0);
    // a second stop is not held again
    io.serves[0] = 2;
    const size_t pits = io.pit.size();
    g.frame(1, {});
    check(io.pit.size() == pits);
    g.end("end");
    check(io.on.empty() && io.hold.empty());

    // a hold left armed at the session's end is cleared
    {
        FakeIo io2;
        sw::Game g2(io2);
        g2.set_data(&d);
        g2.open();
        g2.start(in);
        g2.race_started();
        check(until_fault(g2, io2, in, 30) > 0);
        check(io2.hold.count(0) == 1);
        g2.end("end");
        check(io2.hold.empty() && io2.on.empty());
    }
    // the game answers the hold "late": tried again on the next frames while the engine still wants it (one log line)
    {
        FakeIo io2;
        io2.hold_late = 1000;
        sw::Game g2(io2);
        g2.set_data(&d);
        g2.open();
        g2.start(in);
        g2.race_started();
        check(until_fault(g2, io2, in, 30) > 0);
        check(io2.logged("pit_hold set car 0 seconds 6 result late"));
        check(io2.hold.empty() && g2.holds_on() == 0);
        check(count_logs(io2, "pit_hold retry car 0") == 1);
        const size_t tries = io2.pit.size();
        g2.frame(0.1, {});
        check(io2.pit.size() == tries + 1); // one more try this frame
        io2.hold_late = 0;                  // the game takes it now
        g2.frame(0.1, {});
        check(io2.hold.count(0) == 1 && g2.holds_on() == 1);
        check(io2.logged("pit_hold set car 0 seconds 6 result ok serves 0"));
        const size_t armed = io2.pit.size();
        g2.frame(0.1, {});
        check(io2.pit.size() == armed); // armed: no more tries
        io2.serves[0] = 1;
        g2.frame(0.1, {});
        check(io2.hold.empty() && io2.logged("pit_hold served car 0 serves 1") && io2.on.count({0, "t_bbw/1"}) == 0);
        g2.end("end");
        check(io2.hold.empty() && io2.on.empty());
    }
    // always late: the tries stop at the cap (logged once)
    {
        FakeIo io2;
        io2.hold_late = 1000000;
        sw::Game g2(io2);
        g2.set_data(&d);
        g2.open();
        g2.start(in);
        g2.race_started();
        check(until_fault(g2, io2, in, 30) > 0);
        for (int i = 0; i < 700; ++i) g2.frame(0.01, {});
        check(count_logs(io2, "pit_hold gave up car 0") == 1);
        const size_t tries = io2.pit.size();
        check(tries <= 602);
        for (int i = 0; i < 10; ++i) g2.frame(0.01, {});
        check(io2.pit.size() == tries);
        g2.end("end");
        check(io2.hold.empty() && io2.on.empty());
    }
    // late, then fixed on the row: the engine no longer wants the hold, the tries stop
    {
        FakeIo io2;
        io2.hold_late = 1000000;
        sw::Game g2(io2);
        g2.set_data(&d);
        g2.open();
        g2.start(in);
        g2.race_started();
        check(until_fault(g2, io2, in, 30) > 0);
        g2.mfd_row(Row::brake, 2, false);
        g2.frame(1.6, {}); // settles: fixed, the engine clears its hold
        check(io2.on.count({0, "t_bbw/cost"}) == 1);
        const size_t tries = io2.pit.size();
        for (int i = 0; i < 10; ++i) g2.frame(0.1, {});
        check(io2.pit.size() == tries && io2.hold.empty());
        g2.end("end");
    }
}

void retire_tests(const sw::Data &real)
{
    const sw::Data d = tiny_data(real, false, false);
    sw::SessionInput in = race_input(30, 0);
    in.settings.frequency = sw::Freq::many;
    in.settings.retirements = true;
    in.settings.rivals = false; // the player's retirement alone (rival_tests has theirs)
    // a fault with room for all its stages before the finish
    for (int64_t s = 1; s <= 5000; ++s) {
        in.start_time = s;
        FakeIo io;
        sw::Game g(io);
        g.set_data(&d);
        g.open();
        g.start(in);
        bool early = false;
        if (g.engine())
            for (const sw::Planned &p : g.engine()->planned()) early |= p.car == 0 && p.fault == "t_bbw" && p.start <= 10;
        if (early) break;
    }
    FakeIo io;
    sw::Game g(io);
    g.set_data(&d);
    g.open();
    g.start(in);
    g.race_started();
    for (int lap = 1; lap <= 29; ++lap) drive_lap(g, in, lap);
    check(io.dsq.size() == 1 && io.dsq[0] == 0);
    check(io.logged("retire car 0 result ok"));
    check(io.text[(int)Row::status] == "RETIRED" && io.tone[(int)Row::status] == sw::tone_red);
    g.end("end");
    check(io.on.empty());
}

void mode_tests(const sw::Data &d)
{
    sw::SessionInput in = race_input(5, 0);
    in.settings.frequency = sw::Freq::many;
    in.start_time = seed_with_fault(d, in);
    // multiplayer: off, nothing on the car
    {
        FakeIo io;
        sw::Game g(io);
        g.set_data(&d);
        g.open();
        sw::SessionInput m = in;
        m.room = "host";
        g.start(m);
        g.race_started();
        for (int lap = 1; lap <= 5; ++lap) drive_lap(g, m, lap);
        check(!g.running());
        check(io.logged("multiplayer off role host"));
        check(io.logged("engine off reason multiplayer"));
        check(io.history.empty() && io.pit.empty() && io.radios.empty());
        check(io.text[(int)Row::status] == "ONLINE OFF");
    }
    // a room seen only after the run started: the run stops at once, everything off, the session stays off
    {
        FakeIo io;
        sw::Game g(io);
        g.set_data(&d);
        g.open();
        g.start(in);
        g.race_started();
        g.room_seen(""); // no room: nothing
        check(g.running());
        for (int lap = 1; lap <= 5 && !player_layer(io); ++lap) drive_lap(g, in, lap);
        check(player_layer(io));
        g.room_seen("client");
        check(!g.running() && g.started());
        check(io.on.empty() && io.hold.empty() && g.layers_on() == 0);
        check(io.logged("session end reason multiplayer"));
        check(io.logged("multiplayer off role client") && io.logged("engine off reason multiplayer"));
        check(io.text[(int)Row::status] == "ONLINE OFF");
        check(shows(g, sw::Form::pill, "Switchboard", "Online: off"));
        check(io.logged("widget off multiplayer"));
        check(!g.debrief()); // not the session's end: no card
        const size_t hist = io.history.size();
        for (int lap = 1; lap <= 5; ++lap) drive_lap(g, in, lap);
        g.room_seen("client"); // seen again: nothing more
        check(io.history.size() == hist && count_logs(io, "session end reason multiplayer") == 1);
        g.end("end");
        check(!g.debrief());
    }
    // cars::live unavailable: reduced mode, the engine runs, no layer reaches the car
    {
        FakeIo io;
        sw::Game g(io);
        g.set_data(&d);
        g.open();
        sw::SessionInput m = in;
        m.cars_live = false;
        g.start(m);
        g.race_started();
        check(g.running() && g.reduced());
        check(io.logged("reduced mode reason cars_live_unavailable"));
        for (int lap = 1; lap <= 5; ++lap) drive_lap(g, m, lap);
        check(io.history.empty());
        check(io.logged("layer skip car 0 key "));
        check(io.logged("fault start car 0"));
        check(io.logged("widget reduced"));
        g.end("end");
    }
    // the game refuses a layer as unavailable: reduced mode from then on
    {
        FakeIo io;
        io.apply_result = "unavailable";
        sw::Game g(io);
        g.set_data(&d);
        g.open();
        g.start(in);
        g.race_started();
        for (int lap = 1; lap <= 5 && !g.reduced(); ++lap) drive_lap(g, in, lap);
        check(g.reduced());
        check(io.logged("result unavailable"));
        check(io.logged("reduced mode reason apply_unavailable"));
        g.end("end");
        check(io.on.empty());
    }
    // no data: only log lines
    {
        FakeIo io;
        sw::Game g(io);
        g.set_data(nullptr);
        g.open();
        g.start(in);
        g.race_started();
        for (int lap = 1; lap <= 5; ++lap) drive_lap(g, in, lap);
        g.mfd_row(Row::brake, 1, false);
        g.end("end");
        check(!g.running());
        check(io.logged("engine off reason no_data"));
        check(io.mfd_calls == 0 && io.history.empty() && io.radios.empty());
    }
    // no player car among the racers
    {
        FakeIo io;
        sw::Game g(io);
        g.set_data(&d);
        g.open();
        sw::SessionInput m = in;
        m.cars[0].player = false;
        g.start(m);
        check(!g.running() && io.logged("engine off reason no_player"));
    }
    // qualifying: planned over 10 laps of sectors
    {
        FakeIo io;
        sw::Game g(io);
        g.set_data(&d);
        g.open();
        sw::SessionInput q = in;
        q.kind = sw::Kind::qualifying;
        q.laps = 0;
        g.start(q);
        check(g.running() && g.spec().laps == sw::kQualiLaps);
        // qualifying ticks run without race.start
        for (int lap = 1; lap <= 10; ++lap) drive_lap(g, q, lap);
        g.end("end");
        check(io.on.empty());
    }
    // a race before race.start: no tick until lap 2
    {
        FakeIo io;
        sw::Game g(io);
        g.set_data(&d);
        g.open();
        g.start(in);
        drive_lap(g, in, 1);
        check(io.history.empty() && !io.logged("fault start"));
        g.end("end");
    }
}

int count_logs(const FakeIo &io, std::string_view what)
{
    int n = 0;
    for (const std::string &l : io.logs)
        if (l.find(what) != std::string::npos) n++;
    return n;
}

// The lines that start with `what`: never two equal ones in a row (logged only on change).
bool lines_change(const FakeIo &io, std::string_view what)
{
    std::string last;
    for (const std::string &l : io.logs) {
        if (l.rfind(what, 0) != 0) continue;
        if (l == last) {
            std::printf("  repeated: %s\n", l.c_str());
            return false;
        }
        last = l;
    }
    return true;
}

// The screen (screen.cpp has its rules, screen_test its times): what the Game feeds it, and its "screen ..." lines.
void screen_tests(const sw::Data &d)
{
    sw::SessionInput in = race_input(5, 0);
    in.settings.frequency = sw::Freq::many;
    in.start_time = seed_with_fault(d, in);
    check(in.start_time > 0);
    // no session, then a race: ready, nothing, the fault with its laps, all gone at the end
    {
        FakeIo io;
        sw::Game g(io);
        g.set_data(&d);
        check(shows(g, sw::Form::none, "", ""));
        g.open();
        check(shows(g, sw::Form::none, "", "")); // session.start, the cars not on track yet
        g.start(in);
        check(shows(g, sw::Form::pill, "Switchboard", "Ready"));
        g.race_started();
        for (int i = 0; i < 50; ++i) g.frame(0.1, {});
        check(shows(g, sw::Form::none, "", ""));
        check(io.logged("screen pill tint grey title Switchboard right Ready") && io.logged("screen none"));
        bool saw = false;
        for (int lap = 1; lap <= 5; ++lap) {
            drive_lap(g, in, lap);
            const sw::EngineView v = g.engine() ? g.engine()->view() : sw::EngineView{};
            if (!v.fault || v.stage < 1) continue;
            saw = true;
            check(g.screen().form != sw::Form::none);
            check(g.screen().title == (g.screen().form == sw::Form::card ? v.title : v.tag));
            check(v.left == 0 || g.screen().right == std::to_string(v.left) + (v.left == 1 ? " lap" : " laps"));
        }
        check(saw);
        check(io.logged("widget fault 1 stage 1/") && io.logged("screen card tint "));
        check(lines_change(io, "screen ") && lines_change(io, "widget "));
        const int before = count_logs(io, "screen ");
        for (int i = 0; i < 3; ++i) g.frame(0, {}); // paused time: nothing new, no line
        check(count_logs(io, "screen ") == before);
        g.end("end");
        check(shows(g, sw::Form::none, "", ""));
        g.open(); // the next session says it is ready again
        g.start(in);
        check(shows(g, sw::Form::pill, "Switchboard", "Ready"));
    }
    // Always show: the setting changes it live
    {
        FakeIo io;
        sw::Game g(io);
        g.set_data(&d);
        g.open();
        g.start(in);
        for (int i = 0; i < 50; ++i) g.frame(0.1, {});
        check(g.screen().form == sw::Form::none);
        g.set_always(true);
        g.frame(0.1, {});
        check(shows(g, sw::Form::pill, "Switchboard", "OK"));
        g.set_always(false);
        g.frame(0.1, {});
        check(g.screen().form == sw::Form::none);
    }
    // a rival's notice: 5 s of session time, once on and once off in the log
    {
        FakeIo io;
        sw::Game g(io);
        g.set_data(&d);
        g.open();
        g.start(in);
        g.race_started();
        for (int i = 0; i < 50; ++i) g.frame(0.1, {});
        g.rival_notice(2, "ISSUE", "VER issue", kMinus + "0.8 s");
        check(shows(g, sw::Form::pill, "VER issue", kMinus + "0.8 s") && g.screen().icon == sw::Icon::rival);
        check(io.logged("rival car 2 text ISSUE") && count_logs(io, "screen pill tint grey title VER issue right ") == 1);
        for (int i = 0; i < 49; ++i) g.frame(0.1, {});
        check(g.screen().title == "VER issue");
        for (int i = 0; i < 2; ++i) g.frame(0.1, {});
        check(g.screen().form == sw::Form::none);
        // a second one replaces the first and has its own 5 s
        g.rival_notice(1, "RETIRED", "ALO out", "MGU-K");
        g.frame(3.0, {});
        g.rival_notice(2, "ISSUE", "VER issue", kMinus + "0.8 s");
        g.frame(4.0, {});
        check(g.screen().title == "VER issue" && lines_change(io, "screen "));
        // the session ends: no notice in the next one
        g.end("end");
        g.open();
        g.start(in);
        for (int i = 0; i < 50; ++i) g.frame(0.1, {});
        check(g.screen().form == sw::Form::none);
    }
    // the engine off: a room and no data say so for 6 s, practice draws nothing
    {
        FakeIo io;
        sw::Game g(io);
        g.set_data(&d);
        g.open();
        sw::SessionInput m = in;
        m.room = "host";
        g.start(m);
        check(shows(g, sw::Form::pill, "Switchboard", "Online: off") && io.logged("widget off multiplayer"));
        g.rival_notice(1, "RETIRED", "ALO out", "MGU-K"); // off: not shown
        check(g.screen().title == "Switchboard");
        for (int i = 0; i < 61; ++i) g.frame(0.1, {});
        check(g.screen().form == sw::Form::none);
        m.room.clear();
        m.kind = sw::Kind::other;
        g.start(m);
        check(g.screen().form == sw::Form::none && io.logged("widget off practice"));
    }
    {
        FakeIo io;
        sw::Game g(io);
        g.set_data(nullptr);
        g.open();
        g.start(in);
        check(shows(g, sw::Form::pill, "Switchboard", "No data") && io.logged("widget off no_data"));
    }
    // reduced mode
    {
        FakeIo io;
        sw::Game g(io);
        g.set_data(&d);
        g.open();
        sw::SessionInput m = in;
        m.cars_live = false;
        g.start(m);
        check(shows(g, sw::Form::pill, "Switchboard", "Limited") && count_logs(io, "widget reduced") == 1);
    }
}

// Task 7: the rivals' faults through the game layer (the real catalogue).
void rival_tests(const sw::Data &d)
{
    const std::string dot = "\xC2\xB7";
    auto rival_planned = [&](sw::SessionInput in) -> int64_t {
        for (int64_t t = 1; t <= 5000; ++t) {
            in.start_time = t;
            FakeIo io;
            sw::Game g(io);
            g.set_data(&d);
            g.open();
            g.start(in);
            if (!g.engine()) return 0;
            bool player = false, rival = false, retires = false;
            for (const sw::Planned &p : g.engine()->planned()) {
                (p.car == 0 ? player : rival) = true;
                if (p.car != 0 && p.retires) retires = true;
            }
            if (rival && !player && (retires || !in.settings.retirements)) return t;
        }
        return 0;
    };
    // retirements on: the AI car loses pace, the widget tells it, then it retires (a draw where one does, Ruling 9);
    // nothing is left at the end
    {
        sw::SessionInput in = race_input(30, 0);
        in.settings.frequency = sw::Freq::many;
        in.settings.retirements = true;
        in.start_time = rival_planned(in);
        check(in.start_time > 0);
        if (!in.start_time) return;
        FakeIo io;
        sw::Game g(io);
        g.set_data(&d);
        g.open();
        g.start(in);
        g.race_started();
        std::set<int> rivals, retiring;
        for (const sw::Planned &p : g.engine()->planned()) {
            rivals.insert(p.car);
            if (p.retires) retiring.insert(p.car);
        }
        check(!retiring.empty());
        check(io.logged("planned car 1 fault ") || io.logged("planned car 2 fault "));
        bool notice = false, pace = false;
        for (int lap = 1; lap <= 30; ++lap) {
            drive_lap(g, in, lap);
            for (const auto &kv : io.on)
                if (kv.first.first != 0 && kv.first.second.size() > 6 &&
                    kv.first.second.compare(kv.first.second.size() - 6, 6, "/rival") == 0 && kv.second.size() == 1 &&
                    kv.second[0].field == "engine.power_scale" && kv.second[0].op == 'x' && kv.second[0].value < 1)
                    pace = true;
            if (g.screen().icon == sw::Icon::rival && g.screen().title.find(" issue") != std::string::npos) notice = true;
        }
        check(pace && notice);
        check(io.logged("rival car ") && io.logged(" text ISSUE " + dot + " "));
        check(io.logged(" issue right " + kMinus));
        check(io.logged(" out right "));
        check(io.logged(" text RETIRED " + dot + " "));
        check(!io.dsq.empty());
        check(std::set<int>(io.dsq.begin(), io.dsq.end()) == retiring && io.dsq.size() == retiring.size());
        for (int car : retiring) check(io.logged("retire car " + std::to_string(car) + " result ok"));
        check(!io.logged("message car 1") && !io.logged("message car 2")); // no engineer line about a rival
        check(io.text[(int)Row::status] == sw::find_era(d, sb::Era::hybrid_2014)->rows[0][0]); // the player's STATUS
        check(io.radios.empty());
        g.end("end");
        check(io.on.empty() && g.layers_on() == 0);
        check(io.logged("session end reason end layers_left 0 holds_left 0"));
    }
    // rivals off: nothing ever touches an AI car; retirements off: no AI car retires
    {
        int touched = 0, ai_dsq = 0, notices = 0, recovered = 0;
        for (int pass = 0; pass < 2; ++pass)
            for (int64_t t = 1; t <= 120; ++t) {
                sw::SessionInput in = race_input(20, t);
                in.settings.frequency = sw::Freq::many;
                in.settings.rivals = pass == 1;
                in.settings.retirements = pass == 0; // pass 0: rivals off, retirements on
                FakeIo io;
                sw::Game g(io);
                g.set_data(&d);
                g.open();
                g.start(in);
                g.race_started();
                for (int lap = 1; lap <= 20; ++lap) drive_lap(g, in, lap);
                const size_t before_end = io.history.size(); // finish() also removes: count the recoveries before it
                g.end("end");
                for (size_t i = 0; i < io.history.size(); ++i) {
                    const std::string &h = io.history[i];
                    if (h.rfind("apply 0 ", 0) != 0 && h.rfind("remove 0 ", 0) != 0) {
                        if (pass == 0) touched++;
                        else if (i < before_end && h.rfind("remove ", 0) == 0) recovered++;
                    }
                }
                for (int car : io.dsq)
                    if (car != 0) ai_dsq++;
                if (pass == 0 && io.logged("rival car ")) notices++;
                check(io.on.empty());
            }
        check(touched == 0 && notices == 0);
        check(ai_dsq == 0); // pass 1 had rivals on and retirements off
        check(recovered > 0);
    }
}

// A sign through the Game: its log lines, and the row the engine moves by itself.
void sign_tests(const sw::Data &d)
{
    sw::SessionInput in = race_input(30, 0);
    in.settings.frequency = sw::Freq::many;
    in.settings.rivals = false;
    in.start_time = seed_with_fault(d, in, "brake_temp");
    check(in.start_time > 0);
    if (!in.start_time) return;
    auto until_sign = [&](sw::Game &g) {
        for (int lap = 1; lap <= 30; ++lap) {
            drive_lap(g, in, lap);
            if (g.engine()->view().warning && g.engine()->view().name == "BRAKE TEMP") return lap;
        }
        return 0;
    };
    {
        FakeIo io;
        sw::Game g(io);
        g.set_data(&d);
        g.open();
        g.start(in);
        g.race_started();
        const int lap = until_sign(g);
        if (lap > 0) {
            check(io.logged("fault warn car 0 tick " + std::to_string(lap) + " name BRAKE TEMP"));
            check(g.screen().right == "Watch" && g.screen().edge);
            g.mfd_row(Row::brake, 3, false);
            for (int i = 0; i < 40; ++i) g.frame(0.05, {});
            check(g.screen().right == "Holding" && io.logged("fault hold car 0"));
            drive_lap(g, in, lap + 1);
            drive_lap(g, in, lap + 2);
            check(io.logged("fault avoided car 0") && !io.logged("fault start car 0") && g.screen().right == "Avoided");
            g.mfd_row(Row::brake, 0, false);
            for (int i = 0; i < 40; ++i) g.frame(0.05, {});
            check(io.logged("fault clear car 0") && io.on.empty());
            g.end("end");
            const sw::DebriefCard c = sw::debrief_card(*g.debrief());
            check(c.pages.size() == 2 && c.pages[0].right == "100/100" && c.pages[1].line == "Avoided" && c.pages[1].tint == sw::Tint::green);
            check(g.saved().dry == 0);
        }
        check(lap > 0);
    }
    { // nothing done: "start", not "reopen"
        FakeIo io;
        sw::Game g(io);
        g.set_data(&d);
        g.open();
        g.start(in);
        g.race_started();
        const int lap = until_sign(g);
        drive_lap(g, in, lap + 1);
        drive_lap(g, in, lap + 2);
        check(io.logged("fault start car 0") && !io.logged("fault reopen"));
        g.end("end");
    }
    { // a fault whose row was left on its fix: the row moves back to NORMAL with its text
        const sw::Data t = tiny_data(d, false, false);
        sw::SessionInput m = race_input(30, 0);
        m.settings.frequency = sw::Freq::many;
        m.start_time = seed_with_fault(t, m, "t_bbw");
        FakeIo io;
        sw::Game g(io);
        g.set_data(&t);
        g.open();
        g.start(m);
        g.race_started();
        g.mfd_row(Row::brake, 2, false);
        io.value[(int)Row::brake] = 2;
        for (int i = 0; i < 40; ++i) g.frame(0.05, {});
        check(until_fault(g, io, m, 30) > 0);
        check(io.value[(int)Row::brake] == 0 && io.text[(int)Row::brake] == sw::find_era(t, sb::Era::hybrid_2014)->rows[(int)Row::brake][0]);
        check(io.logged("row reset brake"));
        g.mfd_row(Row::brake, 2, false);
        for (int i = 0; i < 40; ++i) g.frame(0.05, {});
        check(io.on.count({0, "t_bbw/cost"}) == 1 && g.engine()->debrief().items[0].wrong == 0);
        g.end("end");
    }
}

// Practice through the Game: asked for, a few seconds later on track, and the car clean after it.
void practice_tests(const sw::Data &d)
{
    sw::SessionInput in = race_input(0, 9);
    in.kind = sw::Kind::practice;
    auto wait = [](sw::Game &g, double s) {
        for (double t = 0; t < s - 1e-9; t += 0.05) g.frame(0.05, {});
    };
    {
        FakeIo io;
        sw::Game g(io);
        g.set_data(&d);
        g.set_saved({}); // the first race is still to come
        g.open();
        g.start(in);
        check(io.logged("session kind practice") && io.logged("engine on planned 0") && !io.logged("first race"));
        for (int lap = 1; lap <= 3; ++lap) drive_lap(g, in, lap);
        wait(g, 6);
        check(io.history.empty() && g.screen().form == sw::Form::none);
        g.practice("bbw");
        check(io.logged("practice ask bbw"));
        wait(g, 2.9);
        check(io.on.empty());
        wait(g, 0.2);
        check(io.logged("practice start bbw name BBW FAULT") && io.on.count({0, "bbw/1"}) == 1);
        check(g.screen().title == "Practice: BBW fault");
        // one stage a lap; past saving; 10 s later the car is as it was
        for (int lap = 4; lap <= 6; ++lap) drive_lap(g, in, lap);
        check(g.engine()->view().no_fix && !io.on.empty() && io.dsq.empty() && io.hold.empty());
        wait(g, 7); // drive_lap took 2 s of the 10 since its last stage
        check(!io.on.empty());
        wait(g, 1.2);
        check(io.on.empty() && g.layers_on() == 0 && g.screen().form == sw::Form::none && io.logged("practice stop"));
        // again, fixed from the quick fix and back to normal
        g.practice("bbw");
        wait(g, 3.1);
        check(io.on.count({0, "bbw/1"}) == 1);
        auto mark = [&](int value) {
            for (int i = 0; i < 6; ++i) {
                g.quick_tap();
                wait(g, 0.1);
                const sw::QuickView &q = g.screen().quick;
                if (q.marked >= 0 && q.options[q.marked].row == Row::brake && q.options[q.marked].value == value) break;
            }
            wait(g, 1.6);
        };
        mark(1);
        check(g.engine()->view().safe);
        mark(0);
        check(g.engine()->view().title.empty() && io.value[(int)Row::brake] == 0);
        wait(g, 11);
        check(io.on.empty());
        // it leaves no trace: no debrief, nothing remembered, no radio about scores
        g.end("end");
        check(!g.debrief() && !g.saved_changed() && g.saved() == sw::Saved{} && !io.logged("debrief score"));
        check(io.logged("layers_left 0 holds_left 0"));
    }
    { // back to the garage: the lap counter starts again, or stands still; the fault goes on, a stage each new lap
        FakeIo io;
        sw::Game g(io);
        g.set_data(&d);
        g.open();
        g.start(in);
        for (int lap = 0; lap <= 6; ++lap) drive_lap(g, in, lap);
        g.practice("bbw");
        drive_lap(g, in, 0); // the garage, before it comes
        wait(g, 3.1);
        check(io.on.count({0, "bbw/1"}) == 1 && g.restarts() == 0 && !io.logged("restart tick"));
        drive_lap(g, in, 1);
        check(g.engine()->view().stage == 2);
        drive_lap(g, in, 1);
        check(g.engine()->view().stage == 2);
        drive_lap(g, in, 0);
        check(g.engine()->view().stage == 3 && g.restarts() == 0);
        g.end("end");
        check(io.on.empty());
    }
    { // a system the car does not have, one asked twice (the last one wins), and the fuel flow never disqualifies
        FakeIo io;
        sw::Game g(io);
        g.set_data(&d);
        g.open();
        g.start(in); // hybrid_2014
        g.practice("kers_temp");
        wait(g, 3.1);
        check(shows(g, sw::Form::pill, "Switchboard", "No KERS") && io.on.empty() && io.logged("practice none kers_temp"));
        g.practice("bbw");
        g.frame(0.5, {});
        g.practice("fuel_flow");
        wait(g, 3.1);
        check(g.engine()->view().name == "FUEL FLOW" && !io.logged("practice start bbw"));
        for (int lap = 1; lap <= 8; ++lap) drive_lap(g, in, lap);
        check(io.dsq.empty());
        // the session ends, or starts again, with one on: the car is clean
        g.practice("bbw");
        wait(g, 3.1);
        check(!io.on.empty());
        g.end("restart");
        check(io.on.empty() && io.logged("session end reason restart layers_left 0 holds_left 0"));
        g.open();
        g.start(in);
        wait(g, 5);
        check(io.on.empty() && g.screen().form == sw::Form::none);
        g.practice("bbw");
        g.end("end"); // before it came
        g.open();
        g.start(in);
        wait(g, 5);
        check(io.on.empty());
    }
    { // elsewhere: a race says where it works; a room, a time trial and no session, nothing
        sw::SessionInput r = race_input(10, 1);
        FakeIo io;
        sw::Game g(io);
        g.set_data(&d);
        g.practice("bbw");
        check(g.screen().form == sw::Form::none);
        g.open();
        g.start(r);
        wait(g, 5);
        g.practice("bbw");
        wait(g, 0.1);
        check(shows(g, sw::Form::pill, "Switchboard", "Practice only"));
        wait(g, 4);
        check(!io.logged("practice start"));
        r.kind = sw::Kind::other;
        g.start(r);
        g.practice("bbw");
        wait(g, 4);
        check(g.screen().form == sw::Form::none && !io.logged("practice start"));
        sw::SessionInput m = in;
        m.room = "host";
        g.start(m);
        wait(g, 7);
        g.practice("bbw");
        wait(g, 4);
        check(g.screen().form == sw::Form::none && io.on.empty());
    }
}

// The voice through the Game: the clips of each line, never two waiting, and always the text.
void voice_tests(const sw::Data &d)
{
    check(sw::clip_path("Set cooling to max.") == sw::clip_path("Set cooling to max.") && sw::clip_path("a") != sw::clip_path("b"));
    check(sw::clip_path("a") == "audio/af63dc4c8601ec8c.wav"); // FNV-1a, 64 bits: tools/voz_sb.py has the same one
    sw::SessionInput in = race_input(0, 9);
    in.kind = sw::Kind::practice;
    in.settings.hints = sw::Hints::engineer; // two parts: what happens, and what to do
    auto wait = [](sw::Game &g, double s) {
        for (double t = 0; t < s - 1e-9; t += 0.05) g.frame(0.05, {});
    };
    {
        FakeIo io;
        sw::Game g(io);
        g.set_data(&d);
        g.open();
        g.start(in);
        g.practice("bbw");
        wait(g, 3.1);
        check(io.radios.size() == 1 && io.clips[0].empty()); // the voice is off until told
        g.set_voice(true);
        drive_lap(g, in, 1);
        drive_lap(g, in, 2);
        check(io.radios.size() == 3 && io.clips.back().size() == 2);
        std::string all;
        for (const sw::Fault &f : d.faults)
            if (f.id == "bbw") {
                check(io.clips.back()[0] == sw::clip_path(f.stages[2].message) && io.clips.back()[1] == sw::clip_path(f.hint[0]));
                check(io.radios.back() == f.stages[2].message + " " + f.hint[0]);
            }
        check(io.logged(" radio ok voice 2 text "));
        // a new line takes the place of the ones before it that may still be waiting
        check(io.cancelled == std::vector<uint32_t>{1, 2});
        // lines of one moment do not cancel each other: fixed and safe at once, in practice
        const size_t c = io.cancelled.size(), n = io.radios.size();
        g.mfd_row(Row::brake, 1, false);
        wait(g, 1.6);
        check(io.radios.size() == n + 2 && io.cancelled.size() == c + 1);
        // with the voice off again: only the text
        g.set_voice(false);
        g.mfd_row(Row::ask, 0, true);
        check(io.clips.back().empty() && !io.radios.back().empty());
        g.end("end");
    }
    for (const char *why : {"bad_audio", "off"}) { // the clips cannot be played: the text goes alone, at once
        FakeIo io;
        io.radio_result = why;
        sw::Game g(io);
        g.set_data(&d);
        g.set_voice(true);
        g.open();
        g.start(in);
        g.practice("bbw");
        wait(g, 3.1);
        check(io.radios.size() == 2 && !io.clips[0].empty() && io.clips[1].empty() && io.radios[0] == io.radios[1]);
        check(io.logged(std::string(" radio ") + why + " voice 2 text ") && io.logged(" radio ok voice 0 text "));
    }
    { // a rival's trouble is never said
        FakeIo io;
        sw::Game g(io);
        g.set_data(&d);
        g.set_voice(true);
        g.open();
        g.start(in);
        g.rival_notice(2, "ISSUE", "VER issue", "x");
        check(io.radios.empty());
    }
}

// The first race's fault and the empty races through the Game: what it remembers, and when.
void first_race_tests(const sw::Data &d)
{
    auto drive = [&](sw::Game &g, sw::SessionInput in, int to, const char *why) {
        g.open();
        g.start(in);
        g.race_started();
        for (int lap = 1; lap <= to; ++lap) drive_lap(g, in, lap);
        g.end(why);
    };
    sw::SessionInput in = race_input(10, 3);
    in.settings.rivals = false;
    in.settings.frequency = sw::Freq::few;
    { // tests and callers that say nothing: no first race
        FakeIo io;
        sw::Game g(io);
        g.set_data(&d);
        drive(g, in, 1, "end");
        check(g.saved().intro_done && !io.logged("first race"));
    }
    { // it comes, it is guided, and once is enough
        FakeIo io;
        sw::Game g(io);
        g.set_data(&d);
        g.set_saved({});
        g.set_quick_button(true);
        g.open();
        g.start(in);
        check(io.logged("first race fault planned") && io.logged("fault engine_overheat start "));
        g.race_started();
        for (int lap = 1; lap <= 4; ++lap) drive_lap(g, in, lap);
        check(g.screen().title == "Engine temp" && g.screen().line == "Press your quick fix button");
        check(!g.saved_changed());
        for (int lap = 5; lap <= 10; ++lap) drive_lap(g, in, lap);
        check(io.dsq.empty() && g.engine()->view().fault && !g.engine()->view().no_fix);
        g.end("end");
        check(g.debrief() && g.debrief()->intro && io.on.empty());
        check(g.saved().intro_done && g.saved().dry == 0);
        check(g.saved_changed() && !g.saved_changed()); // told once, for the file
        const int before = count_logs(io, "first race");
        drive(g, in, 10, "end");
        check(count_logs(io, "first race") == before);
    }
    { // a restart after it came: not again, even if the file could not be written
        FakeIo io;
        sw::Game g(io);
        g.set_data(&d);
        g.set_saved({});
        g.open();
        g.start(in);
        g.race_started();
        for (int lap = 1; lap <= 4; ++lap) drive_lap(g, in, lap);
        check(g.engine()->view().fault);
        drive_lap(g, in, 1); // the race restarts
        check(g.restarts() == 1 && count_logs(io, "first race fault planned") == 1 && g.saved().intro_done);
        // ... and before it came: it is still to come
        FakeIo io2;
        sw::Game h(io2);
        h.set_data(&d);
        h.set_saved({});
        sw::SessionInput lng = in;
        lng.laps = 40;
        h.open();
        h.start(lng);
        h.race_started();
        for (int lap = 1; lap <= 5; ++lap) drive_lap(h, lng, lap);
        drive_lap(h, lng, 1);
        check(h.restarts() == 1 && count_logs(io2, "first race fault planned") == 2 && !h.saved().intro_done);
    }
    { // empty races: counted to the end only; the third has one for sure
        sw::SessionInput n = in;
        n.settings.frequency = sw::Freq::normal;
        auto none = [&](sw::SessionInput x) {
            for (int64_t t = 1; t <= 500; ++t) {
                x.start_time = t;
                FakeIo io;
                sw::Game g(io);
                g.set_data(&d);
                g.open();
                g.start(x);
                if (g.engine()->planned().empty()) return t;
            }
            return int64_t(0);
        };
        n.start_time = none(n);
        check(n.start_time > 0);
        FakeIo io;
        sw::Game g(io);
        g.set_data(&d);
        drive(g, n, 6, "end"); // left half way
        check(g.saved().dry == 0);
        drive(g, n, 10, "end");
        check(g.saved().dry == 1 && io.logged("session end reason end"));
        g.set_saved({true, 2, -1});
        g.open();
        g.start(n);
        check(!g.engine()->planned().empty() && io.logged("empty races 2"));
        g.end("end");
        // the last lap is on when the game's counter says laps - 1 (it is 0 on lap 1)
        g.set_saved({true, 0, -1});
        drive(g, n, 8, "end");
        check(g.saved().dry == 0);
        drive(g, n, 9, "end");
        check(g.saved().dry == 1);
        // a race whose length the game does not say never counts as finished
        sw::SessionInput u = n;
        u.laps = 0;
        g.set_saved({true, 1, -1});
        drive(g, u, 1, "end");
        check(g.saved().dry == 1);
        sw::SessionInput q = n;
        q.kind = sw::Kind::qualifying;
        g.set_saved({true, 1, -1});
        drive(g, q, 10, "end");
        check(g.saved().dry == 1);
    }
}

// The quick fix through the Game: the row moves with it, the engine hears it once, the MFD can cut in.
void quick_tests(const sw::Data &real)
{
    const sw::Data d = tiny_data(real, false, false); // brake row, fix 2, stages every 6 laps
    sw::SessionInput in = race_input(30, 0);
    in.settings.frequency = sw::Freq::many;
    in.start_time = seed_with_fault(d, in, "t_bbw");
    check(in.start_time > 0);
    if (!in.start_time) return;
    struct Race {
        FakeIo io;
        sw::Game g{io};
        int lap = 0;
        Race(const sw::Data &d, const sw::SessionInput &in)
        {
            g.set_data(&d);
            g.open();
            g.start(in);
            g.race_started();
            lap = until_fault(g, io, in, 30);
        }
        void wait(double s)
        {
            for (double t = 0; t < s - 1e-9; t += 0.05) g.frame(0.05, {});
        }
        // taps until the option (row, value) is marked
        bool mark(Row r, int v)
        {
            for (int i = 0; i < 6; ++i) {
                g.quick_tap();
                wait(0.1);
                const sw::QuickView &q = g.screen().quick;
                if (q.marked >= 0 && q.options[q.marked].row == r && q.options[q.marked].value == v) return true;
            }
            return false;
        }
    };
    { // no fault: nothing
        FakeIo io;
        sw::Game g(io);
        g.quick_tap(); // no session at all
        g.set_data(&d);
        g.open();
        g.start(in);
        g.quick_tap();
        g.frame(0.1, {});
        check(!g.screen().quick.open && !io.logged("quick "));
    }
    { // one stray tap changes nothing
        Race r(d, in);
        check(r.lap > 0);
        const size_t before = r.io.history.size();
        r.g.quick_tap();
        r.wait(0.1);
        check(r.g.screen().quick.open && r.g.screen().quick.options.size() == 3);
        r.wait(3);
        check(!r.g.screen().quick.open && r.io.history.size() == before && !r.io.logged("quick apply"));
        check(r.io.logged("quick open options 3") && r.io.logged("quick close"));
    }
    { // the good one: the row moves with the era's text, the fault is fixed at once and only once
        Race r(d, in);
        check(r.mark(Row::brake, 2));
        check(r.io.on.count({0, "t_bbw/1"}) == 1);
        r.wait(1.6);
        check(r.io.on.count({0, "t_bbw/1"}) == 0 && r.io.on.count({0, "t_bbw/cost"}) == 1);
        check(r.io.value[(int)Row::brake] == 2 && r.io.text[(int)Row::brake] == sw::find_era(d, sb::Era::hybrid_2014)->rows[(int)Row::brake][2]);
        check(count_logs(r.io, "quick apply brake value 2") == 1 && count_logs(r.io, "fault fix car 0") == 1);
        { // the row goes back on the MFD, not with the button: heard, though the MFD never told the change the button made
            Race m(d, in);
            check(m.mark(Row::brake, 2));
            m.wait(1.6);
            for (int l = m.lap + 1; l <= 30 && !m.g.engine()->view().safe; ++l) drive_lap(m.g, in, l);
            check(m.io.on.count({0, "t_bbw/cost"}) == 1);
            m.g.mfd_row(Row::brake, 0, false);
            m.wait(1.7);
            check(m.io.on.count({0, "t_bbw/cost"}) == 0);
        }
        r.wait(5); // the debounce has nothing left to say
        check(!r.io.logged("row settled") && r.g.engine()->debrief().items[0].wrong == 0);
        check(r.g.engine()->debrief().score > 90); // no price for using it
        // safe, laps later: the same button takes it back to normal
        for (int l = r.lap + 1; l <= 30 && !r.g.engine()->view().safe; ++l) drive_lap(r.g, in, l);
        check(r.g.engine()->view().safe && r.mark(Row::brake, 0));
        r.wait(1.6);
        check(r.io.value[(int)Row::brake] == 0 && r.io.on.count({0, "t_bbw/cost"}) == 0);
        r.g.end("end");
        check(r.io.on.empty());
    }
    { // the MFD moves while an option is marked: the panel closes and the MFD wins, one change in all
        Race r(d, in);
        const sw::QuickView q0 = [&] { r.g.quick_tap(); r.wait(0.1); return r.g.screen().quick; }();
        int wrong = 0;
        for (const sw::QuickOption &o : q0.options)
            if (o.row == Row::brake && o.value != 2) wrong = o.value;
        check(wrong > 0 && r.mark(Row::brake, wrong));
        r.wait(0.5);
        r.g.mfd_row(Row::brake, 2, false);
        r.wait(0.1);
        check(!r.g.screen().quick.open);
        r.wait(3);
        check(!r.io.logged("quick apply") && r.io.on.count({0, "t_bbw/cost"}) == 1);
        check(r.g.engine()->debrief().items[0].wrong == 0);
    }
    { // the other way round: an MFD change not settled yet, then the quick fix on the same row: the quick fix's stands
        Race r(d, in);
        r.g.mfd_row(Row::brake, 1, false);
        r.g.frame(0.05, {});
        check(r.mark(Row::brake, 2));
        r.wait(3);
        check(r.g.engine()->debrief().items[0].wrong <= 1 && r.io.value[(int)Row::brake] == 2);
        check(r.io.on.count({0, "t_bbw/cost"}) == 1);
    }
    { // the session ends, restarts or the fault is over with it open: closed, nothing applied
        Race r(d, in);
        check(r.mark(Row::brake, 2));
        r.g.end("end");
        check(!r.io.logged("quick apply") && r.io.on.empty() && !r.g.screen().quick.open);
        r.g.open();
        r.g.start(in);
        r.wait(3);
        check(!r.io.logged("quick apply") && !r.g.screen().quick.open);
    }
    { // no effects on the car (reduced mode): it still works
        sw::SessionInput m = in;
        m.cars_live = false;
        FakeIo io;
        sw::Game g(io);
        g.set_data(&d);
        g.open();
        g.start(m);
        g.race_started();
        for (int l = 1; l <= 30 && !g.engine()->view().fault; ++l) drive_lap(g, m, l);
        for (int i = 0; i < 6 && !(g.screen().quick.marked >= 0 && g.screen().quick.options[g.screen().quick.marked].value == 2 &&
                                   g.screen().quick.options[g.screen().quick.marked].row == Row::brake); ++i) {
            g.quick_tap();
            g.frame(0.1, {});
        }
        for (int i = 0; i < 40; ++i) g.frame(0.05, {});
        check(io.logged("quick apply brake value 2") && io.logged("fault fix car 0") && io.history.empty());
    }
}

// A notice on screen when the session ends or restarts goes with it.
void rival_off_tests(const sw::Data &d)
{
    sw::SessionInput in = race_input(5, 1);
    in.settings.rivals = false; // only the synthetic notice
    FakeIo io;
    sw::Game g(io);
    g.set_data(&d);
    g.open();
    g.start(in);
    g.race_started();
    for (int lap = 1; lap <= 3; ++lap) drive_lap(g, in, lap);
    g.rival_notice(1, "RETIRED", "ALO out", "MGU-K");
    drive_lap(g, in, 1); // the race restarts
    check(io.logged("restart tick") && g.restarts() == 1);
    check(g.screen().title != "ALO out");
    g.rival_notice(1, "RETIRED", "ALO out", "MGU-K");
    g.end("menu");
    check(g.screen().form == sw::Form::none);
    // the screen's last line comes before the session end's
    size_t off = 0, end = 0;
    for (size_t i = 0; i < io.logs.size(); ++i) {
        if (io.logs[i] == "screen none") off = i;
        if (io.logs[i].rfind("session end reason menu", 0) == 0) end = i;
    }
    check(off > 0 && off < end);
    const int before = count_logs(io, "screen ");
    g.end("unload"); // nothing on screen: no second line
    check(count_logs(io, "screen ") == before);
}

// The end-of-session debrief (debrief.cpp): the screen's pages and the popup's text.
sw::Debrief::Item item(const char *title, int laps, int wrong, bool asked, bool retired, int cost, bool in_box = false)
{
    sw::Debrief::Item it{"NAME", laps, wrong, asked, retired, cost};
    it.title = title;
    it.row = Row::brake;
    it.in_box = in_box;
    return it;
}

void debrief_tests(const sw::Data &d)
{
    // no fault: no score and no popup, only the pill for 5 s, whatever else was touched
    {
        sw::Debrief db;
        db.unrelated_touches = 3;
        db.score = 97;
        const sw::DebriefCard c = sw::debrief_card(db);
        check(c.pages.size() == 1 && c.seconds == 5 && !c.popup && c.text.empty());
        check(c.pages[0].form == sw::Form::pill && c.pages[0].title == "Switchboard" && c.pages[0].right == "No faults");
        check(sw::debrief_page(c, 0) == 0 && sw::debrief_page(c, 4.9) == 0 && sw::debrief_page(c, 5.0) == -1);
    }
    // one fault: the summary page, then the fault's
    {
        sw::Debrief db;
        db.items.push_back(item("BBW fault", 3, 1, true, false, 1));
        db.score = 65;
        db.unrelated_touches = 2;
        const sw::DebriefCard c = sw::debrief_card(db);
        check(c.pages.size() == 2 && c.seconds == 20 && c.popup && c.title == "SWITCHBOARD debrief");
        const sw::ScreenModel &a = c.pages[0], &b = c.pages[1];
        check(a.form == sw::Form::card && a.tint == sw::Tint::amber && a.icon == sw::Icon::mark);
        check(a.title == "Session debrief" && a.right == "65/100" && a.line == "1 fault, 2 unrelated changes");
        check(a.stage == 7 && a.stages == 10); // the bar: a lit part for every ten points
        check(b.title == "BBW fault" && b.right == "1/1" && b.icon == sw::Icon::brake);
        check(b.line == "Fixed in 3 laps, 1 wrong, asked" && b.tint == sw::Tint::amber && b.stages == 0);
        check(c.text == "Mechanical sense 65/100\n1 fault, 2 unrelated changes\n\nBBW fault\nFixed in 3 laps, 1 wrong, "
                        "asked\n1 lap late back to normal");
        check(sw::debrief_page(c, 3.9) == 0 && sw::debrief_page(c, 4.0) == 1 && sw::debrief_page(c, 8.0) == 0);
        check(sw::debrief_page(c, 19.9) >= 0 && sw::debrief_page(c, 20) == -1 && sw::debrief_page(c, -1) == -1);
    }
    // the outcomes and their colours
    {
        auto page = [](const sw::Debrief::Item &it) {
            sw::Debrief db;
            db.items.push_back(it);
            return sw::debrief_card(db).pages[1];
        };
        check(page(item("A", 1, 0, false, false, 0)).line == "Fixed in 1 lap");
        check(page(item("A", 1, 0, false, false, 0)).tint == sw::Tint::green);
        check(page(item("A", 0, 0, false, false, 0)).line == "Fixed on the same lap");
        check(page(item("A", -1, 0, false, false, 0, true)).line == "Fixed in the box");
        check(page(item("A", -1, 0, false, false, 0)).line == "Not fixed" && page(item("A", -1, 0, false, false, 0)).tint == sw::Tint::red);
        check(page(item("A", -1, 2, true, true, 0)).line == "Out of the race, 2 wrong, asked");
        check(page(item("A", 2, 0, false, true, 0)).tint == sw::Tint::red); // retired wins over everything else
        sw::Debrief db;
        db.items.push_back(item("A", 0, 0, false, false, 0));
        for (const auto &[score, tint, lit] : {std::tuple{100, sw::Tint::green, 10}, {80, sw::Tint::green, 8}, {79, sw::Tint::amber, 8},
                                               {50, sw::Tint::amber, 5}, {49, sw::Tint::red, 5}, {0, sw::Tint::red, 1}}) {
            db.score = score;
            const sw::ScreenModel m = sw::debrief_card(db).pages[0];
            check(m.tint == tint && m.stage == lit && m.line == "1 fault");
        }
    }
    // many faults: every page gets its time within the 20 s
    {
        sw::Debrief db;
        for (int i = 0; i < 8; ++i) db.items.push_back(item("Brake temp", i, i, i % 2 == 0, false, i));
        db.unrelated_touches = 1;
        const sw::DebriefCard c = sw::debrief_card(db);
        check(c.pages.size() == 9 && c.pages[8].right == "8/8" && c.pages[0].line == "8 faults, 1 unrelated change");
        std::set<int> seen;
        for (double t = 0; t < c.seconds; t += 0.25) seen.insert(sw::debrief_page(c, t));
        check(seen.size() == 9 && !seen.count(-1));
        check(sw::debrief_page(sw::DebriefCard{}, 0) == -1);
    }

    // the game layer: a debrief only when the engine ran and the session ended ("end")
    {
        sw::SessionInput in = race_input(5, 0);
        in.settings.frequency = sw::Freq::many;
        in.start_time = seed_with_fault(d, in);
        FakeIo io;
        sw::Game g(io);
        g.set_data(&d);
        check(!g.debrief());
        g.open();
        g.start(in);
        g.race_started();
        for (int lap = 1; lap <= 5; ++lap) drive_lap(g, in, lap);
        check(!g.debrief()); // not before it ends
        g.end("end");
        check(g.debrief() && g.debrief()->items.size() == 1);
        if (g.debrief() && !g.debrief()->items.empty()) {
            const sw::Debrief::Item &it = g.debrief()->items[0];
            const sw::Fault *f = nullptr;
            for (const sw::Fault &x : d.faults)
                if (x.name == it.fault) f = &x;
            check(f && it.title == f->title && it.row == f->row);
        }
        check(io.logged("debrief score " + std::to_string(g.debrief()->score) + " faults 1 touches 0"));
        g.end("unload"); // session.unload after session.end: the card stays
        check(g.debrief().has_value());
        g.open(); // the next session
        check(!g.debrief());
        // a restart and a run that was never started leave none
        g.start(in);
        g.end("restart");
        check(!g.debrief());
        g.end("unload");
        check(!g.debrief());
    }
    {   // practice: the engine is off, no card
        sw::SessionInput in = race_input(5, 0);
        in.kind = sw::Kind::other;
        FakeIo io;
        sw::Game g(io);
        g.set_data(&d);
        g.open();
        g.start(in);
        g.end("end");
        check(!g.debrief() && !io.logged("debrief score"));
    }
    {   // no data: the engine is off, no card
        sw::SessionInput in = race_input(5, 0);
        FakeIo io;
        sw::Game g(io);
        g.set_data(nullptr);
        g.open();
        g.start(in);
        g.end("end");
        check(!g.debrief());
    }
    {   // a clean race (no fault drawn): a debrief with no fault, so no score is shown
        sw::SessionInput in = race_input(5, 0);
        in.settings.frequency = sw::Freq::few;
        in.settings.rivals = false;
        int64_t clean = 0;
        for (int64_t t = 1; t <= 500 && !clean; ++t) {
            in.start_time = t;
            FakeIo probe;
            sw::Game pg(probe);
            pg.set_data(&d);
            pg.open();
            pg.start(in);
            bool mine = false;
            for (const sw::Planned &p : pg.engine()->planned()) mine = mine || p.car == 0;
            if (!mine) clean = t;
        }
        check(clean > 0);
        in.start_time = clean;
        FakeIo io;
        sw::Game g(io);
        g.set_data(&d);
        g.open();
        g.start(in);
        g.race_started();
        for (int lap = 1; lap <= 5; ++lap) drive_lap(g, in, lap);
        g.end("end");
        check(g.debrief() && g.debrief()->items.empty() && g.debrief()->score == 100);
        check(sw::debrief_card(*g.debrief()).pages[0].right == "No faults");
    }
}

// hud/slots.json says what plugin.cpp declares (draw.hpp's kSlot*): the card's size at 1080p.
void slot_tests()
{
    check(std::fabs(sw::kSlotRect[2] * 1920 - sw::kCardW) < 0.01 && std::fabs(sw::kSlotRect[3] * 1080 - sw::kCardH) < 0.01);
    swofty::json::Error err;
    const swofty::json::Value s = swofty::json::parse(read_file(addon_dir() / "hud" / "slots.json"), &err);
    check(err.ok());
    const swofty::json::Value &slot = s["hud.slot"][sw::kSlotId];
    check(slot.is_object());
    check(slot["name"].as_string() == sw::kSlotName);
    check(slot["anchor"].as_string() == sw::kSlotAnchor);
    const swofty::json::Value &r = slot["rect"];
    check(r.size() == 4);
    for (size_t i = 0; i < 4 && i < r.size(); ++i) check(std::fabs(r[i].as_double() - sw::kSlotRect[i]) < 1e-6);
    check(sw::kSlotRect[0] + sw::kSlotRect[2] <= 1.0f && sw::kSlotRect[1] + sw::kSlotRect[3] <= 1.0f);
    check(s["hud.slot"].size() == 1);
}

// The package ships the data the plugin reads (review fix 1): the packer only takes the manifest's
// operations.native[].files, so every path load_data() reads must be under one of them.
void manifest_tests()
{
    swofty::json::Error err;
    const swofty::json::Value m = swofty::json::parse(read_file(addon_dir() / "swofty.json"), &err);
    check(m["compat"]["launcher"].as_string() == ">=1.13.18"); // keybind, action and visible_when options need it
    check(err.ok());
    std::vector<std::string> shipped;
    const swofty::json::Value &native = m["operations"]["native"];
    for (size_t i = 0; i < native.size(); ++i) {
        const swofty::json::Value &files = native[i]["files"];
        for (size_t j = 0; j < files.size(); ++j) shipped.push_back(std::string(files[j].as_string()));
    }
    auto covered = [&](const std::string &path) {
        for (const std::string &f : shipped)
            if (path == f || (!f.empty() && f.back() == '/' && path.rfind(f, 0) == 0)) return true;
        return false;
    };
    check(covered(sw::kDataEras) && covered(sw::kDataTeams));
    std::vector<std::string> paths{sw::kDataEras, sw::kDataTeams};
    int faults = 0;
    for (const auto &entry : std::filesystem::directory_iterator(addon_dir() / sw::kDataFaults))
        if (entry.path().extension() == ".json") {
            paths.push_back(std::string(sw::kDataFaults) + "/" + entry.path().filename().string());
            faults++;
        }
    check(faults > 0);
    for (const std::string &p : paths) {
        if (!covered(p)) std::printf("FALLO: %s is not in operations.native[].files\n", p.c_str()), failures++;
        if (!std::filesystem::exists(addon_dir() / p)) std::printf("FALLO: %s missing\n", p.c_str()), failures++;
    }
    // the font the screen loads is shipped, with its licence
    for (const char *f : {"data/fonts/BarlowSemiCondensed-Medium.ttf", "data/fonts/BarlowSemiCondensed-SemiBold.ttf", "data/fonts/OFL.txt"})
        check(covered(f) && std::filesystem::exists(addon_dir() / f));
    // the quick fix's settings: a key of the player's (none at first), a wheel's button and how it is learnt
    auto option = [&](const char *id) -> const swofty::json::Value & {
        static const swofty::json::Value none;
        for (size_t i = 0; i < m["options"].size(); ++i)
            if (m["options"][i]["id"].as_string() == id) return m["options"][i];
        return none;
    };
    const swofty::json::Value &key = option("quick_button"), &wheel = option("quick_wheel"), &set = option("set_wheel");
    check(key["type"].as_string() == "keybind" && key["default"].as_string() == "none");
    check(wheel["type"].as_string() == "toggle" && !wheel["default"].as_bool(true));
    check(set["type"].as_string() == "action" && set["visible_when"]["option"].as_string() == "quick_wheel" &&
          set["visible_when"]["equals"].as_bool(false));
    for (const swofty::json::Value *o : {&key, &wheel, &set})
        check((*o)["binds"].as_string() == "native" && (*o)["in_session"].as_bool(false));
    const swofty::json::Value &voice = option("voice");
    check(voice["type"].as_string() == "toggle" && voice["default"].as_bool(false) && voice["binds"].as_string() == "native");
    // practice: a list with every fault of the data, once per name, and its button
    const swofty::json::Value &pick = option("practice_fault"), &go = option("practice_start");
    check(pick["type"].as_string() == "choice" && pick["default"].as_string() == "random" && pick["values"].size() <= 32);
    check(go["type"].as_string() == "action" && pick["in_session"].as_bool(false) && go["in_session"].as_bool(false));
    {
        const sw::Data d = real_data();
        std::set<std::string> want{"random"}, names, got;
        for (const sw::Fault &f : d.faults)
            if (names.insert(f.name).second) want.insert(f.id.size() > 5 && f.id.ends_with("_2026") ? f.id.substr(0, f.id.size() - 5) : f.id);
        for (size_t i = 0; i < pick["values"].size(); ++i) {
            const std::string v(pick["values"][i]["value"].as_string()), label(pick["values"][i]["label"].as_string());
            got.insert(v);
            for (const sw::Fault &f : d.faults)
                if (f.id == v) check(label == f.title);
        }
        check(got == want && got.size() == pick["values"].size());
    }
    // the Always show setting: a toggle, off, live
    bool always = false;
    for (size_t i = 0; i < m["options"].size(); ++i) {
        const swofty::json::Value &o = m["options"][i];
        if (o["id"].as_string() == "always_show")
            always = o["type"].as_string() == "toggle" && !o["default"].as_bool(true) && o["binds"].as_string() == "native";
        check(o["description"].as_string().size() <= 255);
    }
    check(always);
    // the voice: one 16-bit mono WAV per line of the engineer's, none missing and none left over, with Kokoro's licence
    check(covered("LICENSE-KOKORO") && read_file(addon_dir() / "LICENSE-KOKORO").find("Apache License") != std::string::npos);
    std::set<std::string> files;
    for (const auto &e : std::filesystem::directory_iterator(addon_dir() / "audio")) files.insert("audio/" + e.path().filename().string());
    for (const std::string &line : sw::spoken_lines(real_data())) {
        const std::string path = sw::clip_path(line);
        if (!files.erase(path) || !covered(path)) std::printf("FALLO: no audio for \"%s\"\n", line.c_str()), failures++;
        const std::string wav = read_file(addon_dir() / path);
        check(wav.size() > 24000 && wav.rfind("RIFF", 0) == 0 && wav.compare(8, 4, "WAVE") == 0 && wav[20] == 1 && wav[22] == 1 && wav[34] == 16);
    }
    check(files.empty());
    // the Retirements option tells the exception: ignoring the fuel-flow sensor (dsq_if_ignored) disqualifies anyway
    const swofty::json::Value &opts = m["options"];
    bool told = false;
    for (size_t i = 0; i < opts.size(); ++i)
        if (opts[i]["id"].as_string() == "retirements") {
            const std::string desc(opts[i]["description"].as_string());
            told = desc.find("fuel-flow sensor") != std::string::npos && desc.find("2014-2025") != std::string::npos;
        }
    check(told);
}


// Task 9: the team's trust (src/trust.cpp): the rule, the file, the career key (Silly Season 1.1.51's).
void trust_tests()
{
    // next_trust: trust + (score - 60) / 5 (C++ division: toward zero), within 0-100
    check(sw::next_trust(50, 60) == 50 && sw::next_trust(50, 100) == 58 && sw::next_trust(50, 0) == 38);
    check(sw::next_trust(50, 64) == 50 && sw::next_trust(50, 65) == 51 && sw::next_trust(50, 69) == 51 && sw::next_trust(50, 70) == 52);
    check(sw::next_trust(50, 59) == 50 && sw::next_trust(50, 56) == 50); // -4/5 and -1/5 are 0 (toward zero)
    check(sw::next_trust(50, 55) == 49 && sw::next_trust(50, 51) == 49 && sw::next_trust(50, 50) == 48);
    check(sw::next_trust(50, 11) == 41 && sw::next_trust(50, 10) == 40); // -49/5 = -9, -50/5 = -10
    check(sw::next_trust(100, 100) == 100 && sw::next_trust(95, 100) == 100 && sw::next_trust(100, 0) == 88);
    check(sw::next_trust(0, 0) == 0 && sw::next_trust(5, 0) == 0 && sw::next_trust(0, 100) == 8);
    check(sw::next_trust(0, 60) == 0 && sw::next_trust(100, 60) == 100);
    check(sw::next_trust(150, 60) == 100 && sw::next_trust(-7, 60) == 0); // a stray value comes back in range
    // the file: missing, broken, other shapes = 50, never a crash
    const std::string key = "f1_career_2025.driver_career:748422188a9baea0";
    check(sw::kTrustStart == 50 && std::string(sw::kTrustFile) == "trust.json");
    for (const char *bad : {"", "not json", "{", "{\"a\":", "[1,2,3]", "42", "null", "\"x\"", "{}", "\xff\xfe{}",
                            "{\"f1_career_2025.driver_career:748422188a9baea0\":\"72\"}",
                            "{\"f1_career_2025.driver_career:748422188a9baea0\":null}",
                            "{\"f1_career_2025.driver_career:748422188a9baea0\":[72]}",
                            "{\"other\":72}"})
        check(sw::trust_of(bad, key) == 50);
    check(sw::trust_of("{\"f1_career_2025.driver_career:748422188a9baea0\":72}", key) == 72);
    check(sw::trust_of("{\"k\":150}", "k") == 100 && sw::trust_of("{\"k\":-5}", "k") == 0 && sw::trust_of("{\"k\":0}", "k") == 0);
    check(sw::trust_of("{\"k\":71.6}", "k") == 72 && sw::trust_of("{\"k\":1e300}", "k") == 100);
    check(sw::trust_of("{\"k\":72}", "") == 50);
    // writing keeps the other careers; a broken file starts again from {}
    std::string f = sw::with_trust("", key, 55);
    check(sw::trust_of(f, key) == 55);
    f = sw::with_trust(f, "dc-00070000", 31);
    check(sw::trust_of(f, key) == 55 && sw::trust_of(f, "dc-00070000") == 31);
    f = sw::with_trust(f, key, 60);
    check(sw::trust_of(f, key) == 60 && sw::trust_of(f, "dc-00070000") == 31);
    check(swofty::json::parse(f).size() == 2);
    const std::string from_broken = sw::with_trust("{\"x\": 1,", key, 44);
    check(sw::trust_of(from_broken, key) == 44 && swofty::json::parse(from_broken).size() == 1);
    check(sw::trust_of(sw::with_trust("[1]", key, 44), key) == 44);
    check(sw::trust_of(sw::with_trust("{\"k\":\"bad\",\"j\":3}", "k", 70), "k") == 70);
    check(sw::trust_of(sw::with_trust("", key, 140), key) == 100 && sw::trust_of(sw::with_trust("", key, -3), key) == 0);
    // a broken file is told apart (plugin.cpp keeps a copy of it before starting it again)
    check(!sw::trust_file_broken("") && !sw::trust_file_broken("{}") && !sw::trust_file_broken(f));
    check(sw::trust_file_broken("{") && sw::trust_file_broken("[1]") && sw::trust_file_broken("not json"));
    // the stable log line
    check(sw::trust_line(key, 50, 58, 100) == "trust " + key + " 50 -> 58 score 100");
    check(sw::trust_line("dc-00070000", 3, 0, 12) == "trust dc-00070000 3 -> 0 score 12");

    // Ruling 11: only a session where the player had a fault moves the trust; a faultless one writes nothing
    {
        const std::string file = sw::with_trust("", key, 64);
        sw::TrustStep st = sw::trust_step(file, key, 100, 0);
        check(!st.write && st.old_trust == 64 && st.new_trust == 64);
        check(st.line == "trust " + key + " 64 unchanged score 100 faults 0");
        st = sw::trust_step(file, key, 40, 0); // a low score with no fault (unrelated touches) moves nothing either
        check(!st.write && st.new_trust == 64 && st.line == "trust " + key + " 64 unchanged score 40 faults 0");
        st = sw::trust_step(file, key, 100, 1);
        check(st.write && st.old_trust == 64 && st.new_trust == 72 && st.line == "trust " + key + " 64 -> 72 score 100");
        check(sw::trust_of(st.text, key) == 72);
        st = sw::trust_step("{broken", key, 30, 2); // a broken file: from 50
        check(st.write && st.old_trust == 50 && st.new_trust == 44 && sw::trust_of(st.text, key) == 44);
        st = sw::trust_step("", key, 100, 0);
        check(!st.write && st.old_trust == 50 && st.text.empty());
    }

    // the career key: the career's own id, unless the core names it by the tracker's key
    check(sw::tracker_key("dc-00070000") && sw::tracker_key("mt-00020000-00070000"));
    check(!sw::tracker_key(key) && !sw::tracker_key("") && !sw::tracker_key("xdc-00070000"));
    {
        const sw::CareerKey k = sw::career_key(key, "", "f1_career_2025");
        check(k.key == key && std::string(k.from) == "id");
        check(sw::career_key("", "", "f1_career_2025").key.empty());
    }
    // driver 7 (0x0007 << 16), profile "p1": two slots of the driver; the one played last wins
    auto entry = [](const char *career, const char *slot, const char *mode, int driver, int team, int64_t played,
                    const char *profile = "p1", const char *status = "present", bool hidden = false,
                    const char *content = "f1_career_2025") {
        swofty::json::Value e = swofty::json::Value::object();
        e["career"] = career;
        e["slot"] = slot;
        e["mode"] = mode;
        e["driver_raw"] = driver;
        e["team_raw"] = team;
        e["last_played"] = played;
        e["profile"] = profile;
        e["status"] = status;
        e["hidden"] = hidden;
        e["content"] = content;
        return e;
    };
    auto index = [](std::initializer_list<swofty::json::Value> entries) {
        swofty::json::Value v = swofty::json::Value::object();
        swofty::json::Value &list = v["careers"];
        list = swofty::json::Value::array();
        for (const auto &e : entries) list.push_back(e);
        return swofty::json::dump(v);
    };
    const std::string tracker = "dc-00070000";
    {
        const std::string idx = index({entry("dc-00070000", "", "driver_career", 7, -1, 0),
                                       entry("f1_career_2025.driver_career:aaaa", "aaaa", "driver_career", 7, 2, 100),
                                       entry("f1_career_2025.driver_career:bbbb", "bbbb", "driver_career", 7, 3, 300),
                                       entry("f1_career_2025.driver_career:cccc", "cccc", "driver_career", 8, 3, 900),
                                       entry("f1_career_2025.driver_career:dddd", "dddd", "driver_career", 7, 3, 950, "p2"),
                                       entry("f1_career_2025.driver_career:eeee", "eeee", "driver_career", 7, 3, 960, "p1", "missing"),
                                       entry("f1_career_2025.driver_career:ffff", "ffff", "driver_career", 7, 3, 970, "p1", "present", true),
                                       entry("other_group.driver_career:gggg", "gggg", "driver_career", 7, 3, 980, "p1", "present", false, "other_group"),
                                       entry("f1_career_2025.my_team:hhhh", "hhhh", "my_team", 7, 3, 990)});
        const sw::CareerKey k = sw::career_key(tracker, idx, "f1_career_2025");
        check(k.key == "f1_career_2025.driver_career:bbbb" && std::string(k.from) == "slot");
        // the same career loaded from the save list is named by its slot: the same key both ways
        check(sw::career_key("f1_career_2025.driver_career:bbbb", idx, "f1_career_2025").key == k.key);
    }
    // a slot the core has only listed ("<mode>:<slot>") takes the name of its data group's loaded careers, else
    // "<group>.<mode>"
    {
        const std::string idx = index({entry("driver_career:bbbb", "bbbb", "driver_career", 7, 3, 300),
                                       entry("f1_career_2025_save.driver_career:zzzz", "zzzz", "driver_career", 9, 3, 100)});
        check(sw::career_key(tracker, idx, "f1_career_2025").key == "f1_career_2025_save.driver_career:bbbb");
        const std::string alone = index({entry("driver_career:bbbb", "bbbb", "driver_career", 7, 3, 300)});
        check(sw::career_key(tracker, alone, "f1_career_2025").key == "f1_career_2025.driver_career:bbbb");
    }
    // My Team: the driver and the team
    {
        const std::string mt = "mt-00030000-00070000";
        const std::string idx = index({entry("f1_career_2025.my_team:aaaa", "aaaa", "my_team", 7, 4, 500),
                                       entry("f1_career_2025.my_team:bbbb", "bbbb", "my_team", 7, 3, 100),
                                       entry("f1_career_2025.driver_career:cccc", "cccc", "driver_career", 7, 3, 900)});
        check(sw::career_key(mt, idx, "f1_career_2025").key == "f1_career_2025.my_team:bbbb");
    }
    // no index, a broken one, or no slot of the driver: the tracker's key itself
    for (const std::string &idx : {std::string(), std::string("{"), std::string("{\"careers\":5}"),
                                   index({entry("f1_career_2025.driver_career:cccc", "cccc", "driver_career", 8, 3, 900)})}) {
        const sw::CareerKey k = sw::career_key(tracker, idx, "f1_career_2025");
        check(k.key == tracker && std::string(k.from) == "tracker");
    }
    check(sw::career_key("dc-0007", "", "g").key == "dc-0007"); // a malformed tracker key names no driver

    // Fix rounds 1-2: the loaded career's trust key follows the career's id (Silly Season's provisional market and
    // follow_career_id, SS plugin.cpp 427-440 and 816-873). A career created this launch is named by the tracker's
    // key until its first save: its trust is kept under "<tracker>:new" (50 at first), never under the same driver's
    // other career, and follows it to its own slot once the index lists a slot of the driver that was not there when
    // it was created; the plugin asks at every save, at career.unloaded and at each session start.
    {
        const std::string g = "f1_career_2025";
        const std::string before = index({entry("dc-00070000", "", "driver_career", 7, -1, 0),
                                          entry("f1_career_2025.driver_career:bbbb", "bbbb", "driver_career", 7, 3, 300)});
        sw::CareerTrack t;
        check(sw::track_created(t, tracker, before, g) == tracker + ":new");
        check(t.raw == tracker && t.waiting && t.before.count("bbbb") == 1 && t.key == tracker + ":new");
        // the game loads the career it just created: the same tracker key, kept (no slot lookup)
        check(sw::track_loaded(t, tracker, before, g) && t.key == tracker + ":new");
        // not saved yet: it stays provisional (plain career_key would give the other career's slot: the bug)
        check(sw::track_now(t, tracker, before) == tracker + ":new");
        check(sw::career_key(tracker, before, g).key == "f1_career_2025.driver_career:bbbb");
        // saved: a new slot of the driver; the old one, played later, is still not taken
        const std::string after =
            index({entry("dc-00070000", "", "driver_career", 7, -1, 0),
                   entry("f1_career_2025.driver_career:bbbb", "bbbb", "driver_career", 7, 3, 999),
                   entry("f1_career_2025.driver_career:nnnn", "nnnn", "driver_career", 7, 3, 500)});
        const std::string now = sw::track_now(t, tracker, after);
        check(now == "f1_career_2025.driver_career:nnnn");
        // track_now changes nothing: a failed move is tried again at the next save
        check(t.waiting && t.slot.empty() && t.key == tracker + ":new");
        check(sw::track_now(t, tracker, after) == now);
        sw::track_commit(t, now); // the move succeeded
        check(!t.waiting && t.slot == now && t.key == now);
        check(sw::track_now(t, tracker, after) == now && sw::track_now(t, tracker, "") == now);
        // the core names the career by its slot after the save: the same key
        check(sw::track_now(t, "f1_career_2025.driver_career:nnnn", after) == now);
        // another career loaded: the track is dropped, its own key comes from career_key
        check(!sw::track_loaded(t, "f1_career_2025.driver_career:bbbb", after, g) && t.raw.empty() && !t.waiting);
        check(t.key == "f1_career_2025.driver_career:bbbb");
        // ... and loading by Continue maps the tracker key to the slot played last, as before
        check(!sw::track_loaded(t, tracker, after, g) && t.key == "f1_career_2025.driver_career:bbbb");
        check(sw::track_now(t, tracker, after) == "f1_career_2025.driver_career:bbbb");
    }
    {
        // the core's id moves away from the tracker key at the first save (current() names the slot): the provisional
        // value follows it even if the index does not list the slot yet (SS market_id_now returns `now`)
        const std::string g = "f1_career_2025";
        sw::CareerTrack t;
        sw::track_created(t, tracker, index({entry("dc-00070000", "", "driver_career", 7, -1, 0)}), g);
        check(sw::track_now(t, "f1_career_2025.driver_career:qqqq", "") == "f1_career_2025.driver_career:qqqq");
        sw::track_commit(t, "f1_career_2025.driver_career:qqqq");
        check(t.key == "f1_career_2025.driver_career:qqqq" && !t.waiting);
        // the empty id (no career named right now) changes nothing
        check(sw::track_now(t, "", "") == t.key);
    }
    {
        // not a tracker key, or an unreadable index: nothing to track (SS keeps the id as it is)
        const std::string g = "f1_career_2025";
        sw::CareerTrack u;
        check(sw::track_created(u, key, "", g) == key && u.raw.empty() && u.key == key);
        check(sw::track_now(u, key, "") == key);
        check(sw::track_created(u, tracker, "", g) == tracker && u.raw.empty());
        // a created career whose index cannot be read later: it stays provisional
        sw::CareerTrack w;
        sw::track_created(w, tracker, index({entry("dc-00070000", "", "driver_career", 7, -1, 0)}), g);
        check(sw::track_now(w, tracker, "") == tracker + ":new" && w.waiting);
        sw::track_reset(w); // career.unloaded, after its last move
        check(w.raw.empty() && !w.waiting && w.before.empty() && w.key.empty());
        // nothing loaded: track_now gives the id as it is
        check(sw::track_now(w, tracker, "") == tracker);
    }
    // moving the value: the new key gets it; the provisional key goes, an ordinary one stays (SS retires only
    // provisional ids)
    {
        const std::string f = sw::with_trust(sw::with_trust("", "dc-00070000:new", 66), "other", 20);
        sw::TrustMove m = sw::move_trust(f, "dc-00070000:new", "slot:nnnn");
        check(m.moved && m.trust == 66 && sw::trust_of(m.text, "slot:nnnn") == 66 && sw::trust_of(m.text, "other") == 20);
        check(!swofty::json::parse(m.text).contains("dc-00070000:new"));
        m = sw::move_trust(f, "other", "slot:x");
        check(m.moved && sw::trust_of(m.text, "slot:x") == 20 && sw::trust_of(m.text, "other") == 20);
        m = sw::move_trust(f, "nothing:new", "slot:nnnn"); // nothing to move
        check(!m.moved && m.text.empty());
    }
    // a new career never inherits an old "<tracker>:new" value (one left by a career unloaded before its first save)
    {
        const std::string f = sw::with_trust(sw::with_trust("", "dc-00070000:new", 12), "other", 20);
        sw::TrustMove m = sw::forget_trust(f, "dc-00070000:new");
        check(m.moved && sw::trust_of(m.text, "dc-00070000:new") == 50 && sw::trust_of(m.text, "other") == 20);
        check(!swofty::json::parse(m.text).contains("dc-00070000:new"));
        check(!sw::forget_trust(f, "dc-00080000:new").moved && !sw::forget_trust("{", "x").moved);
        check(sw::provisional_trust_key("dc-00070000:new") && !sw::provisional_trust_key("dc-00070000") &&
              !sw::provisional_trust_key("f1_career_2025.driver_career:nnnn"));
    }
    // the file's state: only a really absent file is empty; one that is there but unreadable is never rewritten
    {
        using sw::FileIs;
        using sw::Io;
        check(sw::trust_file_is(Io::ok, Io::ok) == FileIs::there);
        check(sw::trust_file_is(Io::invalid, Io::invalid) == FileIs::absent);   // size says missing
        check(sw::trust_file_is(Io::invalid, Io::ok) == FileIs::unreadable);    // there, but the read failed
        check(sw::trust_file_is(Io::late, Io::late) == FileIs::unreadable);
        check(sw::trust_file_is(Io::unavailable, Io::unavailable) == FileIs::unreadable);
        check(sw::trust_file_is(Io::invalid, Io::late) == FileIs::unreadable);
    }
}

// A player's report (25 Dec): View Highlights after a race started a run of its own, with two faults, and the engineer spoke.
// The game ends the race's session as a restart and plays it back in a new one, so the race's debrief was lost too.
void playback_tests(const sw::Data &real)
{
    const double dt = 1.0 / 60;
    {   // a normal start: the replay state for 0.04 s while it loads, the intro, then the lights
        sw::Playback p;
        for (int i = 0; i < 3; ++i) p.step(dt, false, true);
        check(!p.on() && p.replay());
        for (int i = 0; i < 600; ++i) p.step(dt, false, false);
        check(!p.on() && !p.replay() && !p.drove());
        p.step(dt, true, false);
        for (int i = 0; i < 600; ++i) p.step(dt, false, true); // a flashback's replay
        check(p.drove() && !p.on() && p.replay());
        p.reset();
        p.step(5.0, false, true); // one long frame while it loads
        check(!p.on());
    }
    {   // the highlights, with a cut between two clips; driving always ends it
        sw::Playback p;
        for (int i = 0; i < 60; ++i) p.step(dt, false, true);
        check(p.on());
        for (int i = 0; i < 60; ++i) p.step(dt, false, false);
        check(p.on());
        p.step(dt, true, false);
        check(!p.on() && p.drove());
    }
    const sw::Data d = tiny_data(real, false, false);
    sw::SessionInput in = race_input(30, 0);
    in.settings.frequency = sw::Freq::many;
    in.start_time = seed_with_fault(d, in, "t_bbw");
    check(in.start_time > 0);
    auto race = [&](sw::Game &g, FakeIo &io) {
        g.set_data(&d);
        g.open();
        g.start(in);
        g.driven();
        for (int lap = 1; lap <= 30; ++lap)
            for (int s = 0; s < 3; ++s) frame_at(g, in, lap, s);
        check(!g.engine()->debrief().items.empty());
        g.end("restart"); // the game's word for "View Highlights"
        check(!g.debrief() && io.on.empty());
    };
    {   // the highlights, twice, and out: nothing on the car, and the race's debrief once, at the end
        FakeIo io;
        sw::Game g(io);
        race(g, io);
        const size_t done = io.history.size(), said = io.radios.size();
        const sw::Saved saved = g.saved();
        for (int times = 0; times < 2; ++times) {
            g.open();
            if (times == 1) g.start(in); // the replay's state came late: a run had started
            g.playback();
            check(!g.started() && !g.running() && g.debrief());
            if (times == 0) check(io.history.size() == done && io.radios.size() == said);
            if (times == 0) g.end("restart");
            if (times == 0) check(!g.debrief());
        }
        g.end("end");
        check(g.debrief() && !g.debrief()->items.empty() && io.on.empty());
        check(g.saved() == saved); // no race more for the count of races without faults
        g.open();
        check(!g.debrief());
        g.playback(); // a saved replay later: that race is told already
        check(!g.debrief());
    }
    {   // a real restart: that race is over for good
        FakeIo io;
        sw::Game g(io);
        race(g, io);
        g.open();
        g.start(in);
        g.driven();
        g.end("unload");
        g.open();
        g.playback();
        check(!g.debrief());
    }
}

// A player's report (25 Dec, a 2014 car in career mode): after HARVEST ONLY the battery's percentage was a very long number
// and the MGU-K and the energy store were broken in HQ. The game divides by ers.max_deploy_power, and we set it to 0.
void on_car_tests(const sw::Data &d)
{
    auto all_modes = [](const std::vector<sw::EffectSpec> &fx, float left) {
        std::set<std::string> modes;
        for (const sw::EffectSpec &e : fx)
            if (e.op == 'x' && std::fabs(e.value - left) < 0.001f) modes.insert(e.field);
        return fx.size() == 4 && modes == std::set<std::string>{"ers.deploy_scale.none", "ers.deploy_scale.medium",
                                                                "ers.deploy_scale.overtake", "ers.deploy_scale.hotlap"};
    };
    check(all_modes(sw::on_car({"ers.max_deploy_power", 's', 0}, 126300), 0));
    check(all_modes(sw::on_car({"ers.max_deploy_power", 's', 63150}, 126300), 0.5f));
    check(all_modes(sw::on_car({"ers.max_deploy_power", 'x', 0.42f}, 350000), 0.42f));
    check(all_modes(sw::on_car({"ers.max_deploy_power", 's', 100000}, 60000), 1)); // never more than the car has
    check(all_modes(sw::on_car({"ers.max_deploy_power", 's', 60000}, -1), 0.5f));  // the car's own not known
    const auto same = sw::on_car({"engine.power_scale", 'x', 0.96f}, 126300);
    check(same.size() == 1 && same[0].field == "engine.power_scale" && same[0].value == 0.96f);
    // no effect of the catalogue leaves the car with one of the game's divisors changed, or a harvest of 0
    auto safe = [&](const sw::Fault &f, const std::vector<sw::EffectSpec> &fx) {
        for (const sw::EffectSpec &e : fx)
            for (float power : {-1.0f, 60000.0f, 126300.0f, 350000.0f})
                for (const sw::EffectSpec &x : sw::on_car(e, power))
                    if (x.field == "ers.max_deploy_power" || (x.field == "ers.harvest_scale" && !(x.value > 0)) || !std::isfinite(x.value))
                        std::printf("FALLO: %s puts %s at %g on the car\n", f.id.c_str(), x.field.c_str(), double(x.value)), failures++;
    };
    for (const sw::Fault &f : d.faults) {
        for (const sw::Stage &s : f.stages) safe(f, s.effects);
        safe(f, f.fix_cost);
        safe(f, f.sequel);
    }
}

} // namespace

int main()
{
    debounce_tests();
    helper_tests();
    manifest_tests();
    const sw::Data d = real_data();
    check(!d.eras.empty() && !d.faults.empty());
    car_spec_tests(d);
    era_tests(d);
    race_tests(d);
    row_tests(d);
    pit_tests(d);
    restart_tests(d);
    retire_tests(d);
    mode_tests(d);
    screen_tests(d);
    quick_tests(d);
    first_race_tests(d);
    sign_tests(d);
    practice_tests(d);
    voice_tests(d);
    debrief_tests(d);
    rival_tests(d);
    rival_off_tests(d);
    slot_tests();
    on_car_tests(d);
    playback_tests(d);
    trust_tests();
    std::printf("plugin_test: %d fallos\n", failures);
    return failures ? 1 : 0;
}
