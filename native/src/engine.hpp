// SWITCHBOARD's fault engine. Pure C++ (no Swofty SDK): it is given the session (cars, laps, a seed) and the player's
// inputs, and answers with actions for the game layer to carry out. Same Data + SessionSpec + inputs = same actions.
//
// Time. Race and sprint move in laps, qualifying in sectors (a "tick"):
//   race/sprint: tick = the game's lap counter, which is 0 on lap 1: tick n is crossing the line to begin lap n + 1.
//                Tick SessionSpec.laps is the finish: from there on nothing starts, gets worse or ends anybody's race;
//   qualifying:  tick = (lap - 1) * 3 + sector + 1 (sector 0-2), the session has laps * 3 ticks, where laps is the
//                number of laps the engine plans the session over (the game layer's estimate; < 1 means 10).
// progress() only acts when the tick goes up; a lower or equal tick is ignored (a flashback or a restart is the game
// layer's job: finish() and a new Engine with another seed).
//
// The draw (at construction, per car, from its own stream of the seed so a car's draw does not depend on the others):
// how many faults (Settings.frequency x the era's reliability x trust), which ones (weighted, no repeats, each on its
// own row), and when each starts (uniform 10 %-80 % of the session, never on the last tick). A fault's stage lengths
// ("after") are scaled to the session: after * ticks / 30, at least 1, so a 5-lap race runs a 4-stage fault one lap per
// stage. A fault whose stages do not fit before the end starts at a later stage (fewer stages), or does not happen.
// Faults of one car never overlap: the next one waits until the previous is fixed, and none comes after one reached
// its last stage.
//
// Rivals (Settings.rivals, race and sprint only; qualifying never). After the player's draw (which they never change),
// a stream of the session's own (not any car's) draws how many AI cars fail: Normal 0-3 (P 0.25/0.40/0.25/0.10), Few
// half as likely and at most 1, Many 0-4 (0.10/0.30/0.30/0.20/0.10), x the mean reliability of the AI cars' eras (not
// trust), a sprint at most 1; then which AI cars, each at most once (a CarSpec.human car, split screen's second
// player, is never one). A picked car draws its fault (the player's rules:
// era, needs, Ruling 6; only faults with rival_pace > 0) and its start from its own stream, timed in its own ticks.
// A rival's fault is never fixed: from its start to the tick its last stage begins, the layer "<fault>/rival" holds
// engine.power_scale x rival_scale(rival_pace); then the layer comes off and the car retires or recovers. It retires
// (Ruling 9) in race or sprint with Settings.retirements, 40 % of the time: the car's own stream draws it right after
// the fault pick, whatever the setting (so the setting never moves the start); dsq_if_ignored is the player's only. A rival only ever gets apply, remove,
// retire and rival_notice (text: rival_issue_text at the start, rival_retired_text when it retires; Action.text);
// never status, message, row or pit-hold actions, and the player's row()/ask()/pit_served() never touch it.
//
// Layers. An "apply" action adds one field to the layer named by its key (several applies may share a key); "remove"
// takes the whole layer off. Keys: "<fault>/<stage>" (stage 1-based), "<fault>/cost" (the fix's price while the row
// stays on the fix), "<fault>/sequel" (kept until finish), "<fault>/final" (the big pace loss of the last stage when
// the car does not retire), "<fault>/rival" (an AI car's pace loss). finish() removes every layer still on and clears the pit hold.
//
// Signs. A fault with a "warning" is announced that many laps before it starts (scaled, at least 1), with nothing on the
// car yet. Its fix put on then and still on at its lap avoids it (the cost is paid while it is on, then it is safe to go
// back); taken off before, the fault comes on its lap; another value of the row brings it at once, with one mistake. A
// row that was on the fix already counts as put on. The sign waits while another fault is on or was to come first; if
// that makes it late the fault moves with it, or comes without a sign when there is no room. The first race's has none.
// A fault that starts with its row already on the fix moves the row back to NORMAL (Act::row_value): it could not be
// fixed without a mistake otherwise.
//
// The player's rows. row(r, v) is the MFD row r now showing value v (index; 0 = NORMAL). Engine::row ignores STATUS
// and ASK (ASK ENGINEER is ask()). On the row of the player's active fault:
//   the fix value -> fixed (stage layer off, cost on, sequel on), safe_msg after safe_after laps (scaled like the
//                    stages), then back to 0 takes the cost off; leaving the fix value before safe_msg re-opens the
//                    fault at the stage it was in (no free fixes);
//   0             -> nothing (going back to normal is never a mistake);
//   another value -> one stage worse, every change (the game layer debounces the rows, Ruling 8, so only
//                    settled values arrive here).
// Any other row change with no fault on it changes nothing on the car and counts as an unrelated touch, at most once
// per row and lap; a change back to 0 (NORMAL) is never a touch.
#pragma once
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "data.hpp"
#include "era.hpp"

