// sw_sim.exe: SWITCHBOARD's data and engine without the game (tools/switchboard.py runs it). Pure C++: data, engine
// and era only, no Swofty SDK. Built by "build.bat sim" into native\build\sw_sim.exe.
//
//   sw_sim.exe --check <data dir>
//     Reads the files the plugin reads, in its order (eras.json, teams.json if there, faults/*.json sorted) and loads
//     them with sw::load (the same rules as the game). Then a tool-side sanity range for every effect of every loaded
//     fault (the game's loader does not apply them). Prints:
//       file <n> <path relative to the data dir>
//       error <message>        (load's errors, "file N" replaced by the path; "range fault <id>: ..." for a range)
//       warning <message>      (an effect with no known range; a .json under data/ the plugin does not read)
//       ok eras <n> faults <n> teams <n> files <n> errors <n> warnings <n>
//     Exit code 0 with no error, 1 with errors (also when no era or no fault loads: the plugin would be off), 2 on
//     bad arguments or a missing data dir.
//
//   sw_sim.exe --sim <data dir> --era <era> [--kind race|sprint|qualifying] [--laps <n>] [--n <sessions>]
//              [--frequency few|normal|many] [--rivals 0|1] [--retirements 0|1] [--trust <-1..100>]
//              [--policy fix|ignore] [--cars <n>] [--seed <n>] [--refuel 0|1]
//     Plays n sessions with the real Engine: car 0 is the player, cars 1..n-1 the AI, all of that era with the era's
//     systems (minus refuel unless --refuel 1; data/teams.json is not modelled). Every tick each car's progress();
//     policy fix: the player puts the fault's fix value as soon as it shows and goes back to NORMAL when the engineer
//     says it is safe; ignore: never touches a row. Prints a header, the era, the catalogue, then per session:
//       session <i> player_planned <n> player_started <n> player_retired <0|1> ai_planned <n> ai_started <n>
//               ai_retired <n> score <n>
//       fault <i> <player|ai> car <c> id <id> started <0|1> outcome <o>
//         player: fixed | box | retired | unfixed | dropped (planned, never started); ai: recovered | retired | dropped
//         (box: fixed by the box reset, Debrief::Item::in_box; the sim never pits, so a pit_reset fault is only fixed
//         on its row and "box" does not come up)
//     and "done sessions <n>".
//
//   sw_sim.exe --lines <data dir>
//     Every line the engineer can say, part by part, one per line: "<audio file> <text>" (tools/voz_sb.py).
//
//   sw_sim.exe --plan <data dir> <seeds>
//     The draws alone, to compare two versions: every era x (race of 5, 30 and 57 laps, sprint of 17, qualifying) x
//     Normal and Many x <seeds> seeds, one line per session: "<era> <kind> <laps> <freq> <seed> :" and one
//     "<car>/<fault>/<start>/<first stage>/<retires>" per planned fault, in the engine's order.
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <map>
#include <set>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

#include "data.hpp"
#include "engine.hpp"
#include "era.hpp"
#include "voice.hpp"

namespace fs = std::filesystem;

