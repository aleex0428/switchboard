// SWITCHBOARD's game layer logic. Pure C++ (no Swofty SDK): plugin.cpp reads the game (cars, laps, MFD rows, events)
// and wires a GameIo over the real SDK; tests/plugin_test.cpp drives the same logic with a fake GameIo (Ruling 4: the
// SDK fakes cannot drive cars::live layers or sessions on the host).
//
// Session flow (plugin.cpp):
//   session.start            -> Game::open()        (default row texts, STATUS "STANDBY"; nothing runs yet)
//   cars on track (live::)   -> Game::start(input)  (cars, eras, systems, seed; the Engine for race/sprint/qualifying)
//   race.start / lights out  -> Game::race_started() (race and sprint ticks only count from then, or from lap 2)
//   every unpaused frame     -> Game::frame(dt, laps) (progress() when a car's lap/sector changes, the debounced rows,
//                                                      the pit hold)
//   hud.mfd.row              -> Game::mfd_row()      (the row's era text at once; the value to the Engine once settled;
//                                                      ASK ENGINEER straight to Engine::ask())
//   session.end / unload     -> Game::end(why)       (Engine::finish(), every layer and the pit hold released)
// Ruling 13: a player lap that goes back to 1, or 2 laps back or more, ends the run and starts a new Engine with another
// seed (restarts + 1); a sector back (qualifying) or one lap back is a flashback: the run and its fault carry on (the
// engine ignores lower ticks). Real restarts also arrive as session.end with a == 1 (end("restart"), then open()).
// A Swofty room seen in an event context after the run started stops it (room_seen()).
//
// Log lines (all "[switchboard] ...", one per line; free text always last so a parser can split on spaces):
//   data ok eras <n> faults <n> teams <n> files <n>
//   data error <message>
//   data off (<reason>)
//   open texts <era>
//   session kind <race|sprint|qualifying|other> laps <n> track <t|-> content <c|-> seed <16 hex> restarts <n>
//           refuel <yes|no|unknown> cars <n> player <idx|-1>
//   car <idx> player <0|1> code <XXX|-> vehicle <id|-> era <era> year <y> source <id|team|content|ers|grid|none>
//       systems <a+b+...|none>
//   texts era <era> rows <n>
//   engine on planned <n>
//   engine off reason <no_data|practice|multiplayer|no_player>
//   planned car <idx> fault <id> start <tick> first_stage <n> stages <n>
//   multiplayer off role <role>
//   reduced mode reason <cars_live_unavailable|apply_unavailable>
//   layer apply car <c> key <k> field <f> op <s|x> value <v> result <ok|late|unavailable|invalid>
//   layer skip car <c> key <k> field <f> op <s|x> value <v> (reduced mode)
//   layer remove car <c> key <k> layers <n>
//   fault start|stage|reopen car <c> stage <k>/<n> tick <t> name <NAME>
//   fault fix|safe car <c> tick <t> name <NAME>
//   fault clear car <c> tick <t>
//   retire car <c> result <r> tick <t>
//   pit_hold set car <c> seconds <s> result <r> serves <n|?> [(retry <n>)]
//   pit_hold retry car <c> result late (each frame, up to <n> tries)   (once per hold the game answered late)
//   pit_hold gave up car <c> tries <n> result <r>   (still late after kHoldTries, or another answer: never armed)
//   pit_hold served car <c> serves <n>
//   pit_hold clear car <c> result <r> (<served|engine|end>)
//   status tone <white|green|amber|red> result <r> text <TEXT>
//   row tone <row> <tone> result <r>
//   row <row> value <i> text <TEXT>            (the player's change, shown at once)
//   row settled <row> value <i>                (the debounced value sent to Engine::row)
//   ask
//   message car <c> radio <r> text <TEXT>
//   rival car <c> text <TEXT>                  (a rival's notice reached the layer)
//   widget off <multiplayer|practice|no_player|no_data>
//   widget reduced (no effects on the car)
//   widget fault <0|1> stage <k>/<n> left <t> <laps|sectors> safe <0|1> name <NAME|->
//   widget rival on text <TEXT> | widget rival off      (the notice line, as the LCD shows it; off also when the
//                                                        session ends or restarts with a notice on screen)
//   (each widget line only when what it tells changes; widget.hpp has what the widget draws)
//   restart tick <a> -> <b>
//   flashback tick <a> -> <b> (run kept)       (the player's tick went down without a restart, Ruling 13)
//   room seen role <role> while running        (then session end reason multiplayer, and the off run's lines)
//   debrief score <n> faults <n> touches <n>  (every time an engine run ends; Task 10's tool parses it)
//   debrief card <widget+popup|popup> pages <n> result <r>   (plugin.cpp: where the card went; result: the popup's;
//                                                           the popup always, the widget when its slot was visible)
//   session end reason <why> layers_left <n> holds_left <n>
//   (Task 9, plugin.cpp and trust.hpp; career keys have no spaces)
//   career key <key> from <id|slot|tracker|new> trust <t> file <there|absent|unreadable>   (the run starts)
//   career none (<not career mode|multiplayer|no career id>)                  (the run starts outside one: trust -1)
//   trust <key> <old> -> <new> score <s>       (the session's debrief moved the career's trust; Task 10 parses it)
//   trust <key> <old> unchanged score <s> faults 0   (Ruling 11: no player fault in the session, nothing written)
//   trust skip key <key> file unreadable       (trust.json is there but did not read: nothing written)
//   trust write <result> key <key>             (the write failed)
//   career created key <key|-> tracked <0|1> slots_before <n>   (career.created; tracked: "<tracker>:new")
//   career loaded key <key|-> track <kept|new>   (career.loaded; kept: the career just created)
//   trust forget <key> result <r>              (career.created: an old "<tracker>:new" value removed)
//   trust forget skip <key> file unreadable
//   trust move <from> -> <to> value <t> result <r> (<saving|saved|unloaded|session>)   (the key followed the id)
//   trust move none <from> -> <to> (<why>)     (no value under the old key yet: only the key moved)
//   trust move skip <from> -> <to> file unreadable (<why>)   (nothing moved; tried again at the next follow)
//   trust file broken: kept as trust.broken.json (<result>); every career starts again at 50
#pragma once
#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "data.hpp"
#include "engine.hpp"
#include "era.hpp"
#include "widget.hpp"

