#include "engine.hpp"

#include <algorithm>
#include <climits>
#include <cstdio>
#include <utility>

namespace sw {

namespace {

constexpr int kRefTicks = 30;         // the stage lengths in the data are for a 30-tick session
constexpr float kFinalScale = 0.85f;  // engine.power_scale of the last stage when the car does not retire
constexpr float kPitHoldSeconds = 6;  // the box reset of a pit_reset fault
constexpr int kQualiDefaultLaps = 10; // qualifying planned over this many laps when the game layer gives none
// The latest first stage (0-based) of a player's fault: two stages before its last, so one wrong move never ends it
// (P1, first game test): stage 2 of 4, stage 1 of 3.
int max_first_stage(const std::vector<int> &after) { return std::max(0, (int)after.size() - 3); }
constexpr const char *kAllNormal = "All systems look normal.";
constexpr const char *kBoxReset = "Reset done in the box. The system is back to normal.";
constexpr const char *kKeepIt = "Good, keep it there for now.";
constexpr const char *kChooseButton = "You can choose a quick fix button in the settings.";
using Lines = std::vector<std::string>; // the parts of something said

// The faults a car of unknown era can get (Ruling 6): those needing only these systems.
constexpr uint32_t kCommonSystems =
    bit(Sys::engine) | bit(Sys::brakes) | bit(Sys::hydraulics) | bit(Sys::fuel) | bit(Sys::sensors);

// Rivals. A rival's pace loss is engine.power_scale x (1 - 0.1 x rival_pace): about 1 % of power per 0.1 s/lap on a
// ~90 s lap (a rough rule; Task 11 checks it in game), kept within 0.80-0.99.
constexpr float kRivalScalePerSecond = 0.1f;
constexpr float kRivalScaleMin = 0.80f, kRivalScaleMax = 0.99f;
constexpr uint64_t kRivalStream = 0xA0761D6478BD642Full; // the rivals' count and cars: not any car's own stream
constexpr uint64_t kQuickStream = 0x8EBC6AF09C88C6E3ull; // the quick fix's options: no other draw's stream
constexpr double kRivalRetireChance = 0.4; // Ruling 9: with retirements on, a rival fault retires the car this often
constexpr int kSystemCols = 10; // the system part of "RETIRED · ABC · <system>" (the line stays <= 28 columns)
constexpr const char *kDot = "\xC2\xB7"; // ·

// The system a fault is about, short, for the rival notice: the most specific system it needs (the highest bit),
// or the fault's name (first 10 characters) when it needs none.
std::string system_short(const Fault &f)
{
    static constexpr std::pair<Sys, const char *> kShort[] = {
        {Sys::flow_sensor, "FUEL FLOW"}, {Sys::refuel, "REFUEL"}, {Sys::active_aero, "AERO"}, {Sys::fduct, "F-DUCT"},
        {Sys::front_flap, "FRONT FLAP"}, {Sys::drs, "DRS"},       {Sys::bbw, "BBW"},          {Sys::mguh, "MGU-H"},
        {Sys::ers, "MGU-K"},             {Sys::kers, "KERS"},     {Sys::sensors, "SENSORS"},  {Sys::fuel, "FUEL"},
        {Sys::hydraulics, "HYDRAULICS"}, {Sys::brakes, "BRAKES"}, {Sys::engine, "ENGINE"}};
    for (const auto &[s, name] : kShort)
        if (f.needs & bit(s)) return name;
    std::string out; // the name's first kSystemCols code points
    int cols = 0;
    for (char ch : f.name) {
        const bool lead = ((unsigned char)ch & 0xC0) != 0x80;
        if (lead && cols++ == kSystemCols) break;
        out += ch;
    }
    return out;
}

// splitmix64: the same numbers with every compiler and standard library.
struct Rng {
    uint64_t s = 0;
    uint64_t next()
    {
        uint64_t z = (s += 0x9E3779B97F4A7C15ull);
        z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull;
        z = (z ^ (z >> 27)) * 0x94D049BB133111EBull;
        return z ^ (z >> 31);
    }
    double uniform() { return (double)(next() >> 11) * (1.0 / 9007199254740992.0); } // [0, 1)
    int between(int lo, int hi) { return lo + (int)(next() % (uint64_t)(hi - lo + 1)); }
};

// A stage length scaled to the session: after * ticks / 30, rounded, at least 1 (0 stays 0).
int scale(int after, int ticks)
{
    if (after <= 0) return 0;
    return std::max(1, (after * ticks + kRefTicks / 2) / kRefTicks);
}

enum class St { pending, warned, active, fixed, safe, done, failed, retired, dropped };

struct Run {
    Fault f;
    std::vector<int> after; // scaled
    int planned_start = 0, first_stage = 0;
    St st = St::pending;
    int stage = 0;    // 0-based, while active or later
    int due = 0;      // tick the next stage begins
    int safe_due = 0; // tick safe_msg comes
    int start_lap = 0, fix_lap = -1;
    int wrong = 0, asks = 0, cost_laps = 0;
    bool reached_last = false, pit_pending = false, sequel_on = false, started = false;
    bool retire_roll = false; // a rival's: the draw says it retires (it does only with retirements, race/sprint)
    bool in_box = false;      // fixed by the box reset (pit_served), not on its row
    bool intro = false;       // the first race's guided fault
    int warn = 0;             // the sign's length, scaled; 0: none
    bool waited = false;      // its sign had to wait for another fault
    bool held = false;        // warned, and its row is on the fix
    bool avoided = false;     // it never came
    bool practice = false;    // asked for in free practice
    std::string msg; // the engineer's latest line about it
    Lines said;      // ... in its parts
    std::string brief;    // the card's line about it
    std::string fix_text; // the fix as the screen says it, with the car's era's texts: "Brakes: Default"
    std::vector<QuickOption> options; // the quick fix's, in their order; `used` once tried on this fault

