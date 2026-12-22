#include "trust.hpp"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <cstdint>
#include <system_error>

#include "swofty/json.hpp"

namespace sw {

namespace json = swofty::json;

namespace {

int clamp_trust(int t) { return std::clamp(t, 0, 100); }

// the file's object; an empty one when the text is missing, broken or not an object
json::Value file_object(std::string_view text)
{
    if (text.empty()) return json::Value::object();
    json::Error err;
    json::Value v = json::parse(text, &err);
    if (!err.ok() || !v.if_object()) return json::Value::object();
    return v;
}

// ---- copied from Silly Season 1.1.51 (silly-season/native/src/plugin.cpp) -------------------------------------
// tracker_who: lines 723-748; pick_slot: lines 750-812 (the "<mode>:<slot>" renaming included). SWITCHBOARD keeps
// what the trust key needs. The provisional market (SS lines 816-873: market_id with fresh, market_id_now) is
// CareerTrack below. SS's provisional_id() check is kept in the renaming loop (the index never names a career
// "...:new", so it changes nothing, as in SS).

bool provisional_id(std::string_view id) { return id.find(":new") != std::string_view::npos; } // SS line 334

// the driver and team a tracker key names (the game's raw ids, stat << 16), as the index's driver_raw and team_raw
struct TrackerWho {
    bool ok = false, my_team = false;
    int64_t driver = -1, team = -1;
};

TrackerWho tracker_who(const std::string &key)
{
    TrackerWho w;
    auto hex = [](std::string_view s, int64_t &out) {
        uint32_t v = 0;
        auto r = std::from_chars(s.data(), s.data() + s.size(), v, 16);
        if (r.ec != std::errc() || r.ptr != s.data() + s.size() || s.size() != 8) return false;
        out = static_cast<int64_t>(v >> 16);
        return true;
    };
    std::string_view k(key);
    if (k.rfind("dc-", 0) == 0) {
        w.ok = hex(k.substr(3), w.driver);
    } else if (k.rfind("mt-", 0) == 0 && k.size() == 3 + 8 + 1 + 8 && k[11] == '-') {
        w.my_team = true;
        w.ok = hex(k.substr(3, 8), w.team) && hex(k.substr(12), w.driver);
    }
    return w;
}

// the save slot a tracker key's career is in: same profile, same driver (and team in My Team), present and listed,
// not another data group's, not in `skip`; of several, the one played last (Continue loads the last career played).
// `all` gets every slot of the driver (before the data group and skip tests), as SS's.
std::string pick_slot(const json::Value &index, const std::string &key, const std::string &group,
                      const std::set<std::string> *skip = nullptr, std::set<std::string> *all = nullptr)
{
    TrackerWho who = tracker_who(key);
    const json::Array *list = index["careers"].if_array();
    if (!who.ok || !list) return {};
    std::string profile, slot_of, id;
    for (const json::Value &e : *list)
        if (e["career"].as_string() == key) profile = std::string(e["profile"].as_string());
    const std::string kind = who.my_team ? "my_team" : "driver_career";
    int64_t newest = -1;
    for (const json::Value &e : *list) {
        std::string slot(e["slot"].as_string());
        if (slot.empty() || e["status"].as_string() != "present" || e["mode"].as_string() != kind || e["hidden"].as_bool())
            continue;
        if (!profile.empty() && e["profile"].as_string() != profile) continue;
        if (e["driver_raw"].as_int(-2) != who.driver || (who.my_team && e["team_raw"].as_int(-2) != who.team)) continue;
        if (all) all->insert(slot);
        std::string_view content = e["content"].as_string();
        if (!content.empty() && content != group) continue;
        if (skip && skip->count(slot)) continue;
        int64_t played = e["last_played"].as_int(0);
        if (played > newest) {
            newest = played;
            slot_of = slot;
            id = std::string(e["career"].as_string());
        }
    }
    if (slot_of.empty()) return {};
    // a slot the core has only listed is named "<mode>:<slot>"; once loaded from the save list it is
    // "<the data group's save container, else <group>.<mode>>:<slot>", the name the trust must use. Another career
    // of this data group loaded from its slot gives that name; else the core's default.
    if (id == kind + ":" + slot_of) {
        std::string prefix = group + "." + kind;
        for (const json::Value &e : *list) {
            std::string eid(e["career"].as_string()), slot(e["slot"].as_string());
            if (e["content"].as_string() != group || e["mode"].as_string() != kind || slot.empty() ||
                eid == kind + ":" + slot || provisional_id(eid) || tracker_key(eid) || eid.size() <= slot.size() + 1 ||
                eid.compare(eid.size() - slot.size() - 1, std::string::npos, ":" + slot) != 0)
                continue;
            prefix = eid.substr(0, eid.size() - slot.size() - 1);
            break;
        }
        id = prefix + ":" + slot_of;
    }
    return id;
}

} // namespace

int next_trust(int trust, int score) { return clamp_trust(clamp_trust(trust) + (score - 60) / 5); }

int trust_of(std::string_view file_text, std::string_view key)
{
    if (key.empty()) return kTrustStart;
    const json::Value v = file_object(file_text);
    const json::Value *t = v.find(key);
    if (!t || !t->is_number()) return kTrustStart;
    const double d = t->as_double(kTrustStart);
    if (!std::isfinite(d)) return kTrustStart;
    return clamp_trust((int)std::lround(std::clamp(d, 0.0, 100.0)));
}

std::string with_trust(std::string_view file_text, std::string_view key, int trust)
{
    json::Value v = file_object(file_text);
    v[key] = clamp_trust(trust);
    return json::dump(v, 2);
}

TrustStep trust_step(std::string_view file_text, std::string_view key, int score, int faults)
{
    TrustStep st;
    st.old_trust = trust_of(file_text, key);
    if (faults <= 0) {
        st.new_trust = st.old_trust;
        st.line = "trust " + std::string(key) + " " + std::to_string(st.old_trust) + " unchanged score " +
                  std::to_string(score) + " faults 0";
        return st;
    }
    st.new_trust = next_trust(st.old_trust, score);
    st.text = with_trust(file_text, key, st.new_trust);
    st.write = true;
    st.line = trust_line(key, st.old_trust, st.new_trust, score);
    return st;
}

bool trust_file_broken(std::string_view file_text)
{
    if (file_text.empty()) return false;
    json::Error err;
    const json::Value v = json::parse(file_text, &err);
    return !err.ok() || !v.if_object();
}

std::string trust_line(std::string_view key, int old_trust, int new_trust, int score)
{
    return "trust " + std::string(key) + " " + std::to_string(old_trust) + " -> " + std::to_string(new_trust) +
           " score " + std::to_string(score);
}

bool tracker_key(std::string_view id) { return id.rfind("dc-", 0) == 0 || id.rfind("mt-", 0) == 0; } // SS line 698

CareerKey career_key(std::string_view raw, std::string_view index_json, std::string_view group)
{
    CareerKey k;
    k.key = std::string(raw);
    if (raw.empty() || !tracker_key(raw)) return k;
    k.from = "tracker";
    if (index_json.empty()) return k;
    json::Error err;
    const json::Value index = json::parse(index_json, &err);
    if (!err.ok()) return k;
    std::string slot = pick_slot(index, k.key, std::string(group));
    if (slot.empty()) return k;
    k.key = std::move(slot);
    k.from = "slot";
    return k;
}

// ---- the career created this launch (SS's provisional market) ----------------------------------------------------

void track_reset(CareerTrack &t) { t = CareerTrack{}; }

// SS market_id(raw, group, fresh = true), lines 822-840
std::string track_created(CareerTrack &t, std::string_view raw, std::string_view index_json, std::string_view group)
{
    track_reset(t);
    t.group = std::string(group);
    t.key = std::string(raw);
    if (!tracker_key(raw)) return t.key;
    json::Error err;
    const json::Value index = index_json.empty() ? json::Value() : json::parse(index_json, &err);
    if (!err.ok() || !index["careers"].is_array()) return t.key; // SS: "the index can't be read"
    t.raw = std::string(raw);
    pick_slot(index, t.raw, t.group, nullptr, &t.before);
    t.waiting = true;
    t.key = t.raw + ":new";
    return t.key;
}

// SS market_id(raw, group, fresh = false), lines 818-850: a career created, then loaded, keeps the id it started with
bool track_loaded(CareerTrack &t, std::string_view raw, std::string_view index_json, std::string_view group)
{
    if (!t.raw.empty() && raw == t.raw) return true;
    track_reset(t);
    t.group = std::string(group);
    const CareerKey k = career_key(raw, index_json, group);
    t.key = k.key;
    if (tracker_key(raw)) {
        t.raw = std::string(raw); // SS g_slot_raw
        if (std::string_view(k.from) == "slot") t.slot = k.key; // SS g_slot_id
    }
    return false;
}

// SS market_id_now, lines 854-873 (with follow_career_id's "an empty id changes nothing", lines 431-433)
std::string track_now(const CareerTrack &t, std::string_view now, std::string_view index_json)
{
    if (now.empty()) return t.key;
    if (t.raw.empty() || now != t.raw) return std::string(now);
    if (!t.slot.empty()) return t.slot;
    if (t.waiting && !index_json.empty()) {
        json::Error err;
        const json::Value index = json::parse(index_json, &err);
        if (err.ok()) {
            std::string slot = pick_slot(index, t.raw, t.group, &t.before);
            if (!slot.empty()) return slot;
        }
        return t.key; // not saved yet: it stays where it is
    }
    return t.waiting ? t.key : std::string(now);
}

void track_commit(CareerTrack &t, const std::string &key)
{
    if (key.empty()) return;
    if (t.waiting && key != t.key && key != t.raw) {
        t.waiting = false; // the created career found its own id (SS lines 866-868)
        t.slot = key;
    }
    t.key = key;
}

TrustMove move_trust(std::string_view file_text, std::string_view from, std::string_view to)
{
    TrustMove m;
    json::Value v = file_object(file_text);
    const json::Value *f = v.find(from);
    if (!f || !f->is_number()) return m;
    m.trust = trust_of(file_text, from);
    if (provisional_id(from)) v.erase(from);
    v[to] = m.trust;
    m.text = json::dump(v, 2);
    m.moved = true;
    return m;
}

bool provisional_trust_key(std::string_view key) { return provisional_id(key); }

TrustMove forget_trust(std::string_view file_text, std::string_view key)
{
    TrustMove m;
    json::Value v = file_object(file_text);
    if (!v.find(key)) return m;
    v.erase(key);
    m.text = json::dump(v, 2);
    m.moved = true;
    return m;
}

FileIs trust_file_is(Io read, Io size)
{
    if (read == Io::ok) return FileIs::there;
    if (size == Io::invalid) return FileIs::absent;
    return FileIs::unreadable;
}

} // namespace sw
