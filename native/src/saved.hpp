// What SWITCHBOARD remembers between sessions, besides the careers' trust: state.json in the addon's storage. Pure C++.
// A file that is missing, broken or from another version reads as the defaults, field by field.
#pragma once
#include <string>
#include <string_view>

#include "engine.hpp"

namespace sw {

inline constexpr const char *kStateFile = "state.json";

struct Saved {
    bool intro_done = false; // the first race's guided fault has been seen
    int dry = 0;             // races in a row without a fault of the player's
    int wheel = -1;          // the wheel's button for the quick fix, 0-31 (DirectInput's numbers); -1: none
    bool operator==(const Saved &) const = default;
};

// A run of the engine that ended, however it did.
struct SessionResult {
    Kind kind = Kind::other;
    bool finished = false;  // the player got to the last lap
    bool intro_run = false; // it was the first race's
    int faults = 0;         // the player's faults that came
};
// What a run changes: the first race is done once its fault came; a race or sprint with a fault starts the count of
// empty ones again, and one without it adds one if it got to the end.
void next_saved(Saved &s, const SessionResult &r);

Saved parse_saved(std::string_view json);
std::string saved_text(const Saved &s);

} // namespace sw