    int stages() const { return (int)f.stages.size(); }
    std::string key(int stage0) const { return f.id + "/" + std::to_string(stage0 + 1); }
};

struct CarRun {
    CarSpec spec;
    Rng rng;
    int tick = 0, lap = 0;
    bool out = false; // retired
    bool flag = false; // took the chequered flag: its race is over
    std::vector<Run> runs;
    std::vector<std::string> applied; // layer keys on the car, in the order they went on
};

// The first stage and the latest start (within t_lo..t_hi) for every later stage to come by the session's end: the
// earliest stage that allows it. With max_first >= 0 the first stage is at most that one, and when even it cannot
// bring every stage, it starts there anyway (the last stages just do not come) anywhere in t_lo..t_hi (P1).
bool fits(const std::vector<int> &after, int ticks, int t_lo, int t_hi, int &first, int &hi, int max_first = -1)
{
    const int n = (int)after.size();
    const int top = max_first < 0 ? n - 2 : std::min(n - 2, max_first);
    for (int j = 0; j <= top; ++j) {
        int d = 0;
        for (int i = j + 1; i < n; ++i) d += after[i];
        const int h = std::min(t_hi, ticks - d);
        if (t_lo <= h) {
            first = j;
            hi = h;
            return true;
        }
    }
    if (max_first < 0 || top < 0 || t_lo > t_hi) return false;
    first = top;
    hi = t_hi;
    return true;
}

// The era whose row texts the MFD shows for a car (Game's texts_era): its own, else v8_2008's, else the first.
const EraData *text_era(const Data &data, sb::Era era)
{
    const EraData *ed = find_era(data, era);
    if (!ed) ed = find_era(data, sb::Era::v8_2008);
    if (!ed && !data.eras.empty()) ed = &data.eras.front();
    return ed;
}

// The quick fix's choices for a fault: the fix, another value of its row and one of another row, shuffled.
// taken: the rows (bits) of the car's other faults, which are never offered: choosing there could undo a fix.
std::vector<QuickOption> draw_options(const Data &data, sb::Era era, const Fault &f, uint64_t seed, uint32_t taken = 0)
{
    const EraData *ed = text_era(data, era);
    if (!ed || f.fix_value >= (int)ed->rows[(int)f.row].size()) return {}; // no texts to show
    Rng rng;
    rng.s = seed ^ kQuickStream;
    for (char ch : f.id) rng.s = (rng.s ^ (unsigned char)ch) * 0x100000001B3ull;
    rng.next();
    auto option = [&](Row r, int v) { return QuickOption{r, v, row_label(r), value_label(ed->rows[(int)r][v])}; };
    std::vector<QuickOption> out{option(f.row, f.fix_value)}, same, other;
    for (int r = (int)Row::strat; r <= (int)Row::aero; ++r)
        for (int v = 1; v < (int)ed->rows[r].size(); ++v) {
            if (ed->rows[r][v] == "N/A" || ((Row)r != f.row && (taken >> r & 1)) || ((Row)r == f.row && v == f.fix_value)) continue;
            ((Row)r == f.row ? same : other).push_back(option((Row)r, v));
        }
    if (!same.empty()) out.push_back(same[rng.between(0, (int)same.size() - 1)]);
    if (!other.empty()) out.push_back(other[rng.between(0, (int)other.size() - 1)]);
    for (int i = (int)out.size() - 1; i > 0; --i) std::swap(out[i], out[rng.between(0, i)]);
    return out;
}

std::string fix_text(const Data &data, sb::Era era, const Fault &f)
{
    const EraData *ed = text_era(data, era);
    const std::string label = row_label(f.row);
    if (!ed || f.fix_value >= (int)ed->rows[(int)f.row].size()) return label;
    return label + ": " + value_label(ed->rows[(int)f.row][f.fix_value]);
}

// "Set brakes back to normal"
std::string back_to_normal(Row r)
{
    std::string label = row_label(r);
    if (r != Row::ecu && !label.empty()) label[0] = char(label[0] - 'A' + 'a');
    return "Set " + label + " back to normal";
}

std::string join(const std::string &a, const std::string &b)
{
    if (a.empty()) return b;
    if (b.empty()) return a;
    return a + " " + b;
}

} // namespace

struct Engine::Impl {
    Kind kind = Kind::other;
    Settings settings;
    int ticks = 0;
    bool quali = false;
    std::vector<CarRun> cars;
    int player = -1; // index in cars
    int rows[row_count] = {};
    int touch_lap[row_count];
    bool finished = false;
    bool quick_button = false;
    int dry = 0;
    Data catalogue; // free practice only: its faults come when they are asked for
    uint64_t practice_seed = 0;
    Debrief debrief;
    std::vector<Planned> planned;

    Impl(const Data &data, const SessionSpec &spec);

    // --- the draw ----------------------------------------------------------------------------------------------
    double frequency_scale(const CarSpec &car, const Data &data) const
    {
        const EraData *ed = find_era(data, car.era);
        double m = ed ? ed->reliability : 1.0;
        if (settings.trust >= 70) m *= 0.8;
        else if (settings.trust >= 0 && settings.trust <= 30) m *= 1.25;
        return m;
    }

    int draw_count(Rng &rng, double m) const
    {
        double p[4] = {0, 0, 0, 0};
        switch (settings.frequency) {
        case Freq::few: p[1] = 0.325; break; // half as likely as Normal, at most 1
        case Freq::normal: p[1] = 0.45, p[2] = 0.20; break;
        case Freq::many: p[1] = 0.40, p[2] = 0.30, p[3] = 0.15; break;
        }
        if (racing() && dry > 0) m *= 1.5; // after a race without any
        double sum = 0;
        for (int k = 1; k < 4; ++k) sum += (p[k] *= m);
        if (kind != Kind::race) { // sprint and qualifying: at most 1
            p[1] = sum;
            p[2] = p[3] = 0;
        }
        if (sum > 1)
            for (int k = 1; k < 4; ++k) p[k] /= sum;
        const double u = rng.uniform();
        double acc = 0;
        for (int k = 1; k < 4; ++k)
            if (u < (acc += p[k])) return k;
        return racing() && dry > 1 && settings.frequency != Freq::few ? 1 : 0; // two in a row: one for sure
    }
    bool racing() const { return kind == Kind::race || kind == Kind::sprint; }

    static bool eligible(const Fault &f, const CarSpec &car)
    {
        if (car.era == sb::Era::unknown) // Ruling 6: only the common systems, whatever the fault's eras
            return f.needs != 0 && (f.needs & ~kCommonSystems) == 0 && (car.systems == 0 || (f.needs & ~car.systems) == 0);
        if (std::find(f.eras.begin(), f.eras.end(), car.era) == f.eras.end()) return false;
        return (f.needs & ~car.systems) == 0;
    }