namespace {

std::string read_file(const fs::path &p)
{
    std::ifstream in(p, std::ios::binary);
    std::ostringstream ss;
    ss << in.rdbuf();
    return ss.str();
}

struct Files {
    std::vector<std::string> names; // relative, '/' separated
    std::vector<std::string> texts;
};

// The plugin's files, in the plugin's order (plugin.cpp load_data).
Files read_data(const fs::path &dir, std::vector<std::string> *extra)
{
    Files f;
    auto add = [&](const fs::path &p) {
        f.names.push_back(fs::relative(p, dir).generic_string());
        f.texts.push_back(read_file(p));
    };
    if (fs::is_regular_file(dir / "eras.json")) add(dir / "eras.json");
    if (fs::is_regular_file(dir / "teams.json")) add(dir / "teams.json");
    std::vector<fs::path> faults;
    if (fs::is_directory(dir / "faults"))
        for (const auto &e : fs::directory_iterator(dir / "faults"))
            if (e.is_regular_file() && e.path().extension() == ".json") faults.push_back(e.path());
    std::sort(faults.begin(), faults.end(),
              [](const fs::path &a, const fs::path &b) { return a.filename().string() < b.filename().string(); });
    for (const fs::path &p : faults) add(p);
    if (extra) {
        std::set<std::string> read(f.names.begin(), f.names.end());
        for (const auto &e : fs::recursive_directory_iterator(dir))
            if (e.is_regular_file() && e.path().extension() == ".json") {
                const std::string n = fs::relative(e.path(), dir).generic_string();
                if (!read.count(n)) extra->push_back(n);
            }
    }
    return f;
}

sw::Data load_dir(const Files &f, std::vector<std::string> &errors)
{
    std::vector<std::string_view> views(f.texts.begin(), f.texts.end());
    sw::Data d = sw::load(views, errors);
    for (std::string &e : errors) { // "file N..." -> the file's path
        if (e.rfind("file ", 0) != 0) continue;
        size_t i = 5, n = 0;
        while (i < e.size() && e[i] >= '0' && e[i] <= '9') n = n * 10 + (e[i++] - '0');
        if (i == 5 || n < 1 || n > f.names.size()) continue;
        e = f.names[n - 1] + e.substr(i);
    }
    return d;
}

// --- the tool's sanity ranges (Task 10; the game's loader keeps only the field list) --------------------------------
struct Range {
    const char *field;
    char op;
    double lo, hi;
};
constexpr Range kRanges[] = {
    {"engine.power_scale", 'x', 0.5, 1.0},
    {"engine.power_scale", 's', 0.5, 1.0},
    {"ers.max_deploy_power", 's', 0, 400000},
    {"ers.max_deploy_power", 'x', 0, 1.0},
    {"engine.limiter_offset_rpm", 's', -3000, 0},
    {"ers.harvest_scale", 'x', 0, 1.0},
    {"ers.harvest_scale", 's', 0, 1.0},
    {"ers.wear_rate_mguk", 'x', 1, 10},
    {"brakes.bias", 's', 0.3, 0.8},
    {"brakes.bias", 'x', 0.8, 1.2},
    {"brakes.pressure", 'x', 0.5, 1.0},
    {"brakes.pressure", 's', 0.5, 1.0},
    {"suspension.rear.ride_height_offset", 's', -0.05, 0.05},
};

std::string num(double v)
{
    char b[32];
    std::snprintf(b, sizeof b, "%g", v);
    return b;
}

void check_effects(const sw::Fault &f, const std::string &where, const std::vector<sw::EffectSpec> &fx,
                   std::vector<std::string> &errors, std::vector<std::string> &warnings)
{
    for (const sw::EffectSpec &e : fx) {
        const Range *r = nullptr;
        for (const Range &x : kRanges)
            if (e.field == x.field && e.op == x.op) r = &x;
        const std::string what = where + " " + e.field + " op " + e.op;
        if (!r) {
            warnings.push_back("range fault " + f.id + ": " + what + " has no sanity range");
            continue;
        }
        if (!(e.value >= r->lo && e.value <= r->hi))
            errors.push_back("range fault " + f.id + ": " + what + " value " + num(e.value) + " is outside " +
                             num(r->lo) + "-" + num(r->hi));
    }
}

int do_check(const fs::path &dir)
{
    if (!fs::is_directory(dir)) {
        std::printf("error no data dir %s\n", dir.generic_string().c_str());
        return 2;
    }
    std::vector<std::string> extra;
    const Files f = read_data(dir, &extra);
    for (size_t i = 0; i < f.names.size(); ++i) std::printf("file %zu %s\n", i + 1, f.names[i].c_str());
    std::vector<std::string> errors, warnings;
    if (f.names.empty() || f.names[0] != "eras.json") errors.push_back("eras.json is missing (the plugin turns off)");
    const sw::Data d = load_dir(f, errors);
    for (const sw::Fault &x : d.faults) {
        for (size_t s = 0; s < x.stages.size(); ++s)
            check_effects(x, "stage " + std::to_string(s + 1), x.stages[s].effects, errors, warnings);
        check_effects(x, "fix_cost", x.fix_cost, errors, warnings);
        check_effects(x, "sequel", x.sequel, errors, warnings);
    }
    if (d.eras.empty()) errors.push_back("no era loaded (the plugin turns off)");
    else if (d.faults.empty()) errors.push_back("no fault loaded (the plugin turns off)");
    for (const std::string &n : extra) warnings.push_back(n + " is not read by the plugin");
    for (const std::string &e : errors) std::printf("error %s\n", e.c_str());
    for (const std::string &w : warnings) std::printf("warning %s\n", w.c_str());
    std::printf("ok eras %zu faults %zu teams %zu files %zu errors %zu warnings %zu\n", d.eras.size(), d.faults.size(),
                d.team_systems.size(), f.names.size(), errors.size(), warnings.size());
    return errors.empty() ? 0 : 1;
}

// --- the simulation -------------------------------------------------------------------------------------------------
std::string systems_text(uint32_t m)
{
    std::string out;
    for (int b = 0; b < 32; ++b)
        if (m & (1u << b)) {
            const char *n = sw::sys_name(static_cast<sw::Sys>(1u << b));
            if (!*n) continue;
            if (!out.empty()) out += '+';
            out += n;
        }
    return out.empty() ? "none" : out;
}

struct SimArgs {
    std::string era, kind = "race", frequency = "normal", policy = "fix";
    int laps = -1, n = 2000, trust = -1, cars = 20;
    bool rivals = true, retirements = false, refuel = false;
    unsigned long long seed = 1;
};

uint64_t mix(uint64_t z)
{
    z += 0x9E3779B97F4A7C15ull;
    z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull;
    z = (z ^ (z >> 27)) * 0x94D049BB133111EBull;
    return z ^ (z >> 31);
}

int do_sim(const fs::path &dir, const SimArgs &a)
{
    if (!fs::is_directory(dir)) {
        std::printf("error no data dir %s\n", dir.generic_string().c_str());
        return 2;
    }
    std::vector<std::string> errors;
    const sw::Data d = load_dir(read_data(dir, nullptr), errors);
    for (const std::string &e : errors) std::printf("error %s\n", e.c_str());
    const sb::Era era = sb::era_from_name(a.era);
    const sw::EraData *ed = era == sb::Era::unknown ? nullptr : sw::find_era(d, era);
    if (!ed) {
        std::printf("error era %s not in the data\n", a.era.c_str());
        return 1;
    }
    sw::Kind kind = sw::Kind::race;
    if (a.kind == "sprint") kind = sw::Kind::sprint;
    else if (a.kind == "qualifying") kind = sw::Kind::qualifying;
    else if (a.kind != "race") {
        std::printf("error kind %s (race, sprint, qualifying)\n", a.kind.c_str());
        return 2;
    }
    sw::Settings st;
    st.frequency = a.frequency == "few" ? sw::Freq::few : a.frequency == "many" ? sw::Freq::many : sw::Freq::normal;
    st.rivals = a.rivals;
    st.retirements = a.retirements;
    st.trust = a.trust;
    const int laps = a.laps > 0 ? a.laps : kind == sw::Kind::race ? 50 : kind == sw::Kind::sprint ? 17 : 10;
    uint32_t systems = ed->systems;
    if (!a.refuel) systems &= ~sw::bit(sw::Sys::refuel);
    const int ncars = std::max(1, a.cars);
    const bool fix = a.policy != "ignore";

    std::printf("sim era %s kind %s laps %d n %d frequency %s rivals %d retirements %d trust %d policy %s cars %d "
                "seed %llu\n",
                sb::era_name(era), a.kind.c_str(), laps, a.n, a.frequency.c_str(), a.rivals ? 1 : 0,
                a.retirements ? 1 : 0, a.trust, fix ? "fix" : "ignore", ncars, a.seed);
    std::printf("era %s reliability %g systems %s\n", sb::era_name(era), double(ed->reliability),
                systems_text(systems).c_str());
    std::map<std::string, const sw::Fault *> by_name, by_id;
    for (const sw::Fault &f : d.faults) {
        by_name.emplace(f.name, &f);
        by_id.emplace(f.id, &f);
        std::printf("catalog %s row %s needs %s weight %g rival_pace %g stages %zu\n", f.id.c_str(),
                    sw::row_name(f.row), systems_text(f.needs).c_str(), double(f.weight), double(f.rival_pace),
                    f.stages.size());
    }

    for (int i = 1; i <= a.n; ++i) {
        sw::SessionSpec spec;
        spec.kind = kind;
        spec.laps = laps;
        spec.seed = mix(a.seed * 1000003ull + (uint64_t)i);
        spec.settings = st;
        for (int c = 0; c < ncars; ++c) {
            sw::CarSpec cs;
            cs.car = c;
            cs.player = c == 0;
            cs.era = era;
            cs.systems = systems;
            char code[8];
            std::snprintf(code, sizeof code, "C%02d", c);
            cs.code = code;
            spec.cars.push_back(cs);
        }
        sw::Engine e(d, spec);
        std::set<int> retired;
        std::set<std::pair<int, std::string>> rival_started;
        const sw::Fault *held = nullptr; // the player's fixed fault, waiting for "safe"
        auto take = [&](const std::vector<sw::Action> &acts) {
            for (const sw::Action &x : acts) {
                if (x.act == sw::Act::retire) retired.insert(x.car);
                if (x.act == sw::Act::apply && x.car != 0 && x.key.size() > 6 &&
                    x.key.compare(x.key.size() - 6, 6, "/rival") == 0)
                    rival_started.insert({x.car, x.key.substr(0, x.key.size() - 6)});
            }
        };
        auto play = [&]() {
            if (!fix) return;
            const sw::EngineView v = e.view();
            if (v.fault && v.stage < v.stages) {
                auto it = by_name.find(v.name);
                if (it == by_name.end()) return;
                take(e.row(it->second->row, it->second->fix_value));
                held = it->second;
            }
            const sw::EngineView w = e.view();
            if (held && w.safe) {
                take(e.row(held->row, 0));
                held = nullptr;
            }
        };
        const int sectors = kind == sw::Kind::qualifying ? 3 : 1;
        for (int lap = 1; lap <= laps; ++lap)
            for (int s = 0; s < sectors; ++s)
                for (int c = 0; c < ncars; ++c) {
                    take(e.progress(c, lap, s));
                    if (c == 0) play();
                }
        take(e.finish());
        const sw::Debrief &db = e.debrief();

        int pp = 0, ap = 0, as = 0, ar = 0;
        std::vector<std::string> lines;
        std::map<std::string, int> started_names; // the player's started faults (debrief), by name
        for (const sw::Debrief::Item &it : db.items) started_names[it.fault]++;
        for (const sw::Planned &p : e.planned()) {
            const auto f = by_id.find(p.fault);
            if (p.car == 0) {
                pp++;
                std::string outcome = "dropped";
                int started = 0;
                if (f != by_id.end() && started_names[f->second->name] > 0) {
                    started_names[f->second->name]--;
                    started = 1;
                    outcome = "unfixed";
                    for (const sw::Debrief::Item &it : db.items)
                        if (it.fault == f->second->name) {
                            // in_box only after a pit_served() box reset (the sim never pits, so never "box" today)
                            outcome = it.retired ? "retired"
                                      : it.in_box ? "box"
                                      : it.laps_to_fix >= 0 ? "fixed" : "unfixed";
                            break;
                        }
                }
                lines.push_back("fault " + std::to_string(i) + " player car 0 id " + p.fault + " started " +
                                std::to_string(started) + " outcome " + outcome);
            } else {
                ap++;
                const bool started = rival_started.count({p.car, p.fault}) > 0;
                const bool out = started && retired.count(p.car) > 0;
                as += started;
                ar += out;
                lines.push_back("fault " + std::to_string(i) + " ai car " + std::to_string(p.car) + " id " + p.fault +
                                " started " + (started ? "1" : "0") + " outcome " +
                                (out ? "retired" : started ? "recovered" : "dropped"));
            }
        }
        std::printf("session %d player_planned %d player_started %zu player_retired %d ai_planned %d ai_started %d "
                    "ai_retired %d score %d\n",
                    i, pp, db.items.size(), retired.count(0) ? 1 : 0, ap, as, ar, db.score);
        for (const std::string &l : lines) std::printf("%s\n", l.c_str());
    }
    std::printf("done sessions %d\n", a.n);
    return 0;
}

int do_lines(const fs::path &dir)
{
    std::vector<std::string> errors;
    const sw::Data d = load_dir(read_data(dir, nullptr), errors);
    for (const std::string &e : errors) std::printf("error %s\n", e.c_str());
    for (const std::string &l : sw::spoken_lines(d)) std::printf("%s %s\n", sw::clip_path(l).c_str(), l.c_str());
    return errors.empty() && !d.faults.empty() ? 0 : 1;
}

int do_plan(const fs::path &dir, int seeds)
{
    if (!fs::is_directory(dir)) {
        std::printf("error no data dir %s\n", dir.generic_string().c_str());
        return 2;
    }
    std::vector<std::string> errors;
    const sw::Data d = load_dir(read_data(dir, nullptr), errors);
    for (const std::string &e : errors) std::printf("error %s\n", e.c_str());
    struct Shape {
        sw::Kind kind;
        const char *name;
        int laps;
    };
    constexpr Shape kShapes[] = {{sw::Kind::race, "race", 5}, {sw::Kind::race, "race", 30}, {sw::Kind::race, "race", 57},
                                 {sw::Kind::sprint, "sprint", 17}, {sw::Kind::qualifying, "qualifying", 10}};
    for (const sw::EraData &ed : d.eras)
        for (const Shape &sh : kShapes)
            for (const sw::Freq fr : {sw::Freq::normal, sw::Freq::many})
                for (int i = 1; i <= seeds; ++i) {
                    sw::SessionSpec spec;
                    spec.kind = sh.kind;
                    spec.laps = sh.laps;
                    spec.seed = mix((uint64_t)i);
                    spec.settings.frequency = fr;
                    for (int c = 0; c < 20; ++c) {
                        sw::CarSpec cs;
                        cs.car = c;
                        cs.player = c == 0;
                        cs.era = ed.era;
                        cs.systems = ed.systems;
                        spec.cars.push_back(cs);
                    }
                    const sw::Engine e(d, spec);
                    std::printf("%s %s %d %s %d :", sb::era_name(ed.era), sh.name, sh.laps,
                                fr == sw::Freq::many ? "many" : "normal", i);
                    for (const sw::Planned &p : e.planned())
                        std::printf(" %d/%s/%d/%d/%d", p.car, p.fault.c_str(), p.start, p.first_stage, p.retires ? 1 : 0);
                    std::printf("\n");
                }
    return errors.empty() ? 0 : 1;
}

int usage()
{
    std::printf("usage: sw_sim.exe --check <data dir>\n"
                "       sw_sim.exe --sim <data dir> --era <era> [--kind race|sprint|qualifying] [--laps n] [--n n]\n"
                "                  [--frequency few|normal|many] [--rivals 0|1] [--retirements 0|1] [--trust t]\n"
                "                  [--policy fix|ignore] [--cars n] [--seed n] [--refuel 0|1]\n"
                "       sw_sim.exe --plan <data dir> <seeds>\n"
                "       sw_sim.exe --lines <data dir>\n");
    return 2;
}

} // namespace

