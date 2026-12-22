// SWITCHBOARD: the game layer. Only launcher API (events, live, cars::live, mfd, sessions, radio, storage): no own
// hooks, no fixed addresses. The logic is in game.cpp (pure C++, tested on the PC with a fake GameIo); this file reads
// the game and wires the real SDK into a GameIo. The calls are the ones the phase-0 probe tested in game
// (switchboard-probe/native/src/probe_plugin.cpp).
//
// Task 4: data, cars, eras, the Engine, layers, MFD rows, pit hold, disqualification, radio text lines. Task 5: the
// steering-wheel widget, painted with the overlay inside the "switchboard" hud.slot (widget.hpp has what it shows).
// Task 7: the rivals' faults (in the engine; rival_failures and retirements reach it through Settings). Task 8: the
// debrief card (widget.hpp: debrief_model), always a popup (proven in game) and, when the widget was visible, also
// painted with the same LCD for 20 s of real time (steady clock: the session clock has stopped). There is no reliable "menu opened" signal
// in the SDK (flow.state names front-end states but also the results screens that follow the race; the `screen` and
// `state` events do not fire), so the 20 s timeout and the next session.start are the only ways it ends. Task 9: the
// team's trust in career mode (trust.hpp): read when the run starts (Settings.trust; -1 outside a career and in a
// room), moved by the debrief's score at the end of a session that produced one (never a restart) and in which the
// player had at least one fault (Ruling 11), in storage "trust.json" under the career's key (Silly Season 1.1.51's: a
// tracker key mapped to its save slot; a career created this launch is "<tracker>:new" until its first save).
#include <swofty/events.hpp>
#include <swofty/hud_slot.hpp>
#include <swofty/live.hpp>
#include <swofty/mfd.hpp>
#include <swofty/mixin.hpp>
#include <swofty/overlay.hpp>
#include <swofty/popup.hpp>
#include <swofty/storage.hpp>
#include <swofty/systems/career.hpp>
#include <swofty/systems/cars.hpp>
#include <swofty/systems/content.hpp>
#include <swofty/systems/race_control.hpp>
#include <swofty/systems/radio.hpp>
#include <swofty/systems/sessions.hpp>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <ctime>
#include <map>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

#include "data.hpp"
#include "engine.hpp"
#include "era.hpp"
#include "game.hpp"
#include "trust.hpp"
#include "widget.hpp"

#ifndef SB_VERSION
#define SB_VERSION "dev" // build.bat passes the manifest's version
#endif

using namespace swofty;
namespace mfd = swofty::hud::mfd;
namespace hs = swofty::hud_slot;
namespace ov = swofty::overlay;
namespace rd = swofty::radio;
namespace rc = swofty::race_control;
namespace pu = swofty::popup;

SWOFTY_SETTING(std::string_view, hints, "hint");        // engineer | hint | blind
SWOFTY_SETTING(std::string_view, frequency, "normal");  // few | normal | many
SWOFTY_SETTING(bool, rival_failures, true);
SWOFTY_SETTING(bool, retirements, false);

namespace {

constexpr const char *kAddonId = "alexs.switchboard";

// the manifest's MFD row ids, in sw::Row order
constexpr const char *kRowIds[sw::row_count] = {"sw_status", "sw_strat",   "sw_brake", "sw_energy",
                                                 "sw_ecu",    "sw_cooling", "sw_aero",  "sw_ask"};

bool row_from_id(std::string_view id, sw::Row &out)
{
    for (int i = 0; i < sw::row_count; ++i)
        if (id == kRowIds[i]) {
            out = sw::Row(i);
            return true;
        }
    return false;
}

const char *result_name(auto r)
{
    using R = decltype(r);
    return r == R::ok ? "ok" : r == R::late ? "late" : r == R::unavailable ? "unavailable" : "invalid";
}

const char *mfd_name(mfd::Result r)
{
    return r == mfd::Result::ok ? "ok" : r == mfd::Result::no_row ? "no_row" : r == mfd::Result::bad_value ? "bad_value" : "off";
}

mfd::Tone to_mfd(int tone)
{
    return tone == sw::tone_green ? mfd::Tone::green : tone == sw::tone_amber ? mfd::Tone::amber
           : tone == sw::tone_red ? mfd::Tone::red : mfd::Tone::white;
}

std::optional<cars::live::Car> car_at(int idx)
{
    if (idx < 0 || !cars::live::available())
        return std::nullopt;
    for (const cars::live::Car &c : cars::live::cars())
        if (int(c.index()) == idx)
            return c;
    return std::nullopt;
}

float field_or(const cars::live::Car &c, const char *path, float fallback)
{
    auto v = c.get(std::string_view(path));
    return v ? *v : fallback;
}

// The real game behind sw::GameIo. Layers are kept per (car, key): the engine's "remove" takes the whole key off.
struct RealIo : sw::GameIo {
    std::map<std::pair<int, std::string>, std::vector<cars::live::Layer>> layers;

