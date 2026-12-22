#include "era.hpp"

namespace sb {

namespace {
bool digits4(std::string_view s, size_t i)
{
    if (i + 4 > s.size()) return false;
    for (size_t k = 0; k < 4; ++k)
        if (s[i + k] < '0' || s[i + k] > '9') return false;
    return true;
}
int num4(std::string_view s, size_t i)
{
    return (s[i] - '0') * 1000 + (s[i + 1] - '0') * 100 + (s[i + 2] - '0') * 10 + (s[i + 3] - '0');
}
} // namespace

int year_from_id(std::string_view id)
{
    // The addon prefix is what comes before the first '/'; the key is the rest.
    const size_t slash = id.find('/');
    const std::string_view prefix = slash == std::string_view::npos ? std::string_view() : id.substr(0, slash);
    const std::string_view key = slash == std::string_view::npos ? id : id.substr(slash + 1);

    // First "-YYYY" or "_YYYY" in the prefix, 2000..2030, not part of a longer number.
    for (size_t i = 0; i + 5 <= prefix.size(); ++i) {
        if ((prefix[i] != '-' && prefix[i] != '_') || !digits4(prefix, i + 1)) continue;
        if (i + 5 < prefix.size() && prefix[i + 5] >= '0' && prefix[i + 5] <= '9') continue;
        const int y = num4(prefix, i + 1);
        if (y >= 2000 && y <= 2030) return y;
    }
    // Key "swNN_" (sw14_ -> 2014), only when the prefix gave no year.
    if (key.size() >= 5 && key[0] == 's' && key[1] == 'w' && key[2] >= '0' && key[2] <= '9' && key[3] >= '0' &&
        key[3] <= '9' && key[4] == '_') {
        const int y = 2000 + (key[2] - '0') * 10 + (key[3] - '0');
        if (y <= 2030) return y;
    }
    return 0;
}

namespace {
Era era_of_year(int year)
{
    if (year == 2008) return Era::v8_2008;
    if (year == 2009) return Era::kers_2009;
    if (year == 2010) return Era::v8_2010;
    if (year >= 2011 && year <= 2013) return Era::kers_drs_2011;
    if (year >= 2014 && year <= 2021) return Era::hybrid_2014;
    if (year >= 2022 && year <= 2024) return Era::ground_2022;
    if (year == 2025) return Era::hybrid_2025;
    if (year == 2026) return Era::active_2026;
    return Era::unknown;
}

// KERS of 2009-2013: some deploy power, no MGU-H, a small per-lap limit (60 kW and 400 kJ in the SWOFTY packs)
bool is_kers(const CarFacts &f)
{
    return f.ers_max_deploy > 0 && f.ers_max_deploy <= 100000 && !(f.mguh_efficiency > 0) && f.deploy_limit < 1.2e7f;
}
} // namespace

EraGuess detect_era(const CarFacts &f)
{
    const bool ers_known = f.ers_max_deploy >= 0;
    const bool has_ers = ers_known && f.ers_max_deploy > 0;
    const bool has_mguh = f.mguh_efficiency > 0;

    // the car's own vehicle id first, then the session's content id (a season pack names its year in both)
    if (const int year = year_from_id(f.vehicle_id))
        if (Era e = era_of_year(year); e != Era::unknown) return {e, year, has_ers, has_mguh, "id"};
    if (const int year = year_from_id(f.content_id))
        if (Era e = era_of_year(year); e != Era::unknown) return {e, year, has_ers, has_mguh, "content"};

    if (!ers_known) return {Era::unknown, 0, false, has_mguh, "none"};
    if (!has_ers) return {Era::v8_2008, 0, false, has_mguh, "ers"};
    if (has_mguh) return {Era::hybrid_2025, 0, true, true, "ers"};
    if (f.deploy_limit >= 1.2e7f) return {Era::active_2026, 0, true, false, "ers"};
    if (is_kers(f)) return {Era::kers_drs_2011, 0, true, false, "ers"};
    return {Era::unknown, 0, true, false, "none"};
}

Era grid_era(const std::vector<CarFacts> &grid)
{
    bool kers = false, without = false;
    for (const CarFacts &f : grid) {
        if (is_kers(f))
            kers = true;
        else if (f.ers_max_deploy <= 0) // no ERS block (-1) or none fitted (0)
            without = true;
        else
            return Era::unknown; // an MGU-H or 2026 car: not a 2009 grid
    }
    return kers && without ? Era::kers_2009 : Era::unknown;
}

const char *era_name(Era e)
{
    switch (e) {
    case Era::v8_2008: return "v8_2008";
    case Era::kers_2009: return "kers_2009";
    case Era::v8_2010: return "v8_2010";
    case Era::kers_drs_2011: return "kers_drs_2011";
    case Era::hybrid_2014: return "hybrid_2014";
    case Era::ground_2022: return "ground_2022";
    case Era::hybrid_2025: return "hybrid_2025";
    case Era::active_2026: return "active_2026";
    default: return "unknown";
    }
}

Era era_from_name(std::string_view name)
{
    for (Era e : {Era::v8_2008, Era::kers_2009, Era::v8_2010, Era::kers_drs_2011, Era::hybrid_2014, Era::ground_2022,
                  Era::hybrid_2025, Era::active_2026})
        if (name == era_name(e)) return e;
    return Era::unknown;
}

} // namespace sb