namespace sw {

enum class Kind { race, sprint, qualifying, other, practice };
enum class Hints { engineer, hint, blind }; // also the index into Fault::hint
enum class Freq { few, normal, many };

struct Settings {
    Hints hints = Hints::hint;
    Freq frequency = Freq::normal;
    bool rivals = true;
    bool retirements = false;
    // The team's trust, 0-100 (career mode; -1: not career mode). >= 70: faults x0.8 and hints one level clearer;
    // <= 30: faults x1.25 and hints one level poorer (never past Engineer or Blind; ASK ENGINEER still one on top).
    int trust = -1;
};

struct CarSpec {
    int car = -1;
    bool player = false;
    sb::Era era = sb::Era::unknown;
    uint32_t systems = 0;
    std::string code; // three-letter driver code
    bool human = false; // a human drives it (split screen: a second player; never `player`): never a rival fault
};

struct SessionSpec {
    Kind kind = Kind::other;
    int laps = 0;
    uint64_t seed = 0;
    Settings settings;
    std::vector<CarSpec> cars;
    // The player's first race with the addon (race or sprint of kIntroLaps or more): instead of his draw, the
    // catalogue's guided fault, at 20-30 % of the race, told as at the Engineer level; it waits at its last chance and
    // never ends. quick_button: he has a button for the quick fix, so the card says to use it.
    bool intro = false, quick_button = false;
    // Races in a row without a fault of the player's. In a race or sprint, with one or more his odds are x1.5, and from
    // two on there is one for sure (not at the Few frequency). 0 draws as always.
    int dry = 0;
};
inline constexpr int kIntroLaps = 3;

enum class Act { apply, remove, row_text, row_tone, status, message, retire, pit_hold, rival_notice, row_value };

// Action::tone values (the game layer maps them to hud::mfd::Tone).
enum Tone : int { tone_white = 0, tone_green = 1, tone_amber = 2, tone_red = 3 };

struct Action {
    Act act;
    int car = -1;
    std::string key;       // apply/remove: the layer
    EffectSpec effect{};   // apply: the field
    Row row = Row::status; // row_text/row_tone
    int value = 0;         // row_value: the engine moves the row there itself
    std::string text;      // status (<= 16, the STATUS row), message (engineer line: widget + radio), row_text
    int tone = 0;          // status/row_tone
    float seconds = 0;     // pit_hold (0 = clear the hold)
    std::vector<std::string> say; // message: the parts the engineer says, one or two (spoken_lines()); text: joined
    std::string title, right; // rival_notice: the screen's pill ("VER issue" and its pace loss; "ALO out", "MGU-K")
};

// One choice of the quick fix (quickfix.hpp): a value of a row, as the screen says it.
struct QuickOption {
    Row row = Row::status;
    int value = 0;
    std::string left, right; // "Brakes", "Default"; "Brakes", "Back to normal"
    bool used = false;       // tried already on this fault
    bool operator==(const QuickOption &) const = default;
};

// What the screen shows of the player's fault.
struct EngineView {
    bool fault = false;   // a fault is active (or at its last stage); false once fixed
    std::string name;     // the fault's name while active, and after the fix until the row goes back to normal
    int stage = 0;        // 1-based; 0 when there is none or it is fixed
    int stages = 0;
    int left = 0;         // ticks (laps, or sectors in qualifying) until the next stage; 0 at the last
    bool sectors = false; // qualifying: "left" counts sectors
    std::string message;  // the engineer's latest line about it
    bool safe = false;    // fixed and the engineer said the row can go back to normal
    Row row = Row::status;    // the fault's row, while it has a name
    std::string title, tag;   // its names on the screen's card and pill
    std::string line;         // the card's line: by the hint level while it fails, then what to do with the row
    bool last_chance = false; // active and at the stage before its last: the last moment to fix it
    bool warning = false;     // a sign: the fault is not there yet (fault false, stage 0); left: until it comes
    bool holding = false;     // ... and its row is on the fix, so it will not
    bool avoided = false;     // safe, and the fault never came
    bool intro = false;       // the first race's guided fault
    bool practice = false;    // asked for in free practice
    bool no_fix = false;  // at its last stage without a retirement: past saving, the rows do nothing (P2)
};

// The engineer's line once a fault is past saving: with its last stage's line, on ASK, and on a change of its row.
inline constexpr const char *kNoFix = "Too late to fix it, we have to live with it.";

struct Debrief {
    struct Item {
        std::string fault; // the fault's name
        int laps_to_fix;   // -1 if never fixed
        int wrong;         // wrong changes on its row
        bool asked;
        bool retired;
        int cost_laps_after_safe;
        bool in_box = false; // fixed by the box reset (a pit_reset fault served in the pits), not by a row change
        bool avoided = false; // it never came: its fix was on during its sign
        std::string title;   // the fault's name on the screen
        Row row = Row::status;
    };
    std::vector<Item> items; // the faults that started, in order
    int score = 100;
    int unrelated_touches = 0;
    bool intro = false; // the first race's: its score moves nobody's trust
};

// The draw, for tools and tests: what was planned for a car.
struct Planned {
    int car;
    std::string fault;      // id
    int start;              // planned start tick
    int first_stage;        // 0-based stage it starts at (> 0 when the session is too short for all of them)
    std::vector<int> after; // scaled stage lengths, after[0] == 0
    bool retires = false;   // a rival's fault that will retire the car at its last stage (Ruling 9)
};

// Everything the engineer can say, part by part, once each: the lines a voice needs.
std::vector<std::string> spoken_lines(const Data &d);

// The rivals' notices and pace loss (also for tools and tests). code: CarSpec.code, "CAR<n>" when it is empty.
std::string rival_issue_text(const std::string &code, float pace);        // "ISSUE · VER · -0.8 S/LAP"
std::string rival_retired_text(const std::string &code, const Fault &f);  // "RETIRED · ALO · MGU-K"
// The system part: the most specific system the fault needs (ers -> "MGU-K", active_aero -> "AERO", <= 10
// characters), or the first 10 characters of its name when it needs none.
float rival_scale(float pace); // engine.power_scale: 1 - 0.1 x pace, within 0.80-0.99

// The engine copies what it needs from Data: Data does not have to outlive it.
class Engine {
public:
    Engine(const Data &data, const SessionSpec &spec);
    ~Engine();
    Engine(const Engine &) = delete;
    Engine &operator=(const Engine &) = delete;