    std::string layer_add(int car, const std::string &key, const sw::EffectSpec &e) override
    {
        if (!cars::live::available())
            return "unavailable";
        auto c = car_at(car);
        if (!c)
            return "invalid"; // the car is gone
        cars::live::Cars who = cars::live::Cars::car(*c);
        cars::live::Layer l = e.op == 'x' ? cars::live::Layer::scale(who, e.field, e.value)
                                          : cars::live::Layer::set(who, e.field, e.value);
        const char *r = result_name(l.result());
        if (l.ok())
            layers[{car, key}].push_back(std::move(l));
        return r;
    }
    int layer_drop(int car, const std::string &key) override
    {
        auto it = layers.find({car, key});
        if (it == layers.end())
            return 0;
        const int n = int(it->second.size());
        layers.erase(it); // each Layer's destructor takes it off the car
        return n;
    }
    std::string row_value(sw::Row r, int index) override { return mfd_name(mfd::set_value(kRowIds[int(r)], uint32_t(index))); }
    std::string row_text(sw::Row r, const std::string &text) override
    {
        std::string t = text.size() > 16 ? text.substr(0, 16) : text;
        return mfd_name(mfd::set_text(kRowIds[int(r)], t));
    }
    std::string row_tone(sw::Row r, int tone) override { return mfd_name(mfd::set_tone(kRowIds[int(r)], to_mfd(tone))); }
    // The sessions calls have their own op table and use only the car's index: a Car built from the index, not
    // car_at(), so pit hold and retirement keep working in reduced mode (cars::live unavailable). FakeIo cannot show
    // this: Task 11 checks it in game.
    std::string pit_hold_set(int car, float seconds) override
    {
        if (car < 0)
            return "invalid";
        return result_name(sessions::set_pit_hold(cars::live::Car(uint32_t(car)), seconds));
    }
    std::optional<uint32_t> pit_serves(int car) override
    {
        if (car < 0)
            return std::nullopt;
        auto h = sessions::pit_hold(cars::live::Car(uint32_t(car)));
        return h ? std::optional<uint32_t>(h->serves) : std::nullopt;
    }
    std::string disqualify(int car) override
    {
        if (car < 0)
            return "invalid";
        return result_name(sessions::disqualify(cars::live::Car(uint32_t(car))));
    }
    std::string radio(int car, const std::string &text) override
    {
        if (!rd::available())
            return "unavailable";
        rd::Message m;
        m.text = text;
        m.vehicle = car >= 0 ? uint8_t(car) : rd::NO_CAR;
        m.role = rd::Role::engineer;
        m.category = rd::Category::other;
        return rd::name(rd::post(m).result);
    }
    void log(const std::string &line) override { swofty::log("[switchboard] %s", line.c_str()); }
};

// What the event contexts told about the session (car.built, lights, MFD rows); kept across session.start (the cars
// are built before it) and cleared on session.unload.
struct Seen {
    std::map<int, std::string> vehicles, teams; // car index -> vehicle / team identity id
    std::set<int> humans;                       // car indexes a human drives (the participants' human flag)
    std::string content_id;
    std::optional<events::SessionView> session;
    std::string room; // the room's role; empty outside a room
    std::optional<events::CareerView> career; // the career the session is part of (career mode only)
};

struct State {
    std::recursive_mutex m; // events and on_frame: the game calls can fire events back
    RealIo io;
    sw::Data data;
    bool data_ok = false;
    sw::Game game{io};
    Seen seen;
    bool in_session = false, paused = false;
    double clock = 0;
    int64_t start_time = 0;
    bool wait_logged = false;
    std::vector<int> cars; // the cars the run follows
    std::string trust_key;     // Task 9: the career's key this session (empty: not career mode, or in a room)
    bool trust_done = false;   // the session's score has moved the trust (once per session)
    sw::CareerTrack track;     // the career created this launch (career.created .. career.unloaded)
};

State &st()
{
    static State s;
    return s;
}

// ---- the widget ----

constexpr bool same_text(const char *a, const char *b)
{
    while (*a && *a == *b)
        ++a, ++b;
    return *a == *b;
}
static_assert(same_text(sw::kSlotAnchor, "left"), "kSlot's anchor must match widget.hpp's kSlotAnchor");
// the widget's slot: the same id, name, rect and anchor as hud/slots.json (plugin_test checks the file)
constexpr hs::Slot kSlot{sw::kSlotId,     sw::kSlotName,    sw::kSlotRect[0], sw::kSlotRect[1],
                         sw::kSlotRect[2], sw::kSlotRect[3], hs::Anchor::left};

// What the widget draws: the flow thread copies the Game's model in (publish), the paint callback (render thread)
// copies it out. The slot fields are the paint callback's own.
struct Hud {
    std::mutex m;
    sw::WidgetModel model;
    // the debrief card: set at session.end, painted for sw::kDebriefSeconds of real time from card_t0 (wall_now())
    sw::DebriefModel card;
    double card_t0 = 0;
    bool slot_visible = false; // the slot was visible at the latest paint (decides widget or popup at session end)
    bool slot_named = false, slot_logged = false;
    float lx = 0, ly = 0, ls = 0;
    int lvis = -1, lres = -1, llive = -1;
};
Hud hud;

// Real seconds on a steady clock (the session clock stops when the session ends).
double wall_now()
{
    static const auto t0 = std::chrono::steady_clock::now();
    return std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
}

void publish(State &s)
{
    sw::WidgetModel w = s.game.widget();
    std::lock_guard<std::mutex> lk(hud.m);
    hud.model = std::move(w);
}

uint32_t rgba(uint32_t rgb, float opacity, uint32_t alpha = 255)
{
    const float o = opacity < 0 ? 0 : opacity > 1 ? 1 : opacity;
    return (rgb << 8) | uint32_t(float(alpha) * o);
}

// The LCD's colours.
constexpr uint32_t kGlass = 0x050605, kBezel = 0x2a2d2a, kStrip = 0x0c120d, kLedOff = 0x1b1d1b;
constexpr uint32_t kInkGreen = 0x5cff8a, kInkAmber = 0xffb21e;

uint32_t led_rgb(sw::Led l)
{
    switch (l) {
    case sw::Led::green: return 0x22e05a;
    case sw::Led::amber: return 0xffa000;
    case sw::Led::red: return 0xff2a2a;
    case sw::Led::blue: return 0x2a7bff;
    default: return kLedOff;
    }
}

uint32_t ink_rgb(sw::Ink i) { return i == sw::Ink::amber ? kInkAmber : kInkGreen; }

// One line of 5x7 characters from column `col`, `d` pixels per dot: only the lit dots are drawn.
void draw_text(ov::Paint *p, float x, float y, float d, int col, std::string_view text, uint32_t color)
{
    const float dot = std::max(1.0f, d * 0.84f);
    int c = col;
    for (uint32_t cp : sw::codepoints(text)) {
        if (c >= sw::kCols)
            break;
        const uint8_t *g = sw::glyph(cp);
        if (!g)
            g = sw::glyph('?');
        const float cx = x + float(c) * 6 * d;
        for (int r = 0; r < 7; ++r)
            for (int b = 0; b < 5; ++b)
                if (g[r] & (0x10 >> b))
                    ov::rect(p, cx + float(b) * d, y + float(r) * d, dot, dot, color);
        ++c;
    }
}

// The LCD: `leds` (red ones blink when `blink`) and three text lines.
void draw_lcd(ov::Paint *p, const hs::Placement &at, const std::array<sw::Led, sw::kLeds> &leds, bool blink,
              const std::array<sw::LcdLine, 3> &lines, double t)
{
    const float o = at.opacity, x = at.x, y = at.y, w = at.w, h = at.h;
    const float pad = h * 0.07f;
    ov::rect_rounded(p, x, y, w, h, h * 0.10f, rgba(kGlass, o, 0xee));
    ov::rect_rounded_outline(p, x, y, w, h, h * 0.10f, std::max(1.0f, h * 0.015f), rgba(kBezel, o));
    // the LED row
    const float led_h = h * 0.15f, cell = (w - 2 * pad) / float(sw::kLeds);
    const float rad = std::min(cell * 0.30f, led_h * 0.5f), cy = y + pad + led_h * 0.5f;
    const bool blink_off = blink && std::fmod(t, 0.5) >= 0.3;
    for (int i = 0; i < sw::kLeds; ++i) {
        sw::Led l = leds[size_t(i)];
        if (l == sw::Led::red && blink_off)
            l = sw::Led::off;
        const float cx = x + pad + cell * (float(i) + 0.5f);
        if (ov::v2()) {
            if (l != sw::Led::off)
                ov::circle(p, cx, cy, rad * 1.45f, rgba(led_rgb(l), o, 0x40)); // the glow
            ov::circle(p, cx, cy, rad, rgba(led_rgb(l), o));
        } else {
            ov::rect(p, cx - rad, cy - rad, rad * 2, rad * 2, rgba(led_rgb(l), o));
        }
    }
    // three lines of dot-matrix text, sized so kCols columns and 3 lines fit
    const float ty = y + pad + led_h + h * 0.06f, th = y + h - pad - ty, tw = w - 2 * pad;
    const float d = std::max(0.5f, std::min(th / 23.0f, tw / float(6 * sw::kCols - 1)));
    const float tx = x + pad + (tw - float(6 * sw::kCols - 1) * d) * 0.5f;
    for (int i = 0; i < 3; ++i) {
        const float ly = ty + float(i) * 8 * d;
        ov::rect(p, tx - d, ly - d * 0.5f, float(6 * sw::kCols + 1) * d, 8 * d, rgba(kStrip, o)); // the segment strip
        const sw::LcdLine &l = lines[size_t(i)];
        draw_text(p, tx, ly, d, 0, l.left, rgba(ink_rgb(l.left_ink), o));
        if (!l.right.empty())
            draw_text(p, tx, ly, d, sw::kCols - sw::columns(l.right), l.right, rgba(ink_rgb(l.right_ink), o));
    }
}

void draw_lcd(ov::Paint *p, const hs::Placement &at, const sw::WidgetModel &m, double t)
{
    draw_lcd(p, at, m.leds, m.blink, sw::layout(m, sw::kCols, t), t);
}

// Logs the slot's placement and the get result once whenever one of them changes (not while the player drags it in
// the editor), as the probe does.
void log_slot(const hs::Placement &at, hs::Result r)
{
    if (at.editor_open)
        return;
    const int vis = at.visible ? 1 : 0, res = int(r), live = at.live ? 1 : 0;
    const bool changed = !hud.slot_logged || std::fabs(at.x - hud.lx) > 0.5f || std::fabs(at.y - hud.ly) > 0.5f ||
                         std::fabs(at.scale - hud.ls) > 0.005f || vis != hud.lvis || res != hud.lres || live != hud.llive;
    if (!changed)
        return;
    hud.slot_logged = true;
    hud.lx = at.x;
    hud.ly = at.y;
    hud.ls = at.scale;
    hud.lvis = vis;
    hud.lres = res;
    hud.llive = live;
    log("[switchboard] slot x %.0f y %.0f w %.0f h %.0f scale %.2f visible %d", double(at.x), double(at.y),
        double(at.w), double(at.h), double(at.scale), vis);
    log("[switchboard] slot get %s live %d",
        r == hs::Result::ok ? "ok" : r == hs::Result::no_slot ? "no_slot" : "unavailable", live);
}

void paint(SwoftyPaint *p, void *)
{
    if (!hud.slot_named) {
        // it needs the core's lang table, so it is tried again until it works
        hud.slot_named = hs::declare(kSlot) == hs::Result::ok;
        if (hud.slot_named)
            log("[switchboard] slot declare ok");
    }
    float fw = 0, fh = 0;
    ov::size(p, &fw, &fh);
    hs::Placement at;
    const hs::Result r = hs::get(kSlot, fw, fh, at);
    log_slot(at, r);
    const bool drawable = at.visible && at.w >= 4 && at.h >= 4;
    {
        std::lock_guard<std::mutex> lk(hud.m);
        hud.slot_visible = drawable;
    }
    if (!drawable)
        return;
    const double t = wall_now();
    if (at.editor_open) { // a preview while the player places it
        draw_lcd(p, at, sw::preview_model(), t);
        return;
    }
    sw::WidgetModel m;
    sw::DebriefModel card;
    double elapsed = 0;
    {
        std::lock_guard<std::mutex> lk(hud.m);
        if (hud.card.show) {
            elapsed = t - hud.card_t0;
            if (sw::debrief_live(elapsed))
                card = hud.card;
            else
                hud.card = sw::DebriefModel{}; // its 20 s are over
        }
        m = hud.model;
    }
    if (card.show) {
        draw_lcd(p, at, card.leds, false, card.pages[size_t(sw::debrief_page(card, elapsed))].lines, t);
        return;
    }
    if (m.visible)
        draw_lcd(p, at, m, t);
}

// ---- data ----

void load_data(State &s)
{
    if (!storage::available()) {
        swofty::log("[switchboard] data off (storage unavailable)");
        return;
    }
    std::vector<std::string> texts, names;
    std::string text;
    storage::Result r = storage::read(sw::kDataEras, text);
    if (r != storage::Result::ok) {
        swofty::log("[switchboard] data off (%s: %s)", sw::kDataEras, storage::name(r));
        return;
    }
    texts.push_back(std::move(text));
    names.push_back(sw::kDataEras);
    // team_systems: without it the data still works (every team gets its era's systems), so a read error is logged
    std::string teams;
    r = storage::read(sw::kDataTeams, teams);
    if (r == storage::Result::ok) {
        texts.push_back(std::move(teams));
        names.push_back(sw::kDataTeams);
    } else {
        swofty::log("[switchboard] data error %s: %s", sw::kDataTeams, storage::name(r));
    }
    std::string listing(16384, '\0');
    size_t len = 0;
    r = storage::list(sw::kDataFaults, listing.data(), listing.size(), &len);
    if (r != storage::Result::ok) {
        swofty::log("[switchboard] data off (%s: %s)", sw::kDataFaults, storage::name(r));
        return;
    }
    listing.resize(std::min(len, listing.size()));
    std::vector<std::string> files;
    size_t at = 0;
    while (at < listing.size()) {
        size_t nl = listing.find('\n', at);
        if (nl == std::string::npos)
            nl = listing.size();
        std::string n = listing.substr(at, nl - at);
        while (!n.empty() && (n.back() == '\r' || n.back() == '/'))
            n.pop_back();
        if (n.size() > 5 && n.compare(n.size() - 5, 5, ".json") == 0)
            files.push_back(n);
        at = nl + 1;
    }
    std::sort(files.begin(), files.end());
    for (const std::string &f : files) {
        std::string t;
        const std::string path = std::string(sw::kDataFaults) + "/" + f;
        storage::Result fr = storage::read(path, t);
        if (fr != storage::Result::ok) {
            swofty::log("[switchboard] data error %s: %s", path.c_str(), storage::name(fr));
            continue;
        }
        texts.push_back(std::move(t));
        names.push_back(path);
    }
    std::vector<std::string_view> views(texts.begin(), texts.end());
    std::vector<std::string> errors;
    s.data = sw::load(views, errors);
    for (const std::string &e : errors)
        swofty::log("[switchboard] data error %s", e.c_str());
    if (s.data.eras.empty() || s.data.faults.empty()) {
        swofty::log("[switchboard] data off (%s)", s.data.eras.empty() ? "no era loaded" : "no fault loaded");
        return;
    }
    s.data_ok = true;
    swofty::log("[switchboard] data ok eras %u faults %u teams %u files %u", unsigned(s.data.eras.size()),
                unsigned(s.data.faults.size()), unsigned(s.data.team_systems.size()), unsigned(texts.size()));
}

// ---- the event contexts ----

void read_context(const events::Context &ctx)
{
    State &s = st();
    for (const events::Entrant &p : ctx.participants()) {
        if (!p.vehicle.empty())
            s.seen.vehicles[int(p.car)] = std::string(p.vehicle.id());
        if (!p.team.empty())
            s.seen.teams[int(p.car)] = std::string(p.team.id());
        if (p.human)
            s.seen.humans.insert(int(p.car));
    }
    const std::string content = ctx.content().id;
    if (!content.empty())
        s.seen.content_id = content;
    if (const auto &sess = ctx.session())
        s.seen.session = *sess;
    const auto &room = ctx.room();
    s.seen.room = room ? (room->role.empty() ? "room" : room->role) : "";
    s.game.room_seen(s.seen.room); // a room that shows up only after the run started stops it
    if (const auto &c = ctx.career())
        s.seen.career = *c;
}

// ---- the team's trust (Task 9) ----

// The core's career index as its raw JSON ("" when the table is missing): Silly Season's raw_index()
// (silly-season/native/src/plugin.cpp lines 713-721), without the parse (sw::career_key parses it).
std::string career_index_text()
{
    const SwoftyCareerSaves *t = career::detail::live_saves();
    if (!t || !t->index)
        return {};
    return career::detail::grow([&](char *buf, size_t cap, size_t *len) { return t->index(buf, cap, len); });
}

sw::Io io_of(storage::Result r)
{
    return r == storage::Result::ok ? sw::Io::ok : r == storage::Result::late ? sw::Io::late
           : r == storage::Result::unavailable ? sw::Io::unavailable : sw::Io::invalid;
}
const char *file_is_name(sw::FileIs f)
{
    return f == sw::FileIs::there ? "there" : f == sw::FileIs::absent ? "absent" : "unreadable";
}

// trust.json: `text` gets it when it is there ("" otherwise). The core says "invalid" both for a missing file and a
// failed read, so a read that fails asks the size: only a missing file is absent.
sw::FileIs read_trust_file(std::string &text)
{
    text.clear();
    const storage::Result r = storage::read(sw::kTrustFile, text);
    uint64_t n = 0;
    const storage::Result z = r == storage::Result::ok ? r : storage::size(sw::kTrustFile, &n);
    const sw::FileIs f = sw::trust_file_is(io_of(r), io_of(z));
    if (f != sw::FileIs::there)
        text.clear();
    return f;
}

// The career's raw id (Silly Season's career_id(), plugin.cpp lines 679-685).
std::string raw_career_id(const std::optional<events::CareerView> &view)
{
    std::string raw = career::saves::current();
    if (raw.empty() && view)
        raw = view->id;
    return raw;
}

// The loaded career's trust follows its id (Silly Season's follow_career_id, plugin.cpp lines 427-440, called from
// save_state at every career.saving): a career created this launch moves from "<tracker>:new" to its own slot once
// the core or the index names it. Called at every career save, at career.unloaded (before the track goes) and at each
// session start. A failed move commits nothing, so the next follow tries again.
void follow_trust(State &s, const char *why)
{
    sw::CareerTrack &t = s.track;
    if (t.key.empty())
        return;
    std::string now = career::saves::current();
    if (now.empty())
        now = t.raw; // career.unloaded: the core may no longer name it
    const bool lookup = t.waiting && !t.raw.empty() && now == t.raw;
    const std::string to = sw::track_now(t, now, lookup ? career_index_text() : std::string());
    if (to.empty() || to == t.key)
        return;
    const std::string from = t.key;
    std::string text;
    if (read_trust_file(text) == sw::FileIs::unreadable) {
        swofty::log("[switchboard] trust move skip %s -> %s file unreadable (%s)", from.c_str(), to.c_str(), why);
        return;
    }
    const sw::TrustMove m = sw::move_trust(text, from, to);
    if (m.moved) {
        const storage::Result w = storage::write(sw::kTrustFile, m.text);
        swofty::log("[switchboard] trust move %s -> %s value %d result %s (%s)", from.c_str(), to.c_str(), m.trust,
                    storage::name(w), why);
        if (w != storage::Result::ok)
            return;
    } else {
        swofty::log("[switchboard] trust move none %s -> %s (%s)", from.c_str(), to.c_str(), why);
    }
    sw::track_commit(t, to);
    if (s.trust_key == from)
        s.trust_key = to; // a session in progress ends under the new key
}

// career.created: a new career never inherits a "<tracker>:new" value a career left behind (unloaded before its
// first save).
void forget_old_new(const std::string &key)
{
    if (!sw::provisional_trust_key(key))
        return;
    std::string text;
    if (read_trust_file(text) == sw::FileIs::unreadable) {
        swofty::log("[switchboard] trust forget skip %s file unreadable", key.c_str());
        return;
    }
    const sw::TrustMove m = sw::forget_trust(text, key);
    if (m.moved)
        swofty::log("[switchboard] trust forget %s result %s", key.c_str(),
                    storage::name(storage::write(sw::kTrustFile, m.text)));
}

// The career's trust for the run that starts now: -1 outside a career (no career in the event contexts) and in a room.
// Remembers the career's key for the session's end.
int career_trust(State &s, bool in_room)
{
    s.trust_key.clear();
    if (!s.seen.career || in_room) {
        swofty::log("[switchboard] career none (%s)", in_room ? "multiplayer" : "not career mode");
        return -1;
    }
    if (s.track.key.empty()) {
        // no career.created / career.loaded seen for it: start the track from the id now
        const std::string raw = raw_career_id(s.seen.career);
        sw::track_loaded(s.track, raw, sw::tracker_key(raw) ? career_index_text() : std::string(),
                         s.seen.career->data_group);
    }
    follow_trust(s, "session");
    const std::string &key = s.track.key;
    if (key.empty()) {
        swofty::log("[switchboard] career none (no career id)");
        return -1;
    }
    const char *from = !s.track.waiting ? (s.track.slot == key ? "slot" : sw::tracker_key(key) ? "tracker" : "id")
                                        : "new";
    std::string text;
    const sw::FileIs f = read_trust_file(text);
    const int t = sw::trust_of(text, key);
    s.trust_key = key;
    swofty::log("[switchboard] career key %s from %s trust %d file %s", key.c_str(), from, t, file_is_name(f));
    return t;
}

// The session produced a debrief: its score moves the career's trust (once per session), only when the player had a
// fault in it (Ruling 11: a faultless session writes nothing).
void apply_trust(State &s)
{
    const auto &db = s.game.debrief();
    if (!db || s.trust_key.empty() || s.trust_done)
        return;
    s.trust_done = true;
    std::string text;
    if (read_trust_file(text) == sw::FileIs::unreadable) {
        // never write over a file that is there (or may be) but could not be read: it holds the other careers
        swofty::log("[switchboard] trust skip key %s file unreadable", s.trust_key.c_str());
        return;
    }
    const sw::TrustStep step = sw::trust_step(text, s.trust_key, db->score, int(db->items.size()));
    if (!step.write) {
        swofty::log("[switchboard] %s", step.line.c_str());
        return;
    }
    if (sw::trust_file_broken(text)) {
        const storage::Result b = storage::write("trust.broken.json", text);
        swofty::log("[switchboard] trust file broken: kept as trust.broken.json (%s); every career starts again at 50",
                    storage::name(b));
    }
    const storage::Result w = storage::write(sw::kTrustFile, step.text);
    if (w != storage::Result::ok) {
        swofty::log("[switchboard] trust write %s key %s", storage::name(w), s.trust_key.c_str());
        return;
    }
    swofty::log("[switchboard] %s", step.line.c_str());
}

// The session's rules refuel (content.package rules.refuelling); empty when the box cannot be read.
std::optional<bool> read_refuel(const std::string &content_id)
{
    if (content_id.empty())
        return std::nullopt;
    auto pkg = content::packages.get(content::packages[content_id]);
    if (!pkg)
        return std::nullopt;
    return pkg->rules.refuelling;
}

// ---- starting a run ----

// The session input once the player is on track: false while live:: has no racer or no player yet.
bool build_input(State &s, sw::SessionInput &in)
{
    auto sess = live::session();
    if (!sess)
        return false;
    std::vector<int> racers;
    std::set<int> live_players; // every car live:: flags as a player's (split screen: two)
    int player = -1;
    for (uint32_t i = 0; i < SWOFTY_LIVE_MAX_CARS; ++i) {
        auto lc = live::car(i);
        if (!lc || !live::is_racer(*lc))
            continue;
        racers.push_back(int(i));
        if (live::is_player(*lc))
            live_players.insert(int(i));
        if (live::is_player(*lc) || int(i) == sess->player)
            if (player < 0)
                player = int(i);
    }
    if (racers.empty() || player < 0) {
        if (!s.wait_logged && s.clock > 10.0) {
            swofty::log("[switchboard] waiting for cars racers %u player %d", unsigned(racers.size()), player);
            s.wait_logged = true;
        }
        return false;
    }
    // the session kind: live:: type (current), the event context to tell a sprint from a race
    in.kind = sw::kind_from_live_type(sess->type);
    const char *kind_from = "live";
    if (s.seen.session) {
        const events::SessionType ct = s.seen.session->type;
        if (in.kind == sw::Kind::race && ct == events::SessionType::sprint) {
            in.kind = sw::Kind::sprint;
            kind_from = "context";
        } else if (sess->type == 0) {
            in.kind = ct == events::SessionType::race ? sw::Kind::race : ct == events::SessionType::sprint ? sw::Kind::sprint
                      : ct == events::SessionType::qualifying ? sw::Kind::qualifying : sw::Kind::other;
            kind_from = "context";
        }
    }
    if (auto tl = live::total_laps(*sess); tl && *tl > 0)
        in.laps = int(*tl);
    else if (s.seen.session)
        in.laps = s.seen.session->laps;
    in.track = sess->track_name[0] ? std::string(sess->track_name, strnlen(sess->track_name, sizeof sess->track_name))
               : s.seen.session ? std::string(s.seen.session->track.id()) : "";
    in.content_id = s.seen.content_id;
    in.start_time = s.start_time;
    in.refuel = read_refuel(s.seen.content_id);
    in.room = s.seen.room;
    in.cars_live = cars::live::available();
    in.settings = sw::settings_from(hints, frequency, rival_failures, retirements);
    in.settings.trust = career_trust(s, !in.room.empty());
    for (int idx : racers) {
        sw::CarInput c;
        c.car = idx;
        c.player = idx == player;
        c.human = idx != player && (s.seen.humans.count(idx) || live_players.count(idx)); // a second human: no rival
        if (auto code = live::name_code(uint32_t(idx)))
            c.code = *code;
        if (auto v = s.seen.vehicles.find(idx); v != s.seen.vehicles.end())
            c.vehicle_id = v->second;
        if (auto t = s.seen.teams.find(idx); t != s.seen.teams.end())
            c.team_id = t->second;
        if (auto car = car_at(idx)) {
            c.ers_max_deploy = field_or(*car, "ers.max_deploy_power", -1);
            c.mguh_efficiency = field_or(*car, "ers.harvest_efficiency_mguh", -1);
            c.deploy_limit = field_or(*car, "ers.deploy_limit", -1);
        }
        in.cars.push_back(std::move(c));
    }
    s.cars = racers;
    swofty::log("[switchboard] input type %u kind_from %s", unsigned(sess->type), kind_from);
    return true;
}

// Each followed car's lap and sector from live:: (no game-thread events).
std::vector<sw::CarLap> read_laps(const State &s)
{
    std::vector<sw::CarLap> out;
    for (int idx : s.cars) {
        auto lc = live::car(uint32_t(idx));
        if (!lc || !live::has(*lc, SWOFTY_LIVE_HAVE_PROGRESS))
            continue;
        const int sector = live::has(*lc, SWOFTY_LIVE_HAVE_SECTOR) ? int(lc->sector) : 0;
        out.push_back({idx, int(lc->lap), sector});
    }
    return out;
}

// ---- events ----

void on_session_start(const SwoftyEvent *, void *)
{
    State &s = st();
    std::lock_guard<std::recursive_mutex> lk(s.m);
    {
        std::lock_guard<std::mutex> hl(hud.m);
        hud.card = sw::DebriefModel{}; // a new session: the last card is over
    }
    s.in_session = true;
    s.paused = false;
    s.clock = 0;
    s.wait_logged = false;
    s.cars.clear();
    s.trust_key.clear();
    s.trust_done = false;
    s.start_time = int64_t(std::time(nullptr));
    auto sess = live::session();
    swofty::log("[switchboard] session start type %d player %d", sess ? int(sess->type) : -1, sess ? int(sess->player) : -1);
    s.game.open();
    publish(s);
}

// The debrief of the session that just ended: always a popup, and also on the widget when its slot was visible at the last paint.
void show_debrief(State &s)
{
    const auto &db = s.game.debrief();
    if (!db)
        return;
    const sw::DebriefModel card = sw::debrief_model(*db);
    bool visible;
    {
        std::lock_guard<std::mutex> lk(hud.m);
        visible = hud.slot_visible;
    }
    const sw::DebriefWhere where = sw::debrief_where(card.show, visible);
    if (where.widget) {
        std::lock_guard<std::mutex> lk(hud.m);
        hud.card = card;
        hud.card_t0 = wall_now();
    }
    if (where.popup) {
        const pu::Result r = pu::show(card.title, card.text);
        swofty::log("[switchboard] debrief card %s pages %u result %s", where.widget ? "widget+popup" : "popup",
                    unsigned(card.pages.size()), pu::name(r));
    }
}

// session.end: e->a is 0 (the session state exited), 1 (a restart: session.start follows) or 2 (still open when
// unloading began); only a restart is not an end for the debrief.
void on_session_end(const SwoftyEvent *e, void *)
{
    State &s = st();
    std::lock_guard<std::recursive_mutex> lk(s.m);
    const bool was_in = s.in_session;
    s.game.end(e && e->a == 1 ? "restart" : "end");
    s.in_session = false;
    publish(s);
    if (was_in) {
        show_debrief(s);
        apply_trust(s);
    }
}

// session.unload: the event is over (several can run in one launch): forget its cars
void on_session_unload(const SwoftyEvent *, void *)
{
    State &s = st();
    std::lock_guard<std::recursive_mutex> lk(s.m);
    s.game.end("unload");
    s.io.layers.clear(); // a backstop: game.end already took every key off
    s.in_session = false;
    s.seen = Seen{};
    publish(s);
}

void on_race_start(const SwoftyEvent *, void *)
{
    State &s = st();
    std::lock_guard<std::recursive_mutex> lk(s.m);
    if (!s.in_session)
        return;
    swofty::log("[switchboard] race start (race.start)");
    s.game.race_started();
}

void on_pause(const SwoftyEvent *, void *)
{
    std::lock_guard<std::recursive_mutex> lk(st().m);
    st().paused = true;
}
void on_resume(const SwoftyEvent *, void *)
{
    std::lock_guard<std::recursive_mutex> lk(st().m);
    st().paused = false;
}

void step(State &s, double dt)
{
    if (!s.in_session || s.paused)
        return;
    s.clock += dt;
    if (!s.game.started()) {
        // a few seconds for the cars to be on track, then the run starts once
        if (s.clock < 3.0)
            return;
        sw::SessionInput in;
        if (!build_input(s, in))
            return;
        s.game.start(in);
    }
    s.game.frame(dt, read_laps(s));
}

void on_frame(double dt, void *)
{
    State &s = st();
    std::lock_guard<std::recursive_mutex> lk(s.m);
    step(s, dt);
    publish(s); // the widget's model for the paint callback
}

void on_mfd_row(const mfd::events::Row &e, const events::Context &ctx)
{
    if (mfd::addon(e) != kAddonId) // every addon's rows fire the one point
        return;
    State &s = st();
    std::lock_guard<std::recursive_mutex> lk(s.m);
    read_context(ctx);
    sw::Row r;
    if (!row_from_id(mfd::row(e), r))
        return;
    s.game.mfd_row(r, int(e.new_index), e.pressed != 0);
    publish(s);
}

} // namespace