    void draw(CarRun &c, const Data &data, uint64_t seed)
    {
        const int n = draw_count(c.rng, frequency_scale(c.spec, data));
        std::vector<const Fault *> pool;
        for (const Fault &f : data.faults)
            if (f.stages.size() >= 2 && f.weight > 0 && eligible(f, c.spec)) pool.push_back(&f);
        uint32_t rows_used = 0;
        const int lo = std::max(1, (ticks + 9) / 10);           // 10 %
        const int hi = std::min(ticks - 1, ticks * 8 / 10);     // 80 %, never the last tick
        for (int i = 0; i < n; ++i) {
            double total = 0;
            for (const Fault *f : pool)
                if (!(rows_used & (1u << (int)f->row))) total += f->weight;
            if (total <= 0) break;
            double u = c.rng.uniform() * total;
            const Fault *pick = nullptr;
            for (const Fault *f : pool) {
                if (rows_used & (1u << (int)f->row)) continue;
                pick = f;
                if ((u -= f->weight) < 0) break;
            }
            rows_used |= 1u << (int)pick->row;
            pool.erase(std::find(pool.begin(), pool.end(), pick));
            Run r;
            r.f = *pick;
            r.fix_text = fix_text(data, c.spec.era, *pick);
            if (pick->warning) r.warn = scale(pick->warning->after, ticks);
            for (const Stage &s : pick->stages) r.after.push_back(scale(s.after, ticks));
            r.after[0] = 0;
            int first = 0, h = 0;
            if (lo > hi || !fits(r.after, ticks, lo, hi, first, h, max_first_stage(r.after))) continue; // does not fit: no fault
            r.first_stage = first;
            r.planned_start = c.rng.between(lo, h);
            c.runs.push_back(std::move(r));
        }
        for (Run &r : c.runs) r.options = draw_options(data, c.spec.era, r.f, seed, rows_used);
        std::stable_sort(c.runs.begin(), c.runs.end(),
                         [](const Run &a, const Run &b) { return a.planned_start < b.planned_start; });
        for (const Run &r : c.runs) planned.push_back({c.spec.car, r.f.id, r.planned_start, r.first_stage, r.after});
    }

    // The first race's guided fault, in place of the player's draw. False: the catalogue has none for this car.
    bool draw_intro(CarRun &c, const Data &data, uint64_t seed)
    {
        for (const Fault &f : data.faults) {
            if (!f.intro || f.stages.size() < 3 || !eligible(f, c.spec)) continue;
            Run r;
            r.f = f;
            r.intro = true;
            r.fix_text = fix_text(data, c.spec.era, f);
            r.options = draw_options(data, c.spec.era, f, seed);
            for (const Stage &s : f.stages) r.after.push_back(scale(s.after, ticks));
            r.after[0] = 0;
            const int lo = std::max(1, (ticks * 2 + 9) / 10); // 20 %
            r.planned_start = c.rng.between(lo, std::max(lo, ticks * 3 / 10));
            planned.push_back({c.spec.car, f.id, r.planned_start, 0, r.after});
            c.runs.push_back(std::move(r));
            return true;
        }
        return false;
    }

    // --- the rivals' draw ---------------------------------------------------------------------------------------
    // How many AI cars fail this session: Normal 0-3 (P 0.25/0.40/0.25/0.10), Few half as likely and at most 1, Many
    // 0-4 (0.10/0.30/0.30/0.20/0.10); x the mean reliability of the AI cars' eras (not trust: that is the player's
    // team); a sprint at most 1, like the player. Race and sprint only.
    int draw_rival_count(Rng &rng, double m) const
    {
        double p[5] = {0, 0, 0, 0, 0};
        switch (settings.frequency) {
        case Freq::few: p[1] = 0.375; break;
        case Freq::normal: p[1] = 0.40, p[2] = 0.25, p[3] = 0.10; break;
        case Freq::many: p[1] = 0.30, p[2] = 0.30, p[3] = 0.20, p[4] = 0.10; break;
        }
        double sum = 0;
        for (int k = 1; k < 5; ++k) sum += (p[k] *= m);
        if (kind == Kind::sprint) {
            p[1] = sum;
            p[2] = p[3] = p[4] = 0;
        }
        if (sum > 1)
            for (int k = 1; k < 5; ++k) p[k] /= sum;
        const double u = rng.uniform();
        double acc = 0;
        for (int k = 1; k < 5; ++k)
            if (u < (acc += p[k])) return k;
        return 0;
    }

    // The faults an AI car can get: the player's rules (era, needs, Ruling 6) and a pace loss to show.
    static std::vector<const Fault *> rival_pool(const CarRun &c, const Data &data)
    {
        std::vector<const Fault *> pool;
        for (const Fault &f : data.faults)
            if (f.stages.size() >= 2 && f.weight > 0 && f.rival_pace > 0 && eligible(f, c.spec)) pool.push_back(&f);
        return pool;
    }

    // The session's stream (kRivalStream) picks how many and which AI cars; each picked car draws its fault and its
    // start from its own stream. One fault per AI car at most. The player's stream is never touched.
    void draw_rivals(const Data &data, uint64_t seed)
    {
        std::vector<CarRun *> candidates;
        double rel = 0;
        int ai = 0;
        for (CarRun &c : cars) {
            if (c.spec.player || c.spec.human) continue; // split screen: a second human is not an AI car
            const EraData *ed = find_era(data, c.spec.era);
            rel += ed ? ed->reliability : 1.0;
            ai++;
            if (!rival_pool(c, data).empty()) candidates.push_back(&c);
        }
        if (candidates.empty()) return;
        Rng rng;
        rng.s = seed ^ kRivalStream;
        rng.next();
        const int n = draw_rival_count(rng, rel / ai);
        const int lo = std::max(1, (ticks + 9) / 10), hi = std::min(ticks - 1, ticks * 8 / 10);
        for (int i = 0; i < n && !candidates.empty(); ++i) {
            const int at = rng.between(0, (int)candidates.size() - 1);
            CarRun &c = *candidates[at];
            candidates.erase(candidates.begin() + at);
            const std::vector<const Fault *> pool = rival_pool(c, data);
            double total = 0;
            for (const Fault *f : pool) total += f->weight;
            double u = c.rng.uniform() * total;
            const Fault *pick = pool.back();
            for (const Fault *f : pool)
                if ((u -= f->weight) < 0) {
                    pick = f;
                    break;
                }
            Run r;
            r.f = *pick;
            r.retire_roll = c.rng.uniform() < kRivalRetireChance; // drawn whatever the setting (Ruling 9)
            for (const Stage &s : pick->stages) r.after.push_back(scale(s.after, ticks));
            r.after[0] = 0;
            int first = 0, h = 0;
            if (lo > hi || !fits(r.after, ticks, lo, hi, first, h)) continue; // does not fit: no fault
            r.first_stage = first;
            r.planned_start = c.rng.between(lo, h);
            planned.push_back({c.spec.car, r.f.id, r.planned_start, r.first_stage, r.after, rival_retires(r)});
            c.runs.push_back(std::move(r));
        }
    }