    std::vector<Action> progress(int car, int lap, int sector);
    std::vector<Action> row(Row r, int value);
    std::vector<Action> pit_served(int car);
    std::vector<Action> ask();
    std::vector<Action> finish();

    // Kind::practice only. Starts a fault now, taking the place of the one that is on: `id` is a catalogue id (entries
    // of the same name in other eras count as it), empty for any the car can have. False, and nothing done: the car
    // cannot have it. It gets worse every lap, is safe as soon as it is fixed, and never holds the car in the box, scores
    // or ends anything. practice_over: it was fixed and put back to NORMAL, or it is past saving. practice_stop takes
    // everything of it off the car.
    bool practice(const std::string &id, std::vector<Action> &out);
    bool practice_over() const;
    std::vector<Action> practice_stop();

    const Debrief &debrief() const;
    EngineView view() const;
    // The quick fix's options now; empty: its button does nothing. For a fault, at the Hint and Blind levels, three in an
    // order drawn once per fault: the fix, another value of its row (one stage worse, as on the MFD) and one of another
    // row that none of the car's faults uses (an unrelated touch); at Engineer only the fix. Once the row is safe to go
    // back: that. A fault that is on comes before a sign, as in view(). Its draws have a stream
    // of their own (kQuickStream): they never change which faults come.
    std::vector<QuickOption> quick_options() const;
    const std::vector<Planned> &planned() const;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace sw
