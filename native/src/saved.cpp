#include "saved.hpp"

#include <algorithm>

#include "swofty/json.hpp"

namespace sw {

namespace json = swofty::json;

Saved parse_saved(std::string_view text)
{
    Saved s;
    json::Error err;
    const json::Value v = json::parse(text, &err);
    if (!err.ok() || !v.is_object()) return s;
    if (v["intro_done"].is_bool()) s.intro_done = v["intro_done"].as_bool();
    if (v["dry"].is_int()) s.dry = int(std::clamp<int64_t>(v["dry"].as_int(), 0, 99));
    if (v["wheel"].is_int() && v["wheel"].as_int() >= 0 && v["wheel"].as_int() < 32) s.wheel = int(v["wheel"].as_int());
    return s;
}

void next_saved(Saved &s, const SessionResult &r)
{
    if (r.intro_run && r.faults > 0) s.intro_done = true;
    if (r.kind != Kind::race && r.kind != Kind::sprint) return;
    if (r.faults > 0) s.dry = 0;
    else if (r.finished) s.dry = std::min(99, s.dry + 1);
}

std::string saved_text(const Saved &s)
{
    return "{\n  \"intro_done\": " + std::string(s.intro_done ? "true" : "false") + ",\n  \"dry\": " + std::to_string(s.dry) +
           ",\n  \"wheel\": " + std::to_string(s.wheel) + "\n}\n";
}

} // namespace sw