    // --- emitting ----------------------------------------------------------------------------------------------
    static void put(CarRun &c, std::vector<Action> &out, const std::string &key, const std::vector<EffectSpec> &fx)
    {
        if (fx.empty()) return;
        for (const EffectSpec &e : fx) {
            Action a{Act::apply};
            a.car = c.spec.car;
            a.key = key;
            a.effect = e;
            out.push_back(std::move(a));
        }
        if (std::find(c.applied.begin(), c.applied.end(), key) == c.applied.end()) c.applied.push_back(key);
    }
    static void take_off(CarRun &c, std::vector<Action> &out, std::string key) // by value: callers pass c.applied items
    {
        auto it = std::find(c.applied.begin(), c.applied.end(), key);
        if (it == c.applied.end()) return;
        c.applied.erase(it);
        Action a{Act::remove};
        a.car = c.spec.car;
        a.key = key;
        out.push_back(std::move(a));
    }
    static void status(CarRun &c, std::vector<Action> &out, const std::string &text, int tone)
    {
        Action a{Act::status};
        a.car = c.spec.car;
        a.text = text;
        a.tone = tone;
        out.push_back(std::move(a));
    }
    static void say(CarRun &c, std::vector<Action> &out, const Lines &parts)
    {
        Action a{Act::message};
        a.car = c.spec.car;
        for (const std::string &p : parts) {
            if (p.empty()) continue;
            a.text = join(a.text, p);
            a.say.push_back(p);
        }
        out.push_back(std::move(a));
    }
    static void say(CarRun &c, Run &r, std::vector<Action> &out, const Lines &parts)
    {
        say(c, out, parts);
        r.msg = out.back().text;
        r.said = out.back().say;
    }
    static void row_tone(CarRun &c, std::vector<Action> &out, Row row, int tone)
    {
        Action a{Act::row_tone};
        a.car = c.spec.car;
        a.row = row;
        a.tone = tone;
        out.push_back(std::move(a));
    }
    static void hold(CarRun &c, Run &r, std::vector<Action> &out, bool on)
    {
        if (r.pit_pending == on || r.practice) return;
        r.pit_pending = on;
        Action a{Act::pit_hold};
        a.car = c.spec.car;
        a.seconds = on ? kPitHoldSeconds : 0;
        out.push_back(std::move(a));
    }

    // --- hints -------------------------------------------------------------------------------------------------
    // The hint level of a fault: 0 engineer, 1 hint, 2 blind. The one place that decides it: the setting, moved by the
    // team's trust (career mode; Ruling 3, next to frequency_scale): >= 70 one level clearer, <= 30 one level poorer,
    // within engineer..blind; then every ASK ENGINEER one level clearer on top.
    int trust_shift() const
    {
        if (settings.trust >= 70) return -1;
        if (settings.trust >= 0 && settings.trust <= 30) return 1; // -1 is not career mode
        return 0;
    }
    int hint_level(const Run &r) const
    {
        if (r.intro) return 0;
        const int base = std::clamp((int)settings.hints + trust_shift(), 0, 2);
        return std::max(0, base - r.asks);
    }

    // The engineer's line when a fault starts or comes back (opening) or moves to a worse stage.
    Lines stage_line(const Run &r, bool opening) const
    {
        const int lv = hint_level(r);
        const std::string &msg = r.f.stages[r.stage].message;
        if (lv == 0) return {msg, r.f.hint[0]};
        if (lv == 2) return {r.f.hint[2]};
        return {opening || msg.empty() ? r.f.hint[1] : msg};
    }

    // The card's line, by the same rules as stage_line: the procedure, the clue or the stage, or only the system.
    void brief(Run &r, bool opening) const
    {
        if (r.intro) { // the first race: where, and what
            std::string fix = r.fix_text;
            if (const size_t at = fix.find(':'); at != std::string::npos) fix.erase(at, 1);
            r.brief = quick_button ? "Press your quick fix button" : "Switchboard MFD: " + fix;
            return;
        }
        const int lv = hint_level(r);
        r.brief = lv == 0 ? r.fix_text : lv == 2 ? row_label(r.f.row) : r.st == St::warned ? r.f.warning->brief : opening ? r.f.hint_short : r.f.stages[r.stage].brief;
    }

    // --- the fault's life --------------------------------------------------------------------------------------
    // The sign: nothing on the car yet. Its row on the fix already counts as put on.
    void warn(CarRun &c, Run &r, std::vector<Action> &out)
    {
        r.st = St::warned;
        status(c, out, r.f.name, tone_white);
        const int lv = hint_level(r);
        say(c, r, out, lv == 0 ? Lines{r.f.warning->message, r.f.hint[0]} : Lines{lv == 2 ? r.f.hint[2] : r.f.warning->message});
        brief(r, true);
        if (rows[(int)r.f.row] == r.f.fix_value) hold_off(c, r, out);
    }

    void hold_off(CarRun &c, Run &r, std::vector<Action> &out)
    {
        r.held = true;
        put(c, out, r.f.id + "/cost", r.f.fix_cost);
        row_tone(c, out, r.f.row, tone_amber);
        say(c, r, out, {kKeepIt});
        r.brief = "Keep it there for now";
    }

    void let_go(CarRun &c, Run &r, std::vector<Action> &out)
    {
        if (!r.held) return;
        r.held = false;
        take_off(c, out, r.f.id + "/cost");
        row_tone(c, out, r.f.row, tone_white);
        brief(r, true);
    }

    // Its lap came with the fix on: it never does. The cost stays until the row goes back to NORMAL, as after a fix.
    void avoid(CarRun &c, Run &r, std::vector<Action> &out)
    {
        r.held = false;
        r.avoided = true;
        r.start_lap = r.fix_lap = c.lap;
        status(c, out, r.f.name, tone_green);
        become_safe(c, r, out);
    }

