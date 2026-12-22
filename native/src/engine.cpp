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

// The faults a car of unknown era can get (Ruling 6): those needing only these systems.
constexpr uint32_t kCommonSystems =
    bit(Sys::engine) | bit(Sys::brakes) | bit(Sys::hydraulics) | bit(Sys::fuel) | bit(Sys::sensors);

// Rivals. A rival's pace loss is engine.power_scale x (1 - 0.1 x rival_pace): about 1 % of power per 0.1 s/lap on a
// ~90 s lap (a rough rule; Task 11 checks it in game), kept within 0.80-0.99.
constexpr float kRivalScalePerSecond = 0.1f;
constexpr float kRivalScaleMin = 0.80f, kRivalScaleMax = 0.99f;
constexpr uint64_t kRivalStream = 0xA0761D6478BD642Full; // the rivals' count and cars: not any car's own stream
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

enum class St { pending, active, fixed, safe, done, failed, retired, dropped };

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
    std::string msg; // the engineer's latest line about it

    int stages() const { return (int)f.stages.size(); }
    std::string key(int stage0) const { return f.id + "/" + std::to_string(stage0 + 1); }
};

struct CarRun {
    CarSpec spec;
    Rng rng;
    int tick = 0, lap = 0;
    bool out = false; // retired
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
        return 0;
    }

    static bool eligible(const Fault &f, const CarSpec &car)
    {
        if (car.era == sb::Era::unknown) // Ruling 6: only the common systems, whatever the fault's eras
            return f.needs != 0 && (f.needs & ~kCommonSystems) == 0 && (car.systems == 0 || (f.needs & ~car.systems) == 0);
        if (std::find(f.eras.begin(), f.eras.end(), car.era) == f.eras.end()) return false;
        return (f.needs & ~car.systems) == 0;
    }

    void draw(CarRun &c, const Data &data)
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
            for (const Stage &s : pick->stages) r.after.push_back(scale(s.after, ticks));
            r.after[0] = 0;
            int first = 0, h = 0;
            if (lo > hi || !fits(r.after, ticks, lo, hi, first, h, max_first_stage(r.after))) continue; // does not fit: no fault
            r.first_stage = first;
            r.planned_start = c.rng.between(lo, h);
            c.runs.push_back(std::move(r));
        }
        std::stable_sort(c.runs.begin(), c.runs.end(),
                         [](const Run &a, const Run &b) { return a.planned_start < b.planned_start; });
        for (const Run &r : c.runs) planned.push_back({c.spec.car, r.f.id, r.planned_start, r.first_stage, r.after});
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
    static void say(CarRun &c, std::vector<Action> &out, const std::string &text)
    {
        Action a{Act::message};
        a.car = c.spec.car;
        a.text = text;
        out.push_back(std::move(a));
    }
    static void say(CarRun &c, Run &r, std::vector<Action> &out, const std::string &text)
    {
        r.msg = text;
        say(c, out, text);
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
        if (r.pit_pending == on) return;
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
        const int base = std::clamp((int)settings.hints + trust_shift(), 0, 2);
        return std::max(0, base - r.asks);
    }

    // The engineer's line when a fault starts or comes back (opening) or moves to a worse stage.
    std::string stage_line(const Run &r, bool opening) const
    {
        const int lv = hint_level(r);
        const std::string &msg = r.f.stages[r.stage].message;
        if (lv == 0) return join(msg, r.f.hint[0]);
        if (lv == 2) return r.f.hint[2];
        return opening || msg.empty() ? r.f.hint[1] : msg;
    }

    // --- the fault's life --------------------------------------------------------------------------------------
    bool start(CarRun &c, Run &r, int t, std::vector<Action> &out)
    {
        const int lo = std::max(1, (ticks + 9) / 10), hi = std::min(ticks - 1, ticks * 8 / 10);
        int first = 0, h = 0;
        if (t < lo || t > hi || !fits(r.after, ticks, t, t, first, h, max_first_stage(r.after))) {
            r.st = St::dropped;
            return false;
        }
        r.st = St::active;
        r.started = true;
        r.stage = first;
        r.start_lap = c.lap;
        r.due = t + r.after[first + 1];
        put(c, out, r.key(r.stage), r.f.stages[r.stage].effects);
        status(c, out, r.f.name, tone_amber);
        say(c, r, out, stage_line(r, true));
        if (r.f.pit_reset) hold(c, r, out, true);
        return true;
    }

    void advance(CarRun &c, Run &r, int t, std::vector<Action> &out)
    {
        take_off(c, out, r.key(r.stage));
        r.stage++;
        if (r.stage == r.stages() - 1) return last_stage(c, r, out);
        r.due = t + r.after[r.stage + 1];
        put(c, out, r.key(r.stage), r.f.stages[r.stage].effects);
        status(c, out, r.f.name, tone_amber);
        say(c, r, out, stage_line(r, false));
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
            say(c, r, out, line);
            Action a{Act::retire};
            a.car = c.spec.car;
            out.push_back(std::move(a));
            return;
        }
        r.st = St::failed;
        put(c, out, r.key(r.stage), s.effects);
        put(c, out, r.f.id + "/final", {EffectSpec{"engine.power_scale", 'x', kFinalScale}});
        status(c, out, r.f.name, tone_red);
        say(c, r, out, join(line, kNoFix)); // past saving: said, so the silent rows do not look broken (P2)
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
        say(c, r, out, r.f.fixed_msg);
        row_tone(c, out, r.f.row, tone_amber);
        r.safe_due = c.tick + scale(r.f.safe_after, ticks);
        if (r.safe_due <= c.tick) become_safe(c, r, out);
    }

    void become_safe(CarRun &c, Run &r, std::vector<Action> &out)
    {
        r.st = St::safe;
        say(c, r, out, r.f.safe_msg);
        row_tone(c, out, r.f.row, tone_green);
    }

    // The row left the fix before the engineer said it was safe: the fault is back, at the stage it was in.
    void reopen(CarRun &c, Run &r, std::vector<Action> &out)
    {
        take_off(c, out, r.f.id + "/cost");
        r.st = St::active;
        r.fix_lap = -1;
        r.due = c.tick + r.after[r.stage + 1];
        put(c, out, r.key(r.stage), r.f.stages[r.stage].effects);
        row_tone(c, out, r.f.row, tone_white);
        status(c, out, r.f.name, tone_amber);
        say(c, r, out, stage_line(r, true));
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
    static void notice(CarRun &c, std::vector<Action> &out, const std::string &text)
    {
        Action a{Act::rival_notice};
        a.car = c.spec.car;
        a.text = text;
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
        notice(c, out, rival_issue_text(code_of(c), r.f.rival_pace));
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
            notice(c, out, rival_retired_text(code_of(c), r.f));
            return;
        }
        r.st = St::done; // recovered
    }

    void step_rival(CarRun &c, int t, std::vector<Action> &out)
    {
        c.tick = t;
        if (c.out) return;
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
        c.tick = t;
        if (c.out) return;
        bool busy = false, ended = false;
        for (Run &r : c.runs) {
            while (r.st == St::active && t >= r.due) advance(c, r, t, out);
            if (r.st == St::fixed && t >= r.safe_due) become_safe(c, r, out);
            if (r.st == St::active) busy = true;
            if (r.st == St::failed || r.st == St::retired) ended = true;
        }
        for (Run &r : c.runs) {
            if (r.st != St::pending) continue;
            if (ended) {
                r.st = St::dropped; // nothing after a fault reached its last stage
                continue;
            }
            if (busy || r.planned_start > t) continue;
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
        int score = 100;
        if (c) {
            for (const Run &r : c->runs) {
                if (!r.started) continue;
                const bool fixed = r.fix_lap >= 0 && (r.st == St::fixed || r.st == St::safe || r.st == St::done);
                Debrief::Item it{r.f.name, fixed ? r.fix_lap - r.start_lap : -1, r.wrong, r.asks > 0,
                                 r.st == St::retired, r.cost_laps};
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
    : kind(spec.kind), settings(spec.settings), quali(spec.kind == Kind::qualifying)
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
    if (kind != Kind::other && ticks >= 2) {
        for (CarRun &c : cars)
            if (c.spec.player) draw(c, data);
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
    int &cur = m.rows[(int)r];
    if (cur == value) return out;
    cur = value;
    if (c->out) return out;
    Run *run = Impl::find(*c, {St::active, St::fixed, St::safe, St::failed}, (int)r);
    if (!run) {
        if (value != 0) m.touch(*c, r); // going back to normal is not a second touch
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
        Impl::say(*c, out, kNoFix);
    }
    m.refresh();
    return out;
}

std::vector<Action> Engine::pit_served(int car)
{
    Impl &m = *impl_;
    std::vector<Action> out;
    CarRun *c = m.car(car);
    if (m.finished || !c || c->out || !c->spec.player) return out; // a rival's fault is not reset in the box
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
    Impl::say(*c, *r, out, kBoxReset);
    m.refresh();
    return out;
}

std::vector<Action> Engine::ask()
{
    Impl &m = *impl_;
    std::vector<Action> out;
    CarRun *c = m.me();
    if (m.finished || !c || c->out) return out;
    Run *r = Impl::find(*c, {St::active});
    if (!r) {
        const Run *other = Impl::find(*c, {St::fixed, St::safe, St::failed});
        Impl::say(*c, out, other ? other->msg : kAllNormal);
        return out;
    }
    if (m.hint_level(*r) == 0) { // already the procedure: said again, no cost
        Impl::say(*c, *r, out, r->msg);
        return out;
    }
    r->asks++;
    Impl::say(*c, *r, out, r->f.hint[m.hint_level(*r)]);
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

const Debrief &Engine::debrief() const { return impl_->debrief; }

EngineView Engine::view() const
{
    const Impl &m = *impl_;
    EngineView v;
    v.sectors = m.quali;
    const CarRun *c = m.me();
    if (!c) return v;
    const Run *on = nullptr, *held = nullptr;
    for (const Run &r : c->runs) {
        if (r.st == St::active || r.st == St::failed || r.st == St::retired) on = &r;
        if (r.st == St::fixed || r.st == St::safe) held = &r;
    }
    if (on) {
        v.fault = true;
        v.name = on->f.name;
        v.stage = on->stage + 1;
        v.stages = on->stages();
        v.left = on->st == St::active ? std::max(0, on->due - c->tick) : 0;
        v.message = on->msg;
        v.no_fix = on->st == St::failed;
    } else if (held) {
        v.name = held->f.name;
        v.stages = held->stages();
        v.message = held->msg;
        v.safe = held->st == St::safe;
    }
    return v;
}

const std::vector<Planned> &Engine::planned() const { return impl_->planned; }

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
