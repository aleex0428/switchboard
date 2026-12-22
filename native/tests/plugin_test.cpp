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
#include "../src/engine.hpp"
#include "../src/era.hpp"
#include "../src/game.hpp"
#include "../src/trust.hpp"
#include "../src/widget.hpp"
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
    std::string radio(int, const std::string &t) override
    {
        radios.push_back(t);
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
    check(sw::kind_from_live_type(1) == sw::Kind::other && sw::kind_from_live_type(18) == sw::Kind::other);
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
        R"({"id":"t_bbw","name":"T BBW","row":"brake","eras":["hybrid_2014"],"needs":["bbw"],"weight":1,)"
        R"("rival_pace":0.5,"stages":[{"after":0,"effects":[{"field":"brakes.pressure","op":"x","value":0.9}],)"
        R"("message":"m1"},{"after":6,"effects":[{"field":"brakes.pressure","op":"x","value":0.8}],"message":"m2"},)"
        R"({"after":6,"effects":[{"field":"brakes.bias","op":"x","value":0.9}],"retire":true,"message":"m3"}],)"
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
    in.start_time = seed_with_fault(d, in, "t_bbw");
    check(in.start_time > 0);
    if (!in.start_time) return;
    FakeIo io;
    sw::Game g(io);
    g.set_data(&d);
    g.open();
    g.start(in);
    g.race_started();
    for (int lap = 1; lap <= 30; ++lap) drive_lap(g, in, lap);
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
        check(g.widget().title == "SWITCHBOARD OFF" && g.widget().message == "ONLINE SESSION");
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

// The widget (Task 5): Game -> model, its "widget ..." log lines (once per change), a synthetic rival notice, and the
// slot record the paint callback reads.
int count_logs(const FakeIo &io, std::string_view what)
{
    int n = 0;
    for (const std::string &l : io.logs)
        if (l.find(what) != std::string::npos) n++;
    return n;
}

// No "widget ..." line is logged twice in a row with nothing between (log only on change).
bool widget_lines_change(const FakeIo &io)
{
    std::string last;
    for (const std::string &l : io.logs) {
        if (l.rfind("widget ", 0) != 0) continue;
        if (l == last) {
            std::printf("  repeated: %s\n", l.c_str());
            return false;
        }
        last = l;
    }
    return true;
}

void widget_tests(const sw::Data &d)
{
    sw::SessionInput in = race_input(5, 0);
    in.settings.frequency = sw::Freq::many;
    in.start_time = seed_with_fault(d, in);
    check(in.start_time > 0);
    // no session, then a running race: idle until the fault, the fault's name and countdown, all gone at the end
    {
        FakeIo io;
        sw::Game g(io);
        g.set_data(&d);
        check(!g.widget().visible);
        g.open();
        check(!g.widget().visible); // session.start, the cars not on track yet
        g.start(in);
        g.race_started();
        sw::WidgetModel w = g.widget();
        check(w.visible && w.title == "SYSTEMS OK" && w.leds[0] == sw::Led::green);
        bool saw_fault = false;
        for (int lap = 1; lap <= 5; ++lap) {
            drive_lap(g, in, lap);
            const sw::EngineView v = g.engine() ? g.engine()->view() : sw::EngineView{};
            w = g.widget();
            if (v.fault && v.stage > 0) {
                saw_fault = true;
                check(w.title == sw::lcd_text(v.name));
                check(w.leds[0] == (v.stage < v.stages ? sw::Led::amber : sw::Led::red));
                check(v.left == 0 || w.right == std::to_string(v.left) + (v.left == 1 ? " LAP" : " LAPS"));
            }
        }
        check(saw_fault);
        check(io.logged("widget fault 1 stage 1/"));
        check(widget_lines_change(io));
        // more frames with nothing new: no more widget lines
        const int before = count_logs(io, "widget ");
        for (int i = 0; i < 20; ++i) g.frame(0.1, {});
        check(count_logs(io, "widget ") == before);
        g.end("end");
        check(!g.widget().visible);
    }
    // a synthetic rival notice: shown 6 s of session time with the blue LEDs, logged once on and once off
    {
        FakeIo io;
        sw::Game g(io);
        g.set_data(&d);
        g.open();
        g.start(in);
        g.race_started();
        g.frame(1.0, {});
        g.rival_notice(2, "ISSUE \xC2\xB7 VER \xC2\xB7 -0.8 s/lap");
        sw::WidgetModel w = g.widget();
        check(w.rival == "ISSUE \xC2\xB7 VER \xC2\xB7 -0.8 S/LAP");
        check(w.leds[8] == sw::Led::blue && w.leds[9] == sw::Led::blue);
        check(io.logged("rival car 2 text ISSUE"));
        check(count_logs(io, "widget rival on text ISSUE \xC2\xB7 VER \xC2\xB7 -0.8 S/LAP") == 1);
        for (int i = 0; i < 59; ++i) g.frame(0.1, {}); // 5.9 s
        check(!g.widget().rival.empty());
        check(count_logs(io, "widget rival") == 1);
        for (int i = 0; i < 2; ++i) g.frame(0.1, {});
        check(g.widget().rival.empty() && g.widget().leds[9] != sw::Led::blue);
        check(count_logs(io, "widget rival off") == 1);
        for (int i = 0; i < 20; ++i) g.frame(0.1, {});
        check(count_logs(io, "widget rival") == 2);
        // a second notice replaces the first and starts its own 6 s
        g.rival_notice(1, "RETIRED \xC2\xB7 ALO \xC2\xB7 MGU-K");
        g.frame(3.0, {});
        g.rival_notice(2, "ISSUE \xC2\xB7 VER \xC2\xB7 -0.8 S/LAP");
        g.frame(4.0, {});
        check(g.widget().rival == "ISSUE \xC2\xB7 VER \xC2\xB7 -0.8 S/LAP");
        check(count_logs(io, "widget rival on text RETIRED") == 1);
        check(widget_lines_change(io));
        // the session ends: no notice in the next one
        g.end("end");
        g.open();
        g.start(in);
        check(g.widget().rival.empty());
    }
    // the engine off: a room and no data say so, practice draws nothing
    {
        FakeIo io;
        sw::Game g(io);
        g.set_data(&d);
        g.open();
        sw::SessionInput m = in;
        m.room = "host";
        g.start(m);
        sw::WidgetModel w = g.widget();
        check(w.visible && w.title == "SWITCHBOARD OFF" && w.message == "ONLINE SESSION");
        check(io.logged("widget off multiplayer"));
        g.rival_notice(1, "RETIRED \xC2\xB7 ALO \xC2\xB7 MGU-K"); // off: not shown
        check(g.widget().rival.empty());
        m.room.clear();
        m.kind = sw::Kind::other;
        g.start(m);
        check(!g.widget().visible && io.logged("widget off practice"));
    }
    {
        FakeIo io;
        sw::Game g(io);
        g.set_data(nullptr);
        g.open();
        g.start(in);
        check(g.widget().visible && g.widget().message == "DATA NOT LOADED");
        check(io.logged("widget off no_data"));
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
        check(g.widget().reduced && g.widget().visible);
        check(sw::layout(g.widget(), sw::kCols, 0)[2].left == "REDUCED MODE");
        check(count_logs(io, "widget reduced") == 1);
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
            if (g.widget().rival.rfind("ISSUE " + dot + " ", 0) == 0 && g.widget().leds[9] == sw::Led::blue) notice = true;
        }
        check(pace && notice);
        check(io.logged("rival car ") && io.logged(" text ISSUE " + dot + " "));
        check(io.logged("widget rival on text ISSUE " + dot + " "));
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

// Task 5 carry-over: a notice on screen when the session ends or restarts is logged off (on/off lines pair up).
void rival_off_tests(const sw::Data &d)
{
    sw::SessionInput in = race_input(5, 1);
    in.settings.rivals = false; // only the synthetic notice
    {
        FakeIo io;
        sw::Game g(io);
        g.set_data(&d);
        g.open();
        g.start(in);
        g.race_started();
        g.frame(1.0, {});
        g.rival_notice(2, "ISSUE \xC2\xB7 VET \xC2\xB7 -0.8 S/LAP");
        check(count_logs(io, "widget rival on") == 1 && count_logs(io, "widget rival off") == 0);
        g.end("menu");
        check(count_logs(io, "widget rival off") == 1);
        // before the session end line
        size_t off = 0, end = 0;
        for (size_t i = 0; i < io.logs.size(); ++i) {
            if (io.logs[i] == "widget rival off") off = i;
            if (io.logs[i].rfind("session end reason menu", 0) == 0) end = i;
        }
        check(off > 0 && off < end);
        g.end("unload"); // nothing on screen: no second line
        check(count_logs(io, "widget rival off") == 1);
    }
    {
        FakeIo io;
        sw::Game g(io);
        g.set_data(&d);
        g.open();
        g.start(in);
        g.race_started();
        for (int lap = 1; lap <= 3; ++lap) drive_lap(g, in, lap);
        g.rival_notice(1, "RETIRED \xC2\xB7 ALO \xC2\xB7 MGU-K");
        check(count_logs(io, "widget rival on") == 1);
        drive_lap(g, in, 1); // the race restarts
        check(io.logged("restart tick") && g.restarts() == 1);
        check(count_logs(io, "widget rival off") == 1 && g.widget().rival.empty());
        g.end("end");
        check(count_logs(io, "widget rival off") == 1);
    }
    // a session with no notice: no "widget rival off" at its end
    {
        FakeIo io;
        sw::Game g(io);
        g.set_data(&d);
        g.open();
        g.start(in);
        g.end("end");
        check(count_logs(io, "widget rival") == 0);
    }
}

// hud/slots.json says what plugin.cpp declares (widget.hpp's kSlot*).
// Task 8: the end-of-session debrief card (pure model; the paint is plugin.cpp's).
std::vector<std::string> card_text(const sw::DebriefModel &m)
{
    std::vector<std::string> out;
    for (const sw::DebriefPage &p : m.pages)
        for (const sw::LcdLine &l : p.lines) {
            out.push_back(l.left);
            out.push_back(l.right);
        }
    return out;
}

bool card_fits(const sw::DebriefModel &m)
{
    for (const sw::DebriefPage &p : m.pages)
        for (const sw::LcdLine &l : p.lines) {
            const int used = sw::columns(l.left) + (l.right.empty() ? 0 : 1 + sw::columns(l.right));
            if (used > sw::kCols) return false;
            for (const std::string &t : {l.left, l.right})
                for (uint32_t cp : sw::codepoints(t))
                    if (!sw::glyph(cp)) return false;
        }
    return true;
}

sw::Debrief::Item item(const char *name, int laps, int wrong, bool asked, bool retired, int cost, bool in_box = false)
{
    sw::Debrief::Item it{name, laps, wrong, asked, retired, cost};
    it.in_box = in_box;
    return it;
}

void debrief_tests(const sw::Data &d)
{
    // no faults: a short CLEAN RUN card with the score
    {
        sw::Debrief db;
        const sw::DebriefModel m = sw::debrief_model(db);
        check(m.show && m.pages.size() == 1 && card_fits(m));
        check(m.pages[0].lines[0].left == "CLEAN RUN");
        check(m.pages[0].lines[1].left == "MECHANICAL SENSE 100");
        check(m.pages[0].lines[2].left == "NOTHING TO FIX");
        check(m.leds[0] == sw::Led::green && m.leds[9] == sw::Led::green);
        db.score = 97;
        db.unrelated_touches = 3;
        const sw::DebriefModel m2 = sw::debrief_model(db);
        check(m2.pages[0].lines[1].left == "MECHANICAL SENSE 97");
        check(m2.pages[0].lines[2].left == "3 UNRELATED CHANGES");
        check(m2.leds[9] == sw::Led::green); // 97: ten LEDs
        db.unrelated_touches = 1;
        check(sw::debrief_model(db).pages[0].lines[2].left == "1 UNRELATED CHANGE");
    }
    // one fault, fixed: the summary page, then the fault's page
    {
        sw::Debrief db;
        db.items.push_back(item("Engine temp", 3, 1, true, false, 1));
        db.score = 100 - 15 - 10 - 8 - 2;
        db.unrelated_touches = 2;
        const sw::DebriefModel m = sw::debrief_model(db);
        check(m.show && m.pages.size() == 2 && card_fits(m));
        const auto &s = m.pages[0].lines;
        check(s[0].left == "SESSION DEBRIEF" && s[1].left == "MECHANICAL SENSE 65");
        check(s[2].left == "1 FAULT \xC2\xB7 2 UNRELATED");
        const auto &f = m.pages[1].lines;
        check(f[0].left == "ENGINE TEMP" && f[0].right == "1/1");
        check(f[1].left == "FIXED IN 3 LAPS" && f[1].right == "ASKED");
        check(f[2].left == "WRONG 1 \xC2\xB7 COST 1 LAP");
        check(m.leds[0] == sw::Led::amber && m.leds[6] == sw::Led::amber && m.leds[7] == sw::Led::off); // 65: 7 LEDs
    }
    // the outcomes, one fault each
    {
        auto page1 = [](const sw::Debrief::Item &it, int score) {
            sw::Debrief db;
            db.items.push_back(it);
            db.score = score;
            return sw::debrief_model(db).pages[1].lines;
        };
        check(page1(item("A", 1, 0, false, false, 0), 95)[1].left == "FIXED IN 1 LAP");
        check(page1(item("A", 1, 0, false, false, 0), 95)[2].left == "CLEAN FIX");
        check(page1(item("A", 0, 0, false, false, 0), 100)[1].left == "FIXED SAME LAP");
        check(page1(item("A", -1, 0, false, false, 0, true), 90)[1].left == "IN BOX"); // the pit reset
        check(page1(item("A", -1, 0, false, false, 0), 70)[1].left == "UNFIXED");
        check(page1(item("A", -1, 0, false, false, 0), 70)[1].left_ink == sw::Ink::amber);
        const auto r = page1(item("Engine temp", -1, 2, true, true, 0), 20);
        check(r[1].left == "RETIRED" && r[1].right == "ASKED" && r[2].left == "WRONG 2");
        // retired wins over everything else
        check(page1(item("A", 2, 0, false, true, 0), 40)[1].left == "RETIRED");
        const sw::DebriefModel m = sw::debrief_model([&] {
            sw::Debrief db;
            db.items.push_back(item("Engine temp", -1, 0, false, true, 0));
            db.score = 25;
            return db;
        }());
        check(m.pages.size() == 2 && card_fits(m) && m.leds[0] == sw::Led::red && m.leds[2] == sw::Led::red && m.leds[3] == sw::Led::off);
    }
    // long names, odd text, many faults: every line fits the LCD and uses only glyphs; the pages rotate in 20 s
    {
        sw::Debrief db;
        db.items.push_back(item("A really long fault name that cannot fit", 12, 14, true, false, 12));
        db.items.push_back(item("Fr\xC3\xA9n \xE2\x80\x94 caf\xC3\xA9", -1, 3, false, false, 0));
        for (int i = 0; i < 6; ++i) db.items.push_back(item("Brake bias", i, i, i % 2 == 0, false, i));
        db.score = 0;
        const sw::DebriefModel m = sw::debrief_model(db);
        check(m.pages.size() == 9 && card_fits(m));
        check(m.pages[0].lines[1].left == "MECHANICAL SENSE 0" && m.leds[0] == sw::Led::red);
        check(m.pages[1].lines[0].right == "1/8" && m.pages[8].lines[0].right == "8/8");
        check(m.pages[2].lines[0].left == "FREN - CAFE");
        std::set<int> seen;
        for (double t = 0; t < sw::kDebriefSeconds; t += 0.25) {
            const int p = sw::debrief_page(m, t);
            check(p >= 0 && p < int(m.pages.size()));
            seen.insert(p);
        }
        check(seen.size() == m.pages.size()); // all nine pages get their time within the 20 s
        check(sw::debrief_page(sw::DebriefModel{}, 3) == 0);
    }
    // the page time: 4 s each for a few pages
    {
        sw::Debrief db;
        db.items.push_back(item("Engine temp", 2, 0, false, false, 0));
        const sw::DebriefModel m = sw::debrief_model(db);
        check(sw::debrief_page(m, 0) == 0 && sw::debrief_page(m, 3.9) == 0 && sw::debrief_page(m, 4.0) == 1);
        check(sw::debrief_page(m, 8.0) == 0); // wraps
    }
    // the card lasts 20 s of real time
    check(sw::debrief_live(0) && sw::debrief_live(19.9) && !sw::debrief_live(20.0) && !sw::debrief_live(-1));
    // the popup text: the same lines, upper-case LCD text
    {
        sw::Debrief db;
        db.items.push_back(item("Engine temp", 3, 1, true, false, 1));
        db.score = 80;
        const sw::DebriefModel m = sw::debrief_model(db);
        check(m.title == "SWITCHBOARD DEBRIEF");
        check(m.text.find("MECHANICAL SENSE 80") != std::string::npos);
        check(m.text.find("ENGINE TEMP  1/1") != std::string::npos || m.text.find("ENGINE TEMP 1/1") != std::string::npos);
        check(m.text.find("FIXED IN 3 LAPS ASKED") != std::string::npos);
        check(m.text.find("WRONG 1") != std::string::npos);
        check(!m.text.empty() && m.text.back() != '\n');
        check(sw::debrief_model(sw::Debrief{}).text.find("CLEAN RUN\nMECHANICAL SENSE 100") == 0);
    }
    // where it goes: the widget when it is visible, a popup when it is not, nothing without a card
    check(sw::debrief_where(true, true) == sw::DebriefWhere{true, true});   // both
    check(sw::debrief_where(true, false) == sw::DebriefWhere{false, true}); // popup only
    check(sw::debrief_where(false, true) == sw::DebriefWhere{});
    check(sw::debrief_where(false, false) == sw::DebriefWhere{});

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
    {   // a clean race (no fault drawn) still gets its CLEAN RUN card; the model comes from the engine's debrief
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
        check(sw::debrief_model(*g.debrief()).pages[0].lines[0].left == "CLEAN RUN");
    }
}

void slot_tests()
{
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
    widget_tests(d);
    debrief_tests(d);
    rival_tests(d);
    rival_off_tests(d);
    slot_tests();
    trust_tests();
    std::printf("plugin_test: %d fallos\n", failures);
    return failures ? 1 : 0;
}