    // force: a mistake during its sign brings it now, before its time.
    bool start(CarRun &c, Run &r, int t, std::vector<Action> &out, bool force = false)
    {
        const int lo = std::max(1, (ticks + 9) / 10), hi = std::min(ticks - 1, ticks * 8 / 10);
        int first = 0, h = 0;
        if ((!force && (t < lo || t > hi)) || !fits(r.after, ticks, t, t, first, h, max_first_stage(r.after))) {
            r.st = St::dropped;
            return false;
        }
        if (r.intro) first = 0;
        enter(c, r, t, first, out);
        return true;
    }

    // The fault is on the car, at its stage `first`.
    void enter(CarRun &c, Run &r, int t, int first, std::vector<Action> &out)
    {
        r.st = St::active;
        r.started = true;
        r.stage = first;
        r.start_lap = c.lap;
        r.due = t + r.after[first + 1];
        if (int &at = rows[(int)r.f.row]; at == r.f.fix_value) { // left there from before: it could not be fixed
            at = 0;
            Action a{Act::row_value};
            a.car = c.spec.car;
            a.row = r.f.row;
            out.push_back(std::move(a));
        }
        put(c, out, r.key(r.stage), r.f.stages[r.stage].effects);
        status(c, out, r.f.name, tone_amber);
        say(c, r, out, stage_line(r, true));
        brief(r, true);
        if (r.intro && !quick_button) say(c, out, {kChooseButton});
        if (r.f.pit_reset) hold(c, r, out, true);
    }

    void advance(CarRun &c, Run &r, int t, std::vector<Action> &out)
    {
        if (r.intro && r.stage >= r.stages() - 2) { // the first race's waits at its last chance
            r.due = INT_MAX;
            return;
        }
        take_off(c, out, r.key(r.stage));
        r.stage++;
        if (r.stage == r.stages() - 1) return last_stage(c, r, out);
        r.due = r.intro && r.stage == r.stages() - 2 ? INT_MAX : t + r.after[r.stage + 1];
        put(c, out, r.key(r.stage), r.f.stages[r.stage].effects);
        status(c, out, r.f.name, tone_amber);
        say(c, r, out, stage_line(r, false));
        brief(r, false);
    }

    void last_stage(CarRun &c, Run &r, std::vector<Action> &out)
    {
        r.reached_last = true;
        hold(c, r, out, false);
        const Stage &s = r.f.stages.back();
        const std::string line = s.message.empty() ? r.f.name : s.message;
        const bool retire = (kind == Kind::race || kind == Kind::sprint) && (settings.retirements || r.f.dsq_if_ignored);
        if (retire) {
            r.st = St::retired;
            c.out = true;
            status(c, out, "RETIRED", tone_red);
            say(c, r, out, {line});
            r.brief = s.brief;
            Action a{Act::retire};
            a.car = c.spec.car;
            out.push_back(std::move(a));
            return;
        }
        r.st = St::failed;
        put(c, out, r.key(r.stage), s.effects);
        put(c, out, r.f.id + "/final", {EffectSpec{"engine.power_scale", 'x', kFinalScale}});
        status(c, out, r.f.name, tone_red);
        say(c, r, out, {line, kNoFix}); // past saving: said, so the silent rows do not look broken (P2)
        r.brief = "Too late, live with it";
        if (r.practice) { // to know it the next time
            r.brief = "The fix was " + r.fix_text;
            if (const size_t at = r.brief.find(':'); at != std::string::npos) r.brief.erase(at, 1);
        }
    }

    void fix(CarRun &c, Run &r, std::vector<Action> &out)
    {
        take_off(c, out, r.key(r.stage));
        put(c, out, r.f.id + "/cost", r.f.fix_cost);
        if (!r.sequel_on && !r.f.sequel.empty()) {
            put(c, out, r.f.id + "/sequel", r.f.sequel);
            r.sequel_on = true;
        }
        hold(c, r, out, false);
        r.st = St::fixed;
        r.fix_lap = c.lap;
        status(c, out, r.f.name, tone_green);
        say(c, r, out, {r.f.fixed_msg});
        r.brief = "Keep it there until it is safe";
        row_tone(c, out, r.f.row, tone_amber);
        r.safe_due = r.practice ? c.tick : c.tick + scale(r.f.safe_after, ticks);
        if (r.safe_due <= c.tick) become_safe(c, r, out);
    }

    void become_safe(CarRun &c, Run &r, std::vector<Action> &out)
    {
        r.st = St::safe;
        say(c, r, out, {r.f.safe_msg});
        r.brief = back_to_normal(r.f.row);
        row_tone(c, out, r.f.row, tone_green);
    }

    // The row left the fix before the engineer said it was safe: the fault is back, at the stage it was in.
    void reopen(CarRun &c, Run &r, std::vector<Action> &out)
    {
        take_off(c, out, r.f.id + "/cost");
        r.st = St::active;
        r.fix_lap = -1;
        r.due = r.intro && r.stage == r.stages() - 2 ? INT_MAX : c.tick + r.after[r.stage + 1];
        put(c, out, r.key(r.stage), r.f.stages[r.stage].effects);
        row_tone(c, out, r.f.row, tone_white);
        status(c, out, r.f.name, tone_amber);
        say(c, r, out, stage_line(r, true));
        brief(r, true);
        if (r.f.pit_reset) hold(c, r, out, true);
    }

    void wrong(CarRun &c, Run &r, std::vector<Action> &out)
    {
        r.wrong++; // every settled change (the game layer debounces the rows, Ruling 8)
        advance(c, r, c.tick, out);
    }

    void touch(const CarRun &c, Row row)
    {
        int &last = touch_lap[(int)row];
        if (last == c.lap) return;
        last = c.lap;
        debrief.unrelated_touches++;
    }

    // --- a rival's fault: never fixed; the pace loss from its start to its last stage, then a retirement (race or
    // sprint with retirements on) or the car recovers. Only apply/remove/retire/rival_notice: the status, the
    // engineer's lines, the rows and the pit hold are the player's.
    static std::string code_of(const CarRun &c)
    {
        return c.spec.code.empty() ? "CAR" + std::to_string(c.spec.car) : c.spec.code;
    }
    static void notice(CarRun &c, std::vector<Action> &out, const std::string &text, const std::string &title,
                       const std::string &right)
    {
        Action a{Act::rival_notice};
        a.car = c.spec.car;
        a.text = text;
        a.title = title;
        a.right = right;
        out.push_back(std::move(a));
    }