// wmain: the data dir may have any characters (the other arguments are ASCII)
int wmain(int argc, wchar_t **wargv)
{
    if (argc < 3) return usage();
    std::vector<std::string> args;
    for (int i = 0; i < argc; ++i) {
        std::string a;
        for (const wchar_t *w = wargv[i]; *w; ++w) a += *w < 128 ? char(*w) : '?';
        args.push_back(a);
    }
    std::vector<const char *> ptrs;
    for (const std::string &a : args) ptrs.push_back(a.c_str());
    const char *const *argv = ptrs.data();
    const std::string mode = argv[1];
    const fs::path dir(wargv[2]);
    try {
        if (mode == "--check") return argc == 3 ? do_check(dir) : usage();
        if (mode == "--lines") return argc == 3 ? do_lines(dir) : usage();
        if (mode == "--plan") return argc == 4 ? do_plan(dir, std::max(1, std::atoi(argv[3]))) : usage();
        if (mode != "--sim") return usage();
        SimArgs a;
        for (int i = 3; i < argc; i += 2) {
            if (i + 1 >= argc) return usage();
            const std::string k = argv[i], v = argv[i + 1];
            if (k == "--era") a.era = v;
            else if (k == "--kind") a.kind = v;
            else if (k == "--laps") a.laps = std::atoi(v.c_str());
            else if (k == "--n") a.n = std::max(0, std::atoi(v.c_str()));
            else if (k == "--frequency") a.frequency = v;
            else if (k == "--rivals") a.rivals = v != "0";
            else if (k == "--retirements") a.retirements = v != "0";
            else if (k == "--trust") a.trust = std::atoi(v.c_str());
            else if (k == "--policy") a.policy = v;
            else if (k == "--cars") a.cars = std::atoi(v.c_str());
            else if (k == "--seed") a.seed = std::strtoull(v.c_str(), nullptr, 10);
            else if (k == "--refuel") a.refuel = v != "0";
            else return usage();
        }
        if (a.era.empty()) return usage();
        return do_sim(dir, a);
    } catch (const std::exception &e) {
        std::printf("error %s\n", e.what());
        return 2;
    }
}