namespace sw {

// The game calls the layer makes. Results are the SDK's names: "ok", "late", "unavailable", "invalid" (MFD: "ok",
// "no_row", "bad_value", "off"; radio: the radio's names).
struct GameIo {
    virtual ~GameIo() = default;
    // Adds one field to the layer `key` of the car (a cars::live::Layer kept under that key).
    virtual std::string layer_add(int car, const std::string &key, const EffectSpec &e) = 0;
    // Takes every layer kept under `key` off the car; returns how many there were.
    virtual int layer_drop(int car, const std::string &key) = 0;
    virtual std::string row_value(Row r, int index) = 0;
    virtual std::string row_text(Row r, const std::string &text) = 0;
    virtual std::string row_tone(Row r, int tone) = 0;
    virtual std::string pit_hold_set(int car, float seconds) = 0;
    // The stops this session that held the car to the end (sessions::pit_hold().serves); empty if unreadable.
    virtual std::optional<uint32_t> pit_serves(int car) = 0;
    virtual std::string disqualify(int car) = 0;
    virtual std::string radio(int car, const std::string &text) = 0;
    virtual void log(const std::string &line) = 0; // without the "[switchboard] " prefix
};

// Ruling 8: a row value reaches Engine::row() only after it stayed unchanged for kSettle seconds of session time.
class RowDebounce {
public:
    static constexpr double kSettle = 1.5;
    void reset(); // every row delivered at 0, nothing pending
    void change(Row r, int value, double now);
    // The rows whose latest value has stayed kSettle s and differs from the one delivered last, in row order.
    std::vector<std::pair<Row, int>> due(double now);

private:
    struct Slot {
        int value = 0, delivered = 0;
        double since = 0;
        bool pending = false;
    };
    Slot slots_[row_count];
};

struct CarInput {
    int car = -1;
    bool player = false;
    std::string code;       // live::name_code
    std::string vehicle_id; // the event context's participant vehicle
    std::string team_id;    // the participant's team identity
    float ers_max_deploy = -1, mguh_efficiency = -1, deploy_limit = -1; // cars::live ERS facts, -1 unreadable
    bool human = false;     // a human drives it (the context's participant, or a second live:: player): no rival fault
};

struct SessionInput {
    Kind kind = Kind::other;
    int laps = 0; // race/sprint: the race's laps (0 unknown); qualifying: ignored (kQualiLaps)
    std::string content_id, track;
    int64_t start_time = 0;   // wall clock at the session's start (seconds)
    std::optional<bool> refuel; // the session's rules refuel; empty when the layer cannot read them
    std::string room;         // the multiplayer room's role; empty outside a room
    bool cars_live = true;    // cars::live available
    Settings settings;
    std::vector<CarInput> cars;
};

struct CarLap {
    int car = -1;
    int lap = 0;    // live:: lap (1-based)
    int sector = 0; // 0-2
};

// The data files plugin.cpp reads with storage:: (relative to the addon's folder). The manifest's
// operations.native[].files must ship them (plugin_test checks it).
inline constexpr const char *kDataEras = "data/eras.json";
inline constexpr const char *kDataTeams = "data/teams.json"; // team_systems (Task 6)
inline constexpr const char *kDataFaults = "data/faults"; // every *.json in it

inline constexpr int kQualiLaps = 10; // qualifying is planned over this many laps of sectors (the engine's default)
inline constexpr int kHoldTries = 600; // a pit hold answered "late" is tried again on this many frames at most (~10 s)

uint64_t session_seed(std::string_view content, std::string_view track, Kind kind, int64_t start_time, int restarts);
Settings settings_from(std::string_view hints, std::string_view frequency, bool rivals, bool retirements);
Kind kind_from_live_type(unsigned type); // F1 25 session types: 5-14 qualifying, 15-17 race, the rest other
const char *kind_name(Kind k);
const char *tone_name(int tone);
std::string systems_text(uint32_t systems); // "engine+brakes+..." or "none"

// The car specs the Engine gets: each car's era (detect_era, the team id when the vehicle id has no year, grid_era for
// a 2009 grid) and systems (its era's, minus KERS/ERS/MGU-H its ERS facts say it lacks, minus refuel unless the rules
// refuel; in 2009-2013 KERS only when the ERS facts show it (-1 does not); then team_systems: a system some entry of
// the year lists is per team that year, so the others lose it, and the car's own entry adds (looked up by full vehicle
// id, full team id, then the short key of each); an era with no data: the common systems and what the ERS facts show). `lines` gets one "car ..." log line per car.
std::vector<CarSpec> car_specs(const Data &data, const SessionInput &in, std::vector<std::string> *lines = nullptr);
// The era whose row texts a car of era `e` shows: its own if the data has it, else v8_2008 (Ruling 6), else the first.
const EraData *texts_era(const Data &data, sb::Era e);

class Game {
public:
    explicit Game(GameIo &io);
    ~Game();
    Game(const Game &) = delete;
    Game &operator=(const Game &) = delete;