    // Ruling 9: race or sprint, retirements on, and the car's own draw said so (P kRivalRetireChance).
    bool rival_retires(const Run &r) const
    {
        return (kind == Kind::race || kind == Kind::sprint) && settings.retirements && r.retire_roll;
    }

    void rival_start(CarRun &c, Run &r, int t, std::vector<Action> &out)
    {
        const int lo = std::max(1, (ticks + 9) / 10), hi = std::min(ticks - 1, ticks * 8 / 10);
        int first = 0, h = 0;
        if (t < lo || t > hi || !fits(r.after, ticks, t, t, first, h)) {
            r.st = St::dropped;
            return;
        }
        r.st = St::active;
        r.started = true;
        r.stage = first;
        r.due = t;
        for (int i = first + 1; i < r.stages(); ++i) r.due += r.after[i]; // the tick its last stage begins
        put(c, out, r.f.id + "/rival", {EffectSpec{"engine.power_scale", 'x', rival_scale(r.f.rival_pace)}});
        char loss[32];
        std::snprintf(loss, sizeof loss, "\xE2\x88\x92%.1f s", double(r.f.rival_pace)); // the minus sign
        notice(c, out, rival_issue_text(code_of(c), r.f.rival_pace), code_of(c) + " issue", loss);
    }

    void rival_end(CarRun &c, Run &r, std::vector<Action> &out)
    {
        take_off(c, out, r.f.id + "/rival");
        r.stage = r.stages() - 1;
        r.reached_last = true;
        if (rival_retires(r)) { // dsq_if_ignored is the player's rule only
            r.st = St::retired;
            c.out = true;
            Action a{Act::retire};
            a.car = c.spec.car;
            out.push_back(std::move(a));
            notice(c, out, rival_retired_text(code_of(c), r.f), code_of(c) + " out", r.f.tag);
            return;
        }
        r.st = St::done; // recovered
    }

    // The finish of a race or sprint: the car's faults stay as they are.
    bool at_flag(CarRun &c, int t)
    {
        if (racing() && t >= ticks) c.flag = true;
        return c.flag;
    }

    void step_rival(CarRun &c, int t, std::vector<Action> &out)
    {
        if (c.out || at_flag(c, t)) return;
        c.tick = t;
        for (Run &r : c.runs) {
            if (r.st == St::pending && t >= r.planned_start) rival_start(c, r, t, out);
            if (r.st == St::active && t >= r.due) rival_end(c, r, out);
        }
    }

    void step(CarRun &c, int t, int lap, std::vector<Action> &out)
    {
        if (!c.spec.player) return step_rival(c, t, out);
        if (lap > c.lap) {
            for (Run &r : c.runs)
                if (r.st == St::safe) r.cost_laps += lap - c.lap;
            c.lap = lap;
        }
        if (c.out || at_flag(c, t)) return;
        c.tick = t;
        bool busy = false, ended = false;
        bool earlier = false; // one that comes before is still to come: no sign cuts in front of it
        for (Run &r : c.runs) {
            while (r.st == St::active && t >= r.due) advance(c, r, t, out);
            if (r.st == St::fixed && t >= r.safe_due) become_safe(c, r, out);
            if (r.st == St::warned && t >= r.planned_start) {
                if (r.held) avoid(c, r, out);
                else start(c, r, t, out, true);
            }
            if (r.st == St::active || r.st == St::warned) busy = true;
            if (r.st == St::failed || r.st == St::retired) ended = true;
        }
        for (Run &r : c.runs) {
            if (r.st != St::pending) continue;
            if (ended) {
                r.st = St::dropped; // nothing after a fault reached its last stage
                continue;
            }
            if (r.warn > 0 && t >= r.planned_start - r.warn) {
                if (busy || earlier) {
                    r.waited = earlier = true;
                    continue;
                }
                if (r.waited && t + r.warn <= std::min(ticks - 1, ticks * 8 / 10)) r.planned_start = std::max(r.planned_start, t + r.warn);
                if (t < r.planned_start) {
                    warn(c, r, out);
                    busy = true;
                    continue;
                }
            }
            if (busy || r.planned_start > t) {
                earlier = true;
                continue;
            }
            if (start(c, r, t, out)) busy = true;
        }
    }

    // --- finding ------------------------------------------------------------------------------------------------
    CarRun *car(int id)
    {
        for (CarRun &c : cars)
            if (c.spec.car == id) return &c;
        return nullptr;
    }
    CarRun *me() { return player < 0 ? nullptr : &cars[player]; }
    const CarRun *me() const { return player < 0 ? nullptr : &cars[player]; }

    static Run *find(CarRun &c, std::initializer_list<St> states, int row = -1)
    {
        Run *found = nullptr;
        for (Run &r : c.runs)
            if (std::find(states.begin(), states.end(), r.st) != states.end() && (row < 0 || (int)r.f.row == row))
                found = &r; // the latest
        return found;
    }