SWOFTY_ON_LOAD
{
    log("[switchboard] ready %s api %u", SB_VERSION, unsigned(swofty::api ? swofty::api->version : 0));
    State &s = st();
    {
        std::lock_guard<std::recursive_mutex> lk(s.m);
        load_data(s);
        s.game.set_data(s.data_ok ? &s.data : nullptr);
    }

    auto sub = [](const char *name, SwoftyEventFn fn) {
        events::Result r = events::subscribe(name, fn);
        log("[switchboard] subscribe %s: %s", name, events::name(r));
    };
    sub(SWOFTY_EVENT_SESSION_START, on_session_start);
    sub(SWOFTY_EVENT_SESSION_END, on_session_end);
    sub(SWOFTY_EVENT_SESSION_UNLOAD, on_session_unload);
    sub(SWOFTY_EVENT_RACE_START, on_race_start);
    sub(SWOFTY_EVENT_PAUSE, on_pause);
    sub(SWOFTY_EVENT_RESUME, on_resume);
    log("[switchboard] on_frame: %s", events::name(events::on_frame(on_frame)));

    // the cars' vehicle and team ids, the content id and the room (car.built's context, as the probe found)
    auto rb = events::on<cars::events::Built>().after([](const cars::events::Built &, const events::Context &ctx) {
        std::lock_guard<std::recursive_mutex> lk(st().m);
        read_context(ctx);
    });
    log("[switchboard] car.built: %s", events::name(rb));

    // lights out: the race has started (race-control.md; needs the game's UDP output)
    auto rs = events::on<rc::events::StartLights>().after([](const rc::events::StartLights &e, const events::Context &ctx) {
        State &s = st();
        std::lock_guard<std::recursive_mutex> lk(s.m);
        if (!s.in_session)
            return;
        read_context(ctx);
        if (!e.out)
            return;
        log("[switchboard] race start (lights out)");
        s.game.race_started();
    });
    log("[switchboard] session.start_lights: %s", events::name(rs));

    // Task 9: the loaded career's trust key (Silly Season's provisional market and follow_career_id: career.created /
    // career.loaded / career.saving / career.unloaded, SS plugin.cpp 5872-5902). A career created this launch keeps
    // its trust under "<tracker>:new" until its own slot is known, then the value follows it.
    auto rc1 = events::on<career::events::Created>().after([](const career::events::Created &, const events::Context &ctx) {
        State &s = st();
        std::lock_guard<std::recursive_mutex> lk(s.m);
        const auto &view = ctx.career();
        const std::string raw = raw_career_id(view);
        const std::string group = view ? view->data_group : std::string();
        const std::string key =
            sw::track_created(s.track, raw, sw::tracker_key(raw) ? career_index_text() : std::string(), group);
        log("[switchboard] career created key %s tracked %d slots_before %u", key.empty() ? "-" : key.c_str(),
            s.track.raw.empty() ? 0 : 1, unsigned(s.track.before.size()));
        forget_old_new(key);
    });
    log("[switchboard] career.created: %s", events::name(rc1));
    auto rc2 = events::on<career::events::Loaded>().after([](const career::events::Loaded &, const events::Context &ctx) {
        State &s = st();
        std::lock_guard<std::recursive_mutex> lk(s.m);
        const auto &view = ctx.career();
        const std::string raw = raw_career_id(view);
        const bool kept = sw::track_loaded(s.track, raw, sw::tracker_key(raw) ? career_index_text() : std::string(),
                                           view ? view->data_group : std::string());
        log("[switchboard] career loaded key %s track %s", s.track.key.empty() ? "-" : s.track.key.c_str(),
            kept ? "kept" : "new");
    });
    log("[switchboard] career.loaded: %s", events::name(rc2));
    // the save: before the game writes (as SS) and after (the index then lists a new career's slot)
    auto rc3 = events::on<career::events::Saving>().before([](career::events::Saving &, const events::Context &) {
        State &s = st();
        std::lock_guard<std::recursive_mutex> lk(s.m);
        follow_trust(s, "saving");
    });
    log("[switchboard] career.saving: %s", events::name(rc3));
    auto rc4 = events::on<career::events::Saved>().after([](const career::events::Saved &, const events::Context &) {
        State &s = st();
        std::lock_guard<std::recursive_mutex> lk(s.m);
        follow_trust(s, "saved");
    });
    log("[switchboard] career.saved: %s", events::name(rc4));
    auto rc5 = events::on<career::events::Unloaded>().after([](const career::events::Unloaded &, const events::Context &) {
        State &s = st();
        std::lock_guard<std::recursive_mutex> lk(s.m);
        follow_trust(s, "unloaded");
        sw::track_reset(s.track);
    });
    log("[switchboard] career.unloaded: %s", events::name(rc5));

    auto rm = events::on<mfd::events::Row>().after(on_mfd_row);
    log("[switchboard] hud.mfd.row: %s", events::name(rm));

    // the steering-wheel widget, inside its hud.slot
    log("[switchboard] overlay available %d v2 %d slots available %d", ov::available() ? 1 : 0, ov::v2() ? 1 : 0,
        hs::available() ? 1 : 0);
    log("[switchboard] overlay on_paint: %s",
        ov::available() ? (ov::on_paint(paint) == ov::Result::ok ? "ok" : "failed") : "unavailable");
}

SWOFTY_ADDON()
