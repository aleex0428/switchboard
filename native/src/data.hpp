// SWITCHBOARD's data: eras (systems, reliability, MFD row texts) and faults, read from data/eras.json and
// data/faults/*.json. Pure C++ (no Swofty SDK but the header-only swofty/json.hpp), so it runs in the host tests.
//
// File format (each file is one JSON object; any key starting with '_' is a comment and is skipped):
//   { "eras": [ EraData... ], "faults": [ Fault... ], "team_systems": { "YYYY/<team>": ["kers", ...] } }
// EraData: { "era": "hybrid_2014", "systems": ["engine", ...], "reliability": 1.1,
//            "rows": { "status": [...], "strat": [...], ..., "ask": [...] } }
//   Every row is there, with exactly as many texts as the manifest gives that row (row_values); each text is 1-16
//   characters, "N/A" for a row with no meaning in that era. Index 0 of every row is its NORMAL value (the one the
//   player goes back to when the engineer says it is safe), so the STRAT texts start at the race default.
// Fault: { "id", "name" (<=16), "title" (<=18), "tag" (<=10), "hint_short" (<=34), "row", "eras": [...], "needs": [...], "weight", "rival_pace" (s/lap an AI car loses),
//          "stages": [ { "after", "effects": [Effect...], "retire", "message", "short" (<=34) } ], "fix_value" (index in the row,
//          1..row_values-1, not "N/A" in any of its eras), "fix_cost": [Effect...], "safe_after" (laps),
//          "warning": { "after", "message", "short" },
//          "sequel": [Effect...], "pit_reset", "dsq_if_ignored", "intro", "hints": [engineer, hint, blind],
//          "fixed_msg", "safe_msg" }
//   warning is optional too.
//   title, tag, hint_short and short are what the screen shows (the card's name, the pill's, the clue, each stage); the
//   name is the MFD's STATUS text. The messages, hints, fixed_msg and safe_msg are said on the radio (<= 60, words only:
//   no figures, symbols or MFD capitals); a changed one needs its audio made again (tools/voz_sb.py).
//   needs, fix_cost, sequel, pit_reset, dsq_if_ignored, intro and a stage's retire/message/effects are optional.
//   A stage's "after" is the laps the previous stage lasts before this one begins (0 for the first stage, >= 1 for
//   the others; the engine scales them to the session). A stage's effects are the car's whole state at that stage
//   (the engine takes the previous stage's layer off). Only the last stage has "retire": true, and it must.
// Effect: { "field": one of allowed_fields(), "op": "s" (set) or "x" (scale), "value": number }
// Anything wrong in an era, a fault or a team entry gives an error naming it, and that item is left out; the rest
// loads. A file that is not valid JSON gives an error and the whole Data comes back empty. load never throws.
#pragma once
#include <array>
#include <cstdint>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

#include "era.hpp"

namespace sw {

enum class Row { status, strat, brake, energy, ecu, cooling, aero, ask };
inline constexpr int row_count = 8;

// Systems a car (or an era) has, as a mask.
enum class Sys : uint32_t {
    engine = 1u << 0,
    brakes = 1u << 1,
    hydraulics = 1u << 2,
    fuel = 1u << 3,
    sensors = 1u << 4,
    kers = 1u << 5,
    ers = 1u << 6,
    mguh = 1u << 7,
    bbw = 1u << 8,
    drs = 1u << 9,
    front_flap = 1u << 10,
    fduct = 1u << 11,
    active_aero = 1u << 12,
    refuel = 1u << 13,
    flow_sensor = 1u << 14,
};
inline constexpr uint32_t bit(Sys s) { return static_cast<uint32_t>(s); }

struct EffectSpec {
    std::string field;
    char op = 's'; // 's' set, 'x' scale
    float value = 0;
};

struct Stage {
    int after = 0;
    std::vector<EffectSpec> effects;
    bool retire = false;
    std::string message;
    std::string brief; // the card's line at this stage (JSON "short")
};

// A sign some laps before a fault that grows slowly: the fix put on during it, and kept, avoids the fault.
struct Warning {
    int after = 2;       // laps before the fault (scaled like the stages, at least 1)
    std::string message; // the engineer's line
    std::string brief;   // the card's (JSON "short", <= 34)
};

struct Fault {
    std::string id, name;
    std::string title, tag;   // the card's name ("BBW fault") and the pill's ("BBW")
    std::string hint_short;   // the card's line when the fault starts, at the Hint level
    Row row = Row::status;
    std::vector<sb::Era> eras;
    uint32_t needs = 0;
    std::vector<Stage> stages;
    std::optional<Warning> warning;
    int fix_value = 0;
    std::vector<EffectSpec> fix_cost;
    int safe_after = 0;
    std::vector<EffectSpec> sequel;
    bool pit_reset = false;
    bool dsq_if_ignored = false;
    bool intro = false;       // the first race's guided fault (one of the catalogue, for every car)
    std::string hint[3]; // [0] engineer (the exact procedure), [1] hint (symptom + clue), [2] blind (the system)
    std::string fixed_msg, safe_msg;
    float weight = 1;
    float rival_pace = 0;
};

struct EraData {
    sb::Era era = sb::Era::unknown;
    uint32_t systems = 0;
    float reliability = 1;
    std::array<std::vector<std::string>, 8> rows;
};

struct Data {
    std::vector<EraData> eras;
    std::vector<Fault> faults;
    std::map<std::string, uint32_t> team_systems; // "YYYY/<team>" -> systems the ERS data does not tell
};

Data load(const std::vector<std::string_view> &json_files, std::vector<std::string> &errors);
const std::set<std::string> &allowed_fields();

// Helpers shared with the engine and the tools.
int row_values(Row r);              // how many values the manifest gives the row (strat 8, status/ask 1, others 4)
const char *row_name(Row r);        // "status", "strat", ... (the JSON names)
const char *row_label(Row r);       // "Strategy", "Brakes", "Energy", "ECU", "Cooling", "Aero" (the screen's names)
// An MFD value text as the screen shows it: "HARVEST ONLY" -> "Harvest only", "DRS RESET" -> "DRS reset".
std::string value_label(std::string_view mfd_text);
bool row_from_name(std::string_view name, Row &out);
const char *sys_name(Sys s);        // "engine", "brakes", ...
uint32_t sys_from_name(std::string_view name); // 0 if unknown
const EraData *find_era(const Data &d, sb::Era e);

} // namespace sw