    void refresh()
    {
        const CarRun *c = me();
        debrief.items.clear();
        debrief.intro = c && !c->runs.empty() && c->runs.front().intro;
        int score = 100;
        if (c) {
            for (const Run &r : c->runs) {
                if (!r.started && !r.avoided) continue;
                const bool fixed = r.fix_lap >= 0 && (r.st == St::fixed || r.st == St::safe || r.st == St::done);
                Debrief::Item it{r.f.name, fixed ? r.fix_lap - r.start_lap : -1, r.wrong, r.asks > 0,
                                 r.st == St::retired, r.cost_laps};
                it.title = r.f.title;
                it.row = r.f.row;
                it.avoided = r.avoided;
                it.in_box = r.in_box; // St::done is also a row fix put back to NORMAL
                debrief.items.push_back(it);
                score -= fixed ? std::min(30, 5 * it.laps_to_fix) : 30;
                score -= 10 * r.wrong + 8 * r.asks + 2 * r.cost_laps + (r.reached_last ? 15 : 0);
            }
        }
        score -= (debrief.items.empty() ? 1 : 3) * debrief.unrelated_touches;
        debrief.score = std::clamp(score, 0, 100);
    }
};

Engine::Impl::Impl(const Data &data, const SessionSpec &spec)
    : kind(spec.kind), settings(spec.settings), quali(spec.kind == Kind::qualifying), quick_button(spec.quick_button), dry(spec.dry)
{
    std::fill(std::begin(touch_lap), std::end(touch_lap), INT_MIN);
    const int laps = quali && spec.laps < 1 ? kQualiDefaultLaps : spec.laps;
    ticks = quali ? laps * 3 : std::max(0, laps);
    for (const CarSpec &cs : spec.cars) {
        CarRun c;
        c.spec = cs;
        c.rng.s = spec.seed ^ (0xD1B54A32D192ED03ull * (uint64_t)(int64_t)(cs.car + 1));
        c.rng.next();
        if (cs.player && player < 0) player = (int)cars.size();
        cars.push_back(std::move(c));
    }
    // the player's draw first (its own stream, as before the rivals), then the rivals' (race and sprint, rivals on)
    if (kind == Kind::practice) {
        catalogue = data;
        practice_seed = spec.seed;
    } else if (kind != Kind::other && ticks >= 2) {
        for (CarRun &c : cars)
            if (c.spec.player && !(spec.intro && racing() && ticks >= kIntroLaps && draw_intro(c, data, spec.seed)))
                draw(c, data, spec.seed);
        if (settings.rivals && (kind == Kind::race || kind == Kind::sprint)) draw_rivals(data, spec.seed);
    }
    refresh();
}

Engine::Engine(const Data &data, const SessionSpec &spec) : impl_(std::make_unique<Impl>(data, spec)) {}
Engine::~Engine() = default;

std::vector<Action> Engine::progress(int car, int lap, int sector)
{
    Impl &m = *impl_;
    std::vector<Action> out;
    CarRun *c = m.car(car);
    if (m.finished || !c) return out;
    const int t = m.quali ? (lap - 1) * 3 + std::clamp(sector, 0, 2) + 1 : lap;
    if (t <= c->tick) return out;
    m.step(*c, t, lap, out);
    m.refresh();
    return out;
}

std::vector<Action> Engine::row(Row r, int value)
{
    Impl &m = *impl_;
    std::vector<Action> out;
    CarRun *c = m.me();
    if (m.finished || !c || r == Row::status || r == Row::ask) return out;
    if (value < 0 || value >= row_values(r)) return out;
    if (c) // what the quick fix has no use for any more on this fault (the fix itself never is)
        if (Run *on = Impl::find(*c, {St::active, St::warned}))
            for (QuickOption &o : on->options)
                if (o.row == r && o.value == value && !(r == on->f.row && value == on->f.fix_value)) o.used = true;
    int &cur = m.rows[(int)r];
    if (cur == value) return out;
    cur = value;
    if (c->out || c->flag) return out;
    Run *run = Impl::find(*c, {St::warned, St::active, St::fixed, St::safe, St::failed}, (int)r);
    if (!run) {
        if (value != 0) m.touch(*c, r); // going back to normal is not a second touch
    } else if (run->st == St::warned) {
        if (value == run->f.fix_value) {
            m.hold_off(*c, *run, out);
        } else {
            m.let_go(*c, *run, out);
            if (value != 0) { // the wrong one: it comes now
                run->wrong++;
                m.start(*c, *run, c->tick, out, true);
            }
        }
    } else if (run->st == St::active) {
        if (value == run->f.fix_value) m.fix(*c, *run, out);
        else if (value != 0) m.wrong(*c, *run, out);
    } else if (run->st == St::fixed) { // left the fix too early
        m.reopen(*c, *run, out);
        if (value != 0) m.wrong(*c, *run, out);
    } else if (run->st == St::safe) { // back to normal (or elsewhere): the cost goes
        Impl::take_off(*c, out, run->f.id + "/cost");
        run->st = St::done;
        Impl::row_tone(*c, out, r, tone_white);
        Impl::status(*c, out, "OK", tone_green);
        if (value != 0) m.touch(*c, r);
    } else { // failed: past saving, the row changes nothing on the car; the engineer says so (P2)
        Impl::say(*c, out, {kNoFix});
    }
    m.refresh();
    return out;
}

std::vector<Action> Engine::pit_served(int car)
{
    Impl &m = *impl_;
    std::vector<Action> out;
    CarRun *c = m.car(car);
    if (m.finished || !c || c->out || c->flag || !c->spec.player) return out; // a rival's fault is not reset in the box
    Run *r = Impl::find(*c, {St::active});
    if (!r || !r->f.pit_reset || !r->pit_pending) return out;
    r->pit_pending = false; // served
    Impl::take_off(*c, out, r->key(r->stage));
    if (!r->sequel_on && !r->f.sequel.empty()) {
        Impl::put(*c, out, r->f.id + "/sequel", r->f.sequel);
        r->sequel_on = true;
    }
    r->st = St::done;
    r->in_box = true;
    r->fix_lap = c->lap;
    Impl::status(*c, out, "OK", tone_green);
    Impl::say(*c, *r, out, {kBoxReset});
    m.refresh();
    return out;
}

std::vector<Action> Engine::ask()
{
    Impl &m = *impl_;
    std::vector<Action> out;
    CarRun *c = m.me();
    if (m.finished || !c || c->out || c->flag) return out;
    Run *r = Impl::find(*c, {St::active}); // the one on the card: a sign comes after a fault
    if (!r) r = Impl::find(*c, {St::warned});
    if (!r) {
        const Run *other = Impl::find(*c, {St::fixed, St::safe, St::failed});
        Impl::say(*c, out, other ? other->said : Lines{kAllNormal});
        return out;
    }
    if (m.hint_level(*r) == 0) { // already the procedure: said again, no cost
        Impl::say(*c, *r, out, r->said);
        return out;
    }
    r->asks++;
    Impl::say(*c, *r, out, {r->f.hint[m.hint_level(*r)]});
    if (!r->held) m.brief(*r, true);
    m.refresh();
    return out;
}

std::vector<Action> Engine::finish()
{
    Impl &m = *impl_;
    std::vector<Action> out;
    if (m.finished) return out;
    for (CarRun &c : m.cars) {
        for (Run &r : c.runs) Impl::hold(c, r, out, false);
        while (!c.applied.empty()) {
            const std::string key = c.applied.back(); // a copy: take_off erases it
            Impl::take_off(c, out, key);
        }
    }
    m.finished = true;
    m.refresh();
    return out;
}

bool Engine::practice(const std::string &id, std::vector<Action> &out)
{
    Impl &m = *impl_;
    CarRun *c = m.me();
    if (m.finished || !c || m.kind != Kind::practice) return false;
    std::string name;
    for (const Fault &f : m.catalogue.faults)
        if (f.id == id) name = f.name;
    if (!id.empty() && name.empty()) return false;
    std::vector<const Fault *> can;
    for (const Fault &f : m.catalogue.faults)
        if (f.stages.size() >= 2 && (id.empty() || f.name == name) && Impl::eligible(f, c->spec)) can.push_back(&f);
    if (can.empty()) return false;
    out = practice_stop();
    Rng rng;
    rng.s = ++m.practice_seed;
    rng.next();
    Run r;
    r.f = *can[rng.between(0, (int)can.size() - 1)];
    r.practice = true;
    r.fix_text = fix_text(m.catalogue, c->spec.era, r.f);
    r.options = draw_options(m.catalogue, c->spec.era, r.f, m.practice_seed);
    r.after.assign(r.f.stages.size(), 1); // a stage a lap
    r.after[0] = 0;
    c->runs.push_back(std::move(r));
    m.enter(*c, c->runs.back(), c->tick, 0, out);
    m.refresh();
    return true;
}

bool Engine::practice_over() const
{
    const CarRun *c = impl_->me();
    return c && !c->runs.empty() && c->runs.back().practice && (c->runs.back().st == St::done || c->runs.back().st == St::failed);
}

std::vector<Action> Engine::practice_stop()
{
    Impl &m = *impl_;
    std::vector<Action> out;
    CarRun *c = m.me();
    if (m.finished || !c || m.kind != Kind::practice || c->runs.empty()) return out;
    while (!c->applied.empty()) {
        const std::string key = c->applied.back(); // a copy: take_off erases it
        Impl::take_off(*c, out, key);
    }
    const Row row = c->runs.back().f.row;
    c->runs.clear();
    if (int &at = m.rows[(int)row]; at != 0) { // its row back to NORMAL, for the next one
        at = 0;
        Action a{Act::row_value};
        a.car = c->spec.car;
        a.row = row;
        out.push_back(std::move(a));
    }
    Impl::row_tone(*c, out, row, tone_white);
    Impl::status(*c, out, "OK", tone_green);
    m.refresh();
    return out;
}

const Debrief &Engine::debrief() const { return impl_->debrief; }

EngineView Engine::view() const
{
    const Impl &m = *impl_;
    EngineView v;
    v.sectors = m.quali;
    const CarRun *c = m.me();
    if (!c) return v;
    const Run *on = nullptr, *held = nullptr, *sign = nullptr;
    for (const Run &r : c->runs) {
        if (r.st == St::warned) sign = &r;
        if (r.st == St::active || r.st == St::failed || r.st == St::retired) on = &r;
        if (r.st == St::fixed || r.st == St::safe) held = &r;
    }
    if (on) {
        v.fault = true;
        v.name = on->f.name;
        v.stage = on->stage + 1;
        v.stages = on->stages();
        v.left = on->st == St::active && on->due != INT_MAX ? std::max(0, on->due - c->tick) : 0;
        v.message = on->msg;
        v.line = on->brief;
        v.last_chance = on->st == St::active && on->stage == on->stages() - 2;
        v.no_fix = on->st == St::failed;
    } else if (sign) { // before a fixed one that waits to go back to NORMAL: this one is running out
        v.warning = true;
        v.holding = sign->held;
        v.name = sign->f.name;
        v.stages = sign->stages();
        v.left = std::max(0, sign->planned_start - c->tick);
        v.message = sign->msg;
        v.line = sign->brief;
    } else if (held) {
        v.avoided = held->avoided;
        v.name = held->f.name;
        v.stages = held->stages();
        v.message = held->msg;
        v.line = held->brief;
        v.safe = held->st == St::safe;
    }
    if (const Run *r = on ? on : sign ? sign : held) {
        v.row = r->f.row;
        v.title = r->f.title;
        v.tag = r->f.tag;
        v.intro = r->intro;
        v.practice = r->practice;
    }
    return v;
}

std::vector<QuickOption> Engine::quick_options() const
{
    const Impl &m = *impl_;
    const CarRun *c = m.me();
    if (m.finished || !c || c->out || c->flag) return {};
    const Run *on = nullptr, *sign = nullptr, *safe = nullptr;
    for (const Run &r : c->runs) {
        if (r.st == St::active) on = &r;
        if (r.st == St::warned && !r.held) sign = &r;
        if (r.st == St::safe) safe = &r;
    }
    if (!on) on = sign; // a fault that is on comes first, as on the card
    if (on) {
        if (m.hint_level(*on) > 0) return on->options;
        for (const QuickOption &o : on->options) // Engineer: the fix is told already
            if (o.row == on->f.row && o.value == on->f.fix_value) return {o};
        return {};
    }
    if (safe) return {{safe->f.row, 0, row_label(safe->f.row), "Back to normal"}};
    return {};
}

const std::vector<Planned> &Engine::planned() const { return impl_->planned; }

std::vector<std::string> spoken_lines(const Data &d)
{
    std::vector<std::string> out;
    auto add = [&](const std::string &s) {
        if (!s.empty() && std::find(out.begin(), out.end(), s) == out.end()) out.push_back(s);
    };
    for (const char *s : {kAllNormal, kKeepIt, kNoFix, kBoxReset, kChooseButton}) add(s);
    for (const Fault &f : d.faults) {
        if (f.warning) add(f.warning->message);
        for (const Stage &s : f.stages) add(s.message);
        for (const std::string &h : f.hint) add(h);
        add(f.fixed_msg);
        add(f.safe_msg);
    }
    return out;
}

std::string rival_issue_text(const std::string &code, float pace)
{
    char b[32];
    std::snprintf(b, sizeof b, "-%.1f S/LAP", double(pace));
    return "ISSUE " + std::string(kDot) + " " + code + " " + kDot + " " + b;
}

std::string rival_retired_text(const std::string &code, const Fault &f)
{
    return "RETIRED " + std::string(kDot) + " " + code + " " + kDot + " " + system_short(f);
}

float rival_scale(float pace)
{
    return std::clamp(1.0f - kRivalScalePerSecond * pace, kRivalScaleMin, kRivalScaleMax);
}

} // namespace sw
