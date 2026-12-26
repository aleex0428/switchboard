#include "game.hpp"
#include "voice.hpp"

#include <algorithm>
#include <cstdarg>
#include <cstdio>

namespace sw {

namespace {

constexpr uint32_t kCommon =
    bit(Sys::engine) | bit(Sys::brakes) | bit(Sys::hydraulics) | bit(Sys::fuel) | bit(Sys::sensors);
constexpr uint32_t kHybrid = bit(Sys::kers) | bit(Sys::ers) | bit(Sys::mguh);

std::string fmt(const char *f, ...)
{
    char b[512];
    va_list ap;
    va_start(ap, f);
    std::vsnprintf(b, sizeof b, f, ap);
    va_end(ap);
    return b;
}

const char *dash(const std::string &s) { return s.empty() ? "-" : s.c_str(); }

// FNV-1a 64 over a few fields, then a splitmix finish.
struct Hash {
    uint64_t h = 0xcbf29ce484222325ull;
    void bytes(const void *p, size_t n)
    {
        const unsigned char *c = static_cast<const unsigned char *>(p);
        for (size_t i = 0; i < n; ++i) h = (h ^ c[i]) * 0x100000001b3ull;
    }
    void text(std::string_view s)
    {
        bytes(s.data(), s.size());
        const unsigned char zero = 0;
        bytes(&zero, 1);
    }
    uint64_t done() const
    {
        uint64_t z = h + 0x9E3779B97F4A7C15ull;
        z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull;
        z = (z ^ (z >> 27)) * 0x94D049BB133111EBull;
        return z ^ (z >> 31);
    }
};

const Sys kAllSys[] = {Sys::engine, Sys::brakes,  Sys::hydraulics, Sys::fuel,  Sys::sensors,
                       Sys::kers,   Sys::ers,     Sys::mguh,       Sys::bbw,   Sys::drs,
                       Sys::front_flap, Sys::fduct, Sys::active_aero, Sys::refuel, Sys::flow_sensor};

} // namespace

// ---- RowDebounce ----------------------------------------------------------------------------------------------

std::vector<EffectSpec> on_car(const EffectSpec &e, float deploy_power)
{
    if (e.field == "ers.harvest_scale") return {{e.field, e.op, std::max(e.value, 0.01f)}};
    if (e.field != "ers.max_deploy_power") return {e};
    const float full = deploy_power > 0 ? deploy_power : 120000.0f;
    const float left = std::clamp(e.op == 'x' ? e.value : e.value / full, 0.0f, 1.0f);
    std::vector<EffectSpec> out;
    for (const char *mode : {"none", "medium", "overtake", "hotlap"})
        out.push_back({std::string("ers.deploy_scale.") + mode, 'x', left});
    return out;
}

void RowDebounce::reset()
{
    for (Slot &s : slots_) s = Slot{};
}

void RowDebounce::change(Row r, int value, double now)
{
    Slot &s = slots_[(int)r];
    s.value = value;
    s.since = now;
    s.pending = true;
}

void RowDebounce::force(Row r, int value)
{
    Slot &s = slots_[(int)r];
    s.value = s.delivered = value;
    s.pending = false;
}

std::vector<std::pair<Row, int>> RowDebounce::due(double now)
{
    std::vector<std::pair<Row, int>> out;
    for (int i = 0; i < row_count; ++i) {
        Slot &s = slots_[i];
        if (!s.pending || now - s.since < kSettle - 1e-9) continue;
        s.pending = false;
        if (s.value == s.delivered) continue;
        s.delivered = s.value;
        out.emplace_back((Row)i, s.value);
    }
    return out;
}

// ---- helpers --------------------------------------------------------------------------------------------------

uint64_t session_seed(std::string_view content, std::string_view track, Kind kind, int64_t start_time, int restarts)
{
    Hash h;
    h.text(content);
    h.text(track);
    const int k = (int)kind;
    h.bytes(&k, sizeof k);
    h.bytes(&start_time, sizeof start_time);
    h.bytes(&restarts, sizeof restarts);
    return h.done();
}

Settings settings_from(std::string_view hints, std::string_view frequency, bool rivals, bool retirements)
{
    Settings s;
    s.hints = hints == "engineer" ? Hints::engineer : hints == "blind" ? Hints::blind : Hints::hint;
    s.frequency = frequency == "few" ? Freq::few : frequency == "many" ? Freq::many : Freq::normal;
    s.rivals = rivals;
    s.retirements = retirements;
    s.trust = -1; // Task 9
    return s;
}

Kind kind_from_live_type(unsigned type)
{
    if (type >= 1 && type <= 4) return Kind::practice;
    if (type >= 5 && type <= 14) return Kind::qualifying; // Q1-Q3, short and one-shot; the sprint shootout
    if (type >= 15 && type <= 17) return Kind::race;      // the sprint is told apart only by the event context
    return Kind::other;                                   // time trial, unknown
}

const char *kind_name(Kind k)
{
    switch (k) {
    case Kind::race: return "race";
    case Kind::sprint: return "sprint";
    case Kind::qualifying: return "qualifying";
    case Kind::practice: return "practice";
    default: return "other";
    }
}

const char *tone_name(int tone)
{
    switch (tone) {
    case tone_green: return "green";
    case tone_amber: return "amber";
    case tone_red: return "red";
    default: return "white";
    }
}

std::string systems_text(uint32_t systems)
{
    std::string out;
    for (Sys s : kAllSys)
        if (systems & bit(s)) {
            if (!out.empty()) out += '+';
            out += sys_name(s);
        }
    return out.empty() ? "none" : out;
}

const EraData *texts_era(const Data &data, sb::Era e)
{
    if (e != sb::Era::unknown)
        if (const EraData *ed = find_era(data, e)) return ed;
    if (const EraData *ed = find_era(data, sb::Era::v8_2008)) return ed;
    return data.eras.empty() ? nullptr : &data.eras.front();
}

std::vector<CarSpec> car_specs(const Data &data, const SessionInput &in, std::vector<std::string> *lines)
{
    struct Seen {
        sb::CarFacts facts;
        sb::EraGuess guess{sb::Era::unknown, 0, false, false, "none"};
        const char *source = "none";
    };
    std::vector<Seen> seen;
    std::vector<sb::CarFacts> grid;
    for (const CarInput &c : in.cars) {
        Seen s;
        s.facts.content_id = in.content_id;
        s.facts.ers_max_deploy = c.ers_max_deploy;
        s.facts.mguh_efficiency = c.mguh_efficiency;
        s.facts.deploy_limit = c.deploy_limit;
        // the vehicle id first, then the participant's team id (a season pack names its year in both)
        const bool by_team = sb::year_from_id(c.vehicle_id) == 0 && sb::year_from_id(c.team_id) > 0;
        s.facts.vehicle_id = by_team ? c.team_id : c.vehicle_id;
        s.guess = sb::detect_era(s.facts);
        s.source = by_team && std::string_view(s.guess.source) == "id" ? "team" : s.guess.source;
        grid.push_back(s.facts);
        seen.push_back(s);
    }
    // a grid with KERS cars and cars without it is 2009, whatever each car alone looks like
    const sb::Era from_grid = sb::grid_era(grid);
    std::vector<CarSpec> out;
    for (size_t i = 0; i < in.cars.size(); ++i) {
        const CarInput &c = in.cars[i];
        Seen &s = seen[i];
        const std::string_view src(s.source);
        if (from_grid != sb::Era::unknown && (src == "ers" || src == "none")) {
            s.guess.era = from_grid;
            s.guess.year = 2009;
            s.source = "grid";
        }
        const float ers = c.ers_max_deploy, mguh = c.mguh_efficiency;
        uint32_t sys = 0;
        if (const EraData *ed = s.guess.era == sb::Era::unknown ? nullptr : find_era(data, s.guess.era)) {
            sys = ed->systems;
            if (ers >= 0 && !(ers > 0)) sys &= ~kHybrid;          // the ERS facts say no KERS/ERS at all
            if (mguh >= 0 && !(mguh > 0)) sys &= ~bit(Sys::mguh); // ... or no MGU-H
        } else {
            // no data for the era (or unknown, Ruling 6): the common systems and what the ERS facts show
            sys = kCommon;
            if (ers > 0)
                sys |= mguh > 0 ? bit(Sys::ers) | bit(Sys::mguh)
                                : c.deploy_limit >= 1.2e7f ? bit(Sys::ers) : bit(Sys::kers);
        }
        if (!(in.refuel && *in.refuel)) sys &= ~bit(Sys::refuel);
        // KERS eras: a car has KERS only when its ERS facts show it or team_systems says so. A car with no ERS block
        // reads -1, not 0 (the 2009 grid of the first in-game run; SWOFTY 2011 ships its caterham, hrt and haas
        // without KERS), so -1 does not keep the era's KERS. 2009 wants a KERS reading (some deploy, no MGU-H); in
        // 2011-2013 any deploy keeps it (a pack that leaves the game's own ERS on every car, as bydanix 2012 may).
        uint32_t keep = 0;
        if (s.guess.era == sb::Era::kers_2009 || s.guess.era == sb::Era::kers_drs_2011) {
            const bool shows = s.guess.era == sb::Era::kers_2009 ? ers > 0 && !(mguh > 0) : ers > 0;
            if (shows)
                keep |= bit(Sys::kers);
            else
                sys &= ~bit(Sys::kers);
        }
        // team_systems, keys "YYYY/<id>": the car's full vehicle id first, then its full team id (the installed
        // packs' real ids: SWOFTY's vehicles are game slots, e.g. its 2009/2010 Renault is "lotus"), then the short
        // key after the last '/' of each ("YYYY/ferrari", for packs data/teams.json does not name). The first hit is
        // the car's entry. A system that some entry of that year lists is per team that year: the cars with no
        // entry for it lose it (2009 KERS, 2010 F-duct), unless their ERS facts showed it (keep).
        if (!data.team_systems.empty()) {
            int year = s.guess.year;
            if (!year) year = sb::year_from_id(c.team_id);
            if (!year) year = sb::year_from_id(c.vehicle_id);
            if (year > 0) {
                const std::string prefix = std::to_string(year) + "/";
                uint32_t per_team = 0, mine = 0;
                for (auto it = data.team_systems.lower_bound(prefix);
                     it != data.team_systems.end() && it->first.compare(0, prefix.size(), prefix) == 0; ++it)
                    per_team |= it->second;
                auto short_key = [](const std::string &id) {
                    const size_t slash = id.rfind('/');
                    return slash == std::string::npos ? id : id.substr(slash + 1);
                };
                for (const std::string &key :
                     {c.vehicle_id, c.team_id, short_key(c.vehicle_id), short_key(c.team_id)}) {
                    if (key.empty()) continue;
                    if (auto it = data.team_systems.find(prefix + key); it != data.team_systems.end()) {
                        mine = it->second;
                        break;
                    }
                }
                sys = (sys & ~(per_team & ~keep)) | mine;
            }
        }
        CarSpec cs;
        cs.car = c.car;
        cs.player = c.player;
        cs.era = s.guess.era;
        cs.systems = sys;
        cs.code = c.code;
        cs.human = c.human && !c.player;
        out.push_back(cs);
        if (lines)
            lines->push_back(fmt("car %d player %d code %s vehicle %s era %s year %d source %s systems %s", c.car,
                                 c.player ? 1 : 0, dash(c.code), dash(c.vehicle_id), sb::era_name(cs.era),
                                 s.guess.year, s.source, systems_text(sys).c_str()));
    }
    return out;
}

// ---- Game -----------------------------------------------------------------------------------------------------

Game::Game(GameIo &io) : io_(io) { rows_.reset(); }
Game::~Game() = default;

void Game::set_data(const Data *d) { data_ = d; }

void Game::set_texts(const EraData *ed)
{
    texts_ = ed;
    if (!ed) return;
    int ok = 0;
    for (int i = 0; i < row_count; ++i) {
        const Row r = (Row)i;
        if (r != Row::status && r != Row::ask) io_.row_value(r, 0); // the engine starts every row at NORMAL
        if (!ed->rows[i].empty() && io_.row_text(r, ed->rows[i][0]) == "ok") ok++;
        io_.row_tone(r, tone_white);
    }
    log(fmt("texts era %s rows %d", sb::era_name(ed->era), ok));
}

void Game::open()
{
    if (started_ || engine_) end("start");
    debrief_.reset(); // the last session's card is over
    restarts_ = 0;
    clock_ = 0;
    racing_ = false;
    if (!data_) return;
    const EraData *ed = texts_era(*data_, sb::Era::unknown);
    log(fmt("open texts %s", ed ? sb::era_name(ed->era) : "-"));
    set_texts(ed);
    io_.row_text(Row::status, "STANDBY");
}

void Game::start(const SessionInput &in)
{
    if (started_ || engine_) end("start");
    input_ = in;
    begin(in);
    watch_screen();
}

void Game::begin(const SessionInput &in)
{
    started_ = true;
    reduced_ = false;
    player_ = -1;
    player_tick_ = 0;
    player_lap_ = 0;
    seen_.clear();
    ticks_.clear();
    view_ = EngineView{};
    rows_.reset();
    off_.clear();
    notice_.clear();
    notice_at_ = -1;
    screen_.reset();
    quick_.close();
    note_at_ = -1;
    practice_.reset();
    practice_over_at_ = -1;
    practice_lap_ = -1;
    practice_tick_ = 0;
    if (!data_) {
        off_ = "no_data";
        log("engine off reason no_data");
        log("widget off no_data");
        return;
    }
    std::vector<std::string> lines;
    spec_ = SessionSpec{};
    spec_.kind = in.kind;
    spec_.laps = in.kind == Kind::qualifying ? kQualiLaps : in.laps;
    spec_.seed = session_seed(in.content_id, in.track, in.kind, in.start_time, restarts_);
    spec_.settings = in.settings;
    spec_.cars = car_specs(*data_, in, &lines);
    sb::Era player_era = sb::Era::unknown;
    for (const CarSpec &c : spec_.cars)
        if (c.player && player_ < 0) {
            player_ = c.car;
            player_era = c.era;
        }
    log(fmt("session kind %s laps %d track %s content %s seed %016llx restarts %d refuel %s cars %d player %d",
            kind_name(in.kind), spec_.laps, dash(in.track), dash(in.content_id), (unsigned long long)spec_.seed,
            restarts_, in.refuel ? (*in.refuel ? "yes" : "no") : "unknown", (int)spec_.cars.size(), player_));
    for (const std::string &l : lines) log(l);
    set_texts(texts_era(*data_, player_era));

    auto off = [&](const char *reason, const char *status) {
        off_ = reason;
        log(fmt("engine off reason %s", reason));
        log(fmt("widget off %s", reason));
        io_.row_text(Row::status, status);
    };
    if (!in.room.empty()) {
        log(fmt("multiplayer off role %s", in.room.c_str()));
        return off("multiplayer", "ONLINE OFF");
    }
    if (in.kind == Kind::other) return off("practice", "STANDBY");
    if (player_ < 0) return off("no_player", "STANDBY");

    const bool race = in.kind == Kind::race || in.kind == Kind::sprint;
    spec_.intro = race && !saved_.intro_done && spec_.laps >= kIntroLaps;
    spec_.quick_button = quick_button_;
    spec_.dry = race ? saved_.dry : 0;
    if (spec_.intro) log("first race fault planned");
    else if (spec_.dry > 0) log(fmt("empty races %d", spec_.dry));
    engine_ = std::make_unique<Engine>(*data_, spec_);
    log(fmt("engine on planned %d", (int)engine_->planned().size()));
    for (const Planned &p : engine_->planned())
        log(fmt("planned car %d fault %s start %d first_stage %d stages %d", p.car, p.fault.c_str(), p.start,
                p.first_stage, (int)p.after.size()));
    if (!in.cars_live) {
        reduced_ = true;
        log("reduced mode reason cars_live_unavailable");
        log("widget reduced (no effects on the car)");
    }
}

void Game::race_started() { racing_ = true; }

void Game::playback()
{
    log(fmt("playback: no faults here%s", held_ ? "; the race's debrief waits for its end" : ""));
    if (started_ || engine_) end("replay");
    if (held_) debrief_ = std::exchange(held_, std::nullopt);
}

void Game::driven()
{
    held_.reset();
    debrief_.reset();
}

void Game::room_seen(const std::string &role)
{
    if (role.empty() || !engine_) return;
    // the room was not in the context when the run started: stop it now, then stay off as a room session does
    log(fmt("room seen role %s while running", role.c_str()));
    end("multiplayer");
    input_.room = role;
    begin(input_);
    watch_screen();
}

int Game::tick_of(int lap, int sector) const
{
    if (spec_.kind == Kind::qualifying) return (lap - 1) * 3 + std::clamp(sector, 0, 2) + 1;
    return lap;
}

void Game::frame(double dt, const std::vector<CarLap> &laps)
{
    clock_ += dt;
    if (!engine_) return watch_screen();
    // a pit hold the game answered "late": tried again each frame while the engine still wants it (Act::pit_hold 0
    // takes it out of late_), at most kHoldTries times
    for (auto it = late_.begin(); it != late_.end();) {
        const int car = it->first;
        LateHold &h = it->second;
        const std::string r = io_.pit_hold_set(car, h.seconds);
        h.tries++;
        if (r == "ok") {
            const std::optional<uint32_t> s = io_.pit_serves(car);
            log(fmt("pit_hold set car %d seconds %g result ok serves %s (retry %d)", car, double(h.seconds),
                    s ? std::to_string(*s).c_str() : "?", h.tries));
            holds_[car] = s;
            it = late_.erase(it);
        } else if (r != "late" || h.tries >= kHoldTries) {
            log(fmt("pit_hold gave up car %d tries %d result %s", car, h.tries, r.c_str()));
            it = late_.erase(it);
        } else {
            ++it;
        }
    }
    const bool race = spec_.kind == Kind::race || spec_.kind == Kind::sprint;
    for (const CarLap &l : laps) {
        if (!engine_) break;
        if (spec_.kind == Kind::practice) { // each new lap of the player's is one more, whatever the counter does
            if (l.car == player_ && l.lap != practice_lap_) {
                practice_lap_ = l.lap;
                player_tick_ = ++practice_tick_;
                carry(engine_->progress(l.car, practice_tick_, 0));
            }
            continue;
        }
        if (l.lap < 1) continue;
        if (race && !racing_ && l.lap < 2) continue; // the grid and the formation lap
        const std::pair<int, int> at{l.lap, l.sector};
        auto it = seen_.find(l.car);
        if (it != seen_.end() && it->second == at) continue;
        const int t = tick_of(l.lap, l.sector);
        if (l.car == player_) {
            // Ruling 13: only a lap back to 1, or 2 laps back or more, is a restart (real restarts also come as
            // session.end a == 1); a sector back or one lap back is a flashback: the run and its fault carry on (the
            // engine ignores the lower ticks until the car is past them again)
            if (l.lap < player_lap_ && (l.lap <= 1 || player_lap_ - l.lap >= 2)) {
                log(fmt("restart tick %d -> %d", player_tick_, t));
                end("restart");
                restarts_++;
                begin(input_);
                if (!engine_) return;
                return frame(0, laps); // the new run takes this frame's laps
            }
            if (it != seen_.end() && t < tick_of(it->second.first, it->second.second))
                log(fmt("flashback tick %d -> %d (run kept)", tick_of(it->second.first, it->second.second), t));
            player_lap_ = std::max(player_lap_, l.lap);
        }
        seen_[l.car] = at;
        int &ct = ticks_[l.car];
        ct = std::max(ct, t);
        if (l.car == player_) player_tick_ = std::max(player_tick_, t);
        carry(engine_->progress(l.car, l.lap, l.sector));
    }
    if (!engine_) return;
    for (const auto &[r, v] : rows_.due(clock_)) {
        log(fmt("row settled %s value %d", row_name(r), v));
        carry(engine_->row(r, v));
    }
    // the quick fix: its option applies as a settled MFD change of that row, which moves with it
    const bool was_open = quick_.open();
    if (const std::optional<QuickOption> o = quick_.frame(clock_, engine_->quick_options())) {
        const std::vector<std::string> *texts = texts_ ? &texts_->rows[(int)o->row] : nullptr;
        const std::string text = texts && o->value < (int)texts->size() ? (*texts)[o->value] : "";
        io_.row_value(o->row, o->value);
        if (!text.empty()) io_.row_text(o->row, text);
        rows_.force(o->row, o->value);
        log(fmt("quick apply %s value %d text %s", row_name(o->row), o->value, dash(text)));
        carry(engine_->row(o->row, o->value));
    } else if (was_open && !quick_.open()) {
        log("quick close");
    }
    step_practice();
    // the pit hold is one-shot: once the stop held the car to the end it is disarmed and the engine told
    std::vector<std::pair<int, uint32_t>> served;
    for (auto &[car, armed] : holds_) {
        const std::optional<uint32_t> now = io_.pit_serves(car);
        if (!now) continue;
        if (!armed) { // unreadable when armed: the first reading is the base
            armed = now;
            continue;
        }
        if (*now > *armed) served.push_back({car, *now});
    }
    for (const auto &[car, serves] : served) {
        log(fmt("pit_hold served car %d serves %u", car, unsigned(serves)));
        const std::string r = io_.pit_hold_set(car, 0);
        log(fmt("pit_hold clear car %d result %s (served)", car, r.c_str()));
        holds_.erase(car);
        carry(engine_->pit_served(car));
    }
    watch_view();
    watch_screen();
}

void Game::mfd_row(Row r, int new_index, bool pressed)
{
    if (!data_) return;
    if (r == Row::ask) {
        if (!pressed || !engine_) return;
        log("ask");
        carry(engine_->ask());
        watch_view();
        return;
    }
    if (r == Row::status) return;
    close_quick(); // the MFD cuts in: its change is the one that counts
    const std::vector<std::string> *texts = texts_ ? &texts_->rows[(int)r] : nullptr;
    const bool known = texts && new_index >= 0 && new_index < (int)texts->size();
    log(fmt("row %s value %d text %s", row_name(r), new_index, known ? (*texts)[new_index].c_str() : "?"));
    if (known) io_.row_text(r, (*texts)[new_index]); // the era's text, never the manifest's generic value
    if (engine_) rows_.change(r, new_index, clock_);
}

void Game::tell(const std::string &note)
{
    note_ = note;
    note_at_ = clock_;
    watch_screen();
}

void Game::practice(const std::string &fault_id)
{
    if (!engine_) return; // no session, a room, a time trial
    if (spec_.kind != Kind::practice) return tell("Practice only");
    log(fmt("practice ask %s", fault_id.empty() ? "random" : fault_id.c_str()));
    practice_ = fault_id;
    practice_at_ = clock_ + kPracticeIn;
}

// The fault asked for in free practice starts a moment later, and is cleared a while after it is over.
void Game::step_practice()
{
    if (practice_ && clock_ >= practice_at_ - 1e-9) {
        const std::string id = *practice_;
        practice_.reset();
        std::vector<Action> acts;
        if (engine_->practice(id, acts)) {
            close_quick();
            carry(acts);
            log(fmt("practice start %s name %s", id.empty() ? "random" : id.c_str(), engine_->view().name.c_str()));
        } else {
            const Fault *f = nullptr;
            for (const Fault &x : data_->faults)
                if (x.id == id) f = &x;
            log(fmt("practice none %s", dash(id)));
            tell(f && f->needs ? "No " + f->tag : "Not this car");
        }
        practice_over_at_ = -1;
    }
    if (!engine_->practice_over()) {
        practice_over_at_ = -1;
    } else if (practice_over_at_ < 0) {
        practice_over_at_ = clock_ + kPracticeOut;
    } else if (clock_ >= practice_over_at_) {
        practice_over_at_ = -1;
        carry(engine_->practice_stop());
        log("practice stop");
    }
}

void Game::quick_tap()
{
    if (!engine_) return;
    const bool was_open = quick_.open();
    quick_.tap(clock_, engine_->quick_options());
    const QuickView v = quick_.view(clock_);
    if (!was_open && v.open) log(fmt("quick open options %d", (int)v.options.size()));
    else if (was_open && !v.open) log("quick close");
    else if (v.open && v.marked < 0) log("quick mark none");
    else if (v.open) log(fmt("quick mark %s value %d", row_name(v.options[v.marked].row), v.options[v.marked].value));
    watch_screen();
}

void Game::close_quick()
{
    if (!quick_.open()) return;
    quick_.close();
    log("quick close");
}

void Game::carry(const std::vector<Action> &acts)
{
    bool fresh = true;
    for (const Action &a : acts) {
        switch (a.act) {
        case Act::apply: {
            const EffectSpec &e = a.effect;
            if (reduced_) {
                log(fmt("layer skip car %d key %s field %s op %c value %g (reduced mode)", a.car, a.key.c_str(),
                        e.field.c_str(), e.op, double(e.value)));
                break;
            }
            const std::string r = io_.layer_add(a.car, a.key, e);
            log(fmt("layer apply car %d key %s field %s op %c value %g result %s", a.car, a.key.c_str(), e.field.c_str(),
                    e.op, double(e.value), r.c_str()));
            if (r == "ok") keys_.insert({a.car, a.key});
            else if (r == "unavailable") {
                reduced_ = true;
                log("reduced mode reason apply_unavailable");
                log("widget reduced (no effects on the car)");
            }
            break;
        }
        case Act::remove: {
            int n = 0;
            if (keys_.erase({a.car, a.key})) n = io_.layer_drop(a.car, a.key);
            log(fmt("layer remove car %d key %s layers %d", a.car, a.key.c_str(), n));
            break;
        }
        case Act::row_text: {
            const std::string r = io_.row_text(a.row, a.text);
            log(fmt("row text %s result %s text %s", row_name(a.row), r.c_str(), a.text.c_str()));
            break;
        }
        case Act::row_tone: {
            const std::string r = io_.row_tone(a.row, a.tone);
            log(fmt("row tone %s %s result %s", row_name(a.row), tone_name(a.tone), r.c_str()));
            break;
        }
        case Act::status: {
            const std::string r = io_.row_text(Row::status, a.text);
            io_.row_tone(Row::status, a.tone);
            log(fmt("status tone %s result %s text %s", tone_name(a.tone), r.c_str(), a.text.c_str()));
            break;
        }
        case Act::message: {
            if (a.text.empty()) break;
            if (fresh) { // what was said before and is still waiting is old news; this moment's lines go together
                for (const uint32_t id : spoken_) io_.radio_cancel(id);
                spoken_.clear();
                fresh = false;
            }
            std::vector<std::string> clips;
            if (voice_)
                for (const std::string &s : a.say) clips.push_back(clip_path(s));
            RadioPost p = io_.radio(a.car, a.text, clips);
            log(fmt("message car %d radio %s voice %d text %s", a.car, p.result.c_str(), (int)clips.size(), a.text.c_str()));
            if (!clips.empty() && (p.result == "bad_audio" || p.result == "off")) { // the text always gets there
                p = io_.radio(a.car, a.text, {});
                log(fmt("message car %d radio %s voice 0 text %s", a.car, p.result.c_str(), a.text.c_str()));
            }
            if (p.result == "ok") spoken_.push_back(p.id);
            break;
        }
        case Act::retire: {
            const std::string r = io_.disqualify(a.car);
            auto t = ticks_.find(a.car);
            log(fmt("retire car %d result %s tick %d", a.car, r.c_str(), t == ticks_.end() ? 0 : t->second));
            break;
        }
        case Act::pit_hold: {
            if (a.seconds > 0) {
                const std::string r = io_.pit_hold_set(a.car, a.seconds);
                const std::optional<uint32_t> s = io_.pit_serves(a.car);
                log(fmt("pit_hold set car %d seconds %g result %s serves %s", a.car, double(a.seconds), r.c_str(),
                        s ? std::to_string(*s).c_str() : "?"));
                if (r == "ok") {
                    holds_[a.car] = s;
                } else if (r == "late" && !late_.count(a.car)) {
                    late_[a.car] = LateHold{a.seconds, 0};
                    log(fmt("pit_hold retry car %d result late (each frame, up to %d tries)", a.car, kHoldTries));
                }
                break;
            }
            late_.erase(a.car); // the engine no longer wants it
            if (holds_.count(a.car)) {
                const std::string r = io_.pit_hold_set(a.car, 0);
                log(fmt("pit_hold clear car %d result %s (engine)", a.car, r.c_str()));
                holds_.erase(a.car);
            }
            break;
        }
        case Act::row_value: {
            io_.row_value(a.row, a.value);
            if (texts_ && a.value < (int)texts_->rows[(int)a.row].size()) io_.row_text(a.row, texts_->rows[(int)a.row][a.value]);
            rows_.force(a.row, a.value);
            log(fmt("row reset %s", row_name(a.row)));
            break;
        }
        case Act::rival_notice:
            rival_notice(a.car, a.text, a.title, a.right);
            break;
        }
    }
}

void Game::watch_view()
{
    if (!engine_) return;
    const EngineView v = engine_->view();
    const EngineView &p = view_;
    const int c = player_, t = player_tick_;
    if (v.fault && v.stage > 0) {
        if (!p.fault)
            log(fmt("fault %s car %d stage %d/%d tick %d name %s", p.name == v.name && !p.warning ? "reopen" : "start", c, v.stage,
                    v.stages, t, v.name.c_str()));
        else if (p.name != v.name)
            log(fmt("fault start car %d stage %d/%d tick %d name %s", c, v.stage, v.stages, t, v.name.c_str()));
        else if (p.stage != v.stage)
            log(fmt("fault stage car %d stage %d/%d tick %d name %s", c, v.stage, v.stages, t, v.name.c_str()));
    } else if (v.warning) {
        if (!p.warning || p.name != v.name) log(fmt("fault warn car %d tick %d name %s", c, t, v.name.c_str()));
        if (v.holding && !(p.warning && p.holding)) log(fmt("fault hold car %d tick %d name %s", c, t, v.name.c_str()));
    } else {
        if (p.fault && !v.name.empty()) log(fmt("fault fix car %d tick %d name %s", c, t, v.name.c_str()));
        if (v.safe && !p.safe) log(fmt("fault %s car %d tick %d name %s", v.avoided ? "avoided" : "safe", c, t, v.name.c_str()));
        if (!p.name.empty() && v.name.empty()) log(fmt("fault clear car %d tick %d", c, t));
    }
    if (v.fault != p.fault || v.stage != p.stage || v.stages != p.stages || v.safe != p.safe || v.name != p.name)
        log(fmt("widget fault %d stage %d/%d left %d %s safe %d name %s", v.fault ? 1 : 0, v.stage, v.stages, v.left,
                v.sectors ? "sectors" : "laps", v.safe ? 1 : 0, dash(v.name)));
    view_ = v;
}

void Game::rival_notice(int car, const std::string &text, const std::string &title, const std::string &right)
{
    if (!engine_ || text.empty()) return;
    log(fmt("rival car %d text %s", car, text.c_str()));
    notice_ = title;
    notice_right_ = right;
    notice_at_ = clock_;
    watch_screen();
}

// Feeds the screen and logs what it shows when that changes.
void Game::watch_screen()
{
    ScreenInput in;
    in.mode = !started_ ? WidgetMode::none : engine_ ? WidgetMode::on : WidgetMode::off;
    in.off_reason = off_;
    in.reduced = reduced_;
    in.always = always_;
    in.view = view_;
    in.quick = quick_.view(clock_);
    in.quiet = spec_.kind == Kind::practice;
    in.note = note_;
    in.note_at = note_at_;
    in.rival_title = notice_;
    in.rival_right = notice_right_;
    in.rival_at = notice_at_;
    in.now = clock_;
    screen_.update(in);
    const ScreenModel &m = screen_.model();
    const std::string line = m.form == Form::none ? "screen none"
                                                  : fmt("screen %s tint %s title %s right %s", form_name(m.form),
                                                        tint_name(m.tint), m.title.c_str(), dash(m.right));
    if (line == shown_ || (shown_.empty() && m.form == Form::none)) return;
    log(line);
    shown_ = line;
}

void Game::end(const char *why)
{
    if (engine_) {
        carry(engine_->finish());
    }
    const bool restart = std::string_view(why) == "restart";
    if (restart && debrief_) held_ = std::exchange(debrief_, std::nullopt); // the playback again
    else if (!restart && std::string_view(why) != "replay") held_.reset();  // nothing plays it back any more
    // practice leaves nothing to tell or to remember, nor does a run started for a playback
    if (engine_ && spec_.kind != Kind::practice && std::string_view(why) != "replay") {
        const Debrief &d = engine_->debrief();
        log(fmt("debrief score %d faults %d touches %d", d.score, (int)d.items.size(), d.unrelated_touches));
        const Saved before = saved_;
        next_saved(saved_, {spec_.kind, // on its last lap: the counter says laps - 1 there, and laps at the finish
                              spec_.laps > 0 && player_lap_ >= std::max(1, spec_.laps - 1), d.intro, (int)d.items.size()});
        saved_changed_ |= saved_ != before;
        if (std::string_view(why) == "end") debrief_ = d; // a restart or a new start is not the end of the session
        if (restart) held_ = d;                           // unless what follows is its playback
    }
    // the backstop: nothing the engine forgot stays on the car
    const size_t layers_left = keys_.size(), holds_left = holds_.size();
    for (const auto &[car, key] : keys_) {
        const int n = io_.layer_drop(car, key);
        log(fmt("layer remove car %d key %s layers %d", car, key.c_str(), n));
    }
    keys_.clear();
    for (const auto &[car, armed] : holds_) {
        const std::string r = io_.pit_hold_set(car, 0);
        log(fmt("pit_hold clear car %d result %s (end)", car, r.c_str()));
    }
    holds_.clear();
    late_.clear();
    close_quick();
    practice_.reset();
    note_at_ = -1;
    screen_.reset(); // the screen goes with the session
    if (!shown_.empty() && shown_ != "screen none") log("screen none");
    shown_.clear();
    if (started_ || engine_)
        log(fmt("session end reason %s layers_left %d holds_left %d", why, (int)layers_left, (int)holds_left));
    engine_.reset();
    started_ = false;
    reduced_ = false;
    rows_.reset();
    seen_.clear();
    ticks_.clear();
    view_ = EngineView{};
    player_tick_ = 0;
    player_lap_ = 0;
    off_.clear();
    notice_.clear();
    notice_at_ = -1;
}

} // namespace sw
