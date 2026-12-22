// Era and car-systems detection. Pure C++ (no Swofty SDK), so it runs in the host tests.
#pragma once
#include <string>
#include <string_view>
#include <vector>

namespace sb {

enum class Era { unknown, v8_2008, kers_2009, v8_2010, kers_drs_2011, hybrid_2014, ground_2022, hybrid_2025, active_2026 };

// What the probe reads from each car.
struct CarFacts {
    std::string vehicle_id;     // car.parts.register; empty if it does not arrive
    float ers_max_deploy = -1;  // ers.max_deploy_power (W); -1 if it could not be read
    float mguh_efficiency = -1; // ers.harvest_efficiency_mguh
    float deploy_limit = -1;    // ers.deploy_limit (J per lap)
    std::string content_id;     // the session's content id (events::Context::content().id); empty if unknown
};

struct EraGuess {
    Era era;
    int year;
    bool has_kers_or_ers;
    bool has_mguh;
    const char *source; // "id" (vehicle id), "content" (the session's content id), "ers", "grid", "none"
};

int year_from_id(std::string_view vehicle_or_team_id); // 0 if there is no year
EraGuess detect_era(const CarFacts &f);
// The era the whole grid shows: kers_2009 when some cars have KERS (no MGU-H) and others none (2010: nobody had it,
// 2011-2013: everybody); unknown otherwise.
Era grid_era(const std::vector<CarFacts> &grid);
const char *era_name(Era e);
Era era_from_name(std::string_view name); // the reverse of era_name; Era::unknown for anything else

} // namespace sb