    // The data (nullptr: "no data" mode, the layer only logs). Not owned; must outlive the Game.
    void set_data(const Data *d);
    void open();                         // session.start
    void start(const SessionInput &in);  // the cars are on track (ends a run in progress first)
    void race_started();
    void frame(double dt, const std::vector<CarLap> &laps);
    void mfd_row(Row r, int new_index, bool pressed);
    void end(const char *why);
    // The event context shows a Swofty room (role; empty: none). A run in progress stops at once (end("multiplayer"),
    // every layer and hold off) and the session stays off ("multiplayer off role <role>", ONLINE OFF), as when the
    // room was there at the start. No run, or no room: nothing.
    void room_seen(const std::string &role);
    // A rival's notice for the widget (Act::rival_notice from the engine; tests also call it directly).
    void rival_notice(int car, const std::string &text);

    // What the widget shows now (plugin.cpp copies it for the paint callback after every call into the Game).
    WidgetModel widget() const;
    // The debrief of the session that just ended: set by end("end") when the engine ran (race, sprint, qualifying with
    // a player), cleared by open() (the next session). end("unload") after it, restarts and sessions the engine did
    // not run in leave it as it is / empty. plugin.cpp turns it into the card (widget.hpp: debrief_model).
    const std::optional<Debrief> &debrief() const { return debrief_; }

    bool started() const { return started_; }
    bool running() const { return engine_ != nullptr; }
    bool reduced() const { return reduced_; }
    const Engine *engine() const { return engine_.get(); }
    const SessionSpec &spec() const { return spec_; }
    int restarts() const { return restarts_; }
    size_t layers_on() const { return keys_.size(); }
    size_t holds_on() const { return holds_.size(); }
    double clock() const { return clock_; }

private:
    void log(const std::string &line) { io_.log(line); }
    void begin(const SessionInput &in);
    void carry(const std::vector<Action> &acts);
    void watch_view();
    void watch_widget();
    void set_texts(const EraData *ed);
    int tick_of(int lap, int sector) const;

    GameIo &io_;
    const Data *data_ = nullptr;
    std::unique_ptr<Engine> engine_;
    SessionInput input_;
    SessionSpec spec_;
    const EraData *texts_ = nullptr;
    RowDebounce rows_;
    bool started_ = false, reduced_ = false, racing_ = false;
    int restarts_ = 0, player_ = -1, player_tick_ = 0, player_lap_ = 0; // the player's highest tick and lap this run
    double clock_ = 0;
    std::map<int, std::pair<int, int>> seen_; // car -> last (lap, sector) given to progress()
    std::map<int, int> ticks_;                // car -> its tick (for the log lines)
    std::set<std::pair<int, std::string>> keys_; // layer keys with an apply sent to the game
    std::map<int, std::optional<uint32_t>> holds_; // car -> serves when its hold was armed
    struct LateHold {
        float seconds = 0;
        int tries = 0;
    };
    std::map<int, LateHold> late_; // car -> a hold the game answered "late", tried again each frame
    EngineView view_;
    std::optional<Debrief> debrief_;
    std::string off_;         // why the engine is off (the widget says it); empty while it runs
    std::string notice_;      // the latest rival notice and the session time it came
    double notice_at_ = -1;
    std::string shown_rival_; // the notice line the widget showed last (for its log line)
};

} // namespace sw
