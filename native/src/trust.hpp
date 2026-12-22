// SWITCHBOARD's team trust (career mode, Task 9). Pure C++ (no Swofty SDK): plugin.cpp reads the career's ids and the
// core's career index, and reads/writes the file with storage::; the host tests check everything here.
//
// The trust of a career is 0-100 and starts at 50. After a session of a career that produced a debrief (race, sprint
// or qualifying the engine ran in; not a restart, never practice) and in which the player had at least one fault
// (Ruling 11; a faultless session leaves it and writes nothing) it becomes next_trust(trust, score). The
// Engine gets it in Settings.trust (-1 outside career mode): >= 70 fewer faults (x0.8) and hints one level clearer,
// <= 30 more faults (x1.25) and hints one level poorer (engine.cpp: frequency_scale and hint_level).
//
// The file: storage "trust.json" (the addon's own folder), { "<career key>": <trust>, ... }. A missing or broken file,
// or a career not in it, reads as 50; a broken file is started again from {} at the next write; a file that is there
// but cannot be read is never written over (trust_file_is).
#pragma once
#include <set>
#include <string>
#include <string_view>

namespace sw {

inline constexpr const char *kTrustFile = "trust.json";
inline constexpr int kTrustStart = 50;

// trust + (score - 60) / 5, within 0-100. The division is C++'s, which truncates toward zero: scores 56-64 move
// nothing, 55-51 take 1, 65-69 give 1; 100 gives +8, 0 takes 12.
int next_trust(int trust, int score);

// The career's trust in the file's text: kTrustStart when the text is empty, not JSON, not an object, or has no number
// under the key; a number is rounded and kept within 0-100.
int trust_of(std::string_view file_text, std::string_view key);

// The file's text with the career's trust set (the other careers kept; a broken or non-object text starts from {}).
std::string with_trust(std::string_view file_text, std::string_view key, int trust);

// The text is there but is not a JSON object (plugin.cpp keeps a copy before the next write starts it again).
bool trust_file_broken(std::string_view file_text);

// The stable log line (without "[switchboard] "): "trust <key> <old> -> <new> score <s>".
std::string trust_line(std::string_view key, int old_trust, int new_trust, int score);

// What the end of a session does to the file (Ruling 11): a session where the player had no fault (Debrief.items
// empty) leaves the trust as it is and writes nothing; one with a fault moves it by next_trust.
struct TrustStep {
    bool write = false;   // text is the file to write
    int old_trust = kTrustStart, new_trust = kTrustStart;
    std::string text;     // the new file (empty when nothing is written)
    std::string line;     // the log line: trust_line(...), or "trust <key> <old> unchanged score <s> faults 0"
};
TrustStep trust_step(std::string_view file_text, std::string_view key, int score, int faults);

// ---- the career key (copied from Silly Season 1.1.51, silly-season/native/src/plugin.cpp lines 679-812) ----------
// A career loaded with Continue (no save slot picked before the load) is named by the core with the career tracker's
// key for the whole session: "dc-<driver>" or "mt-<team>-<driver>" (8 hex digits each, the game's raw ids). Every
// career of that driver shares the key, and the same career loaded from the save list is named by its slot
// ("f1_career_2025.driver_career:748422188a9baea0"). So the trust is kept under the save slot's id, found in the core's
// career index: the slot of that driver (and team in My Team) in the same profile, present, not hidden, of the
// career's data group, played last.
// A career created in this launch has no slot until its first save: SS's provisional market (lines 816-873) and its
// follow_career_id (lines 427-440) are copied as CareerTrack, so its trust is kept under "<tracker>:new" until the
// core's id or the index names its own slot, then moves there (never under the same driver's other career). The
// plugin follows the id at every career save, at career.unloaded (before the track goes) and at each session start.

bool tracker_key(std::string_view id); // "dc-..." or "mt-..."
bool provisional_trust_key(std::string_view key); // "...:new": a created career's key before its slot is known

struct CareerKey {
    std::string key;         // what the trust is stored under; empty when there is no career id
    const char *from = "id"; // "id" (the career's own id), "slot" (a tracker key mapped to its save slot),
                             // "tracker" (a tracker key the index could not map: kept under the key itself)
};

// raw: career::saves::current(), else the event context's career id (SS's career_id()); index_json: the core's raw
// career index (career::detail::live_saves()->index, "" when unreadable); group: the career's data group
// (CareerView::data_group).
CareerKey career_key(std::string_view raw, std::string_view index_json, std::string_view group);

// The loaded career (SS's g_state.career and g_slot_raw / g_slot_id / g_slot_waiting / g_slots_before, lines 700-711).
struct CareerTrack {
    std::string key;              // the key its trust is kept under now ("": no career loaded)
    std::string group;            // its data group
    std::string raw;              // the tracker key the core names it by ("": not named by one)
    std::string slot;             // the save slot's key that tracker key maps to, once known
    bool waiting = false;         // a career created this launch: its slot is looked for at each follow
    std::set<std::string> before; // ... the driver's save slots when it was created
};
void track_reset(CareerTrack &t); // career.unloaded (SS slot_reset), after the last follow
// career.created: a tracker key with a readable index starts the track and gives "<tracker>:new"; anything else is
// not tracked and gives raw (SS market_id with fresh, lines 816-840). t.key is set to it.
std::string track_created(CareerTrack &t, std::string_view raw, std::string_view index_json, std::string_view group);
// career.loaded: true (kept) when it is the career just created (SS line 820); else the track starts again for this
// career with its key from career_key() (a tracker key mapped to its slot is remembered, SS lines 841-850).
bool track_loaded(CareerTrack &t, std::string_view raw, std::string_view index_json, std::string_view group);
// The key the career's trust should be under now (SS market_id_now, lines 854-873): the id itself when it is not the
// tracker key; the slot once known; a created career's new slot when the index lists one not in `before`; else t.key.
// Changes nothing: the plugin moves the value, then track_commit (a failed move is tried again at the next follow).
std::string track_now(const CareerTrack &t, std::string_view now, std::string_view index_json);
void track_commit(CareerTrack &t, const std::string &key);

// The value under `from` copied to `to`; `from` removed when it is provisional ("...:new"; SS retires only those).
// moved: false (and empty text) when the file has no number under `from`.
struct TrustMove {
    bool moved = false;
    int trust = kTrustStart;
    std::string text;
};
TrustMove move_trust(std::string_view file_text, std::string_view from, std::string_view to);
// The file without `key` (career.created: a new career never inherits a "<tracker>:new" value left behind).
// moved: true (and the text) only when the key was there.
TrustMove forget_trust(std::string_view file_text, std::string_view key);

// What a storage read of trust.json found. The core reports a missing file and a failed read both as "invalid", so
// plugin.cpp also asks the size: only a file the size call says is missing (invalid) is absent (empty, written fresh);
// anything else that did not read is unreadable (nothing is written).
enum class Io { ok, late, unavailable, invalid }; // storage::Result
enum class FileIs { there, absent, unreadable };
FileIs trust_file_is(Io read, Io size);

} // namespace sw
