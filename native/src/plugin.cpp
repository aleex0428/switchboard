// SWITCHBOARD: the game layer. Only launcher API (events, live, cars::live, mfd, sessions, radio, storage): no own
// hooks, no fixed addresses. The logic is in game.cpp (pure C++, tested on the PC with a fake GameIo); this file reads
// the game and wires the real SDK into a GameIo. The calls are the ones the phase-0 probe tested in game
// (switchboard-probe/native/src/probe_plugin.cpp).
//
// Task 4: data, cars, eras, the Engine, layers, MFD rows, pit hold, disqualification, radio text lines. The screen
// (screen.hpp: what and when; draw.hpp: how) is painted with the overlay inside the "switchboard" hud.slot. The rivals'
// faults are in the engine; rival_failures and retirements reach it through Settings. The debrief (debrief.hpp) goes on
// the screen for some seconds of real time (steady clock: the session clock has stopped) and, with a fault to tell, in a
// popup. There is no reliable "menu opened" signal in the SDK (flow.state names front-end states but also the results
// screens that follow the race; the `screen` and `state` events do not fire), so its time and the next session.start are
// the only ways it ends. Task 9: the
// team's trust in career mode (trust.hpp): read when the run starts (Settings.trust; -1 outside a career and in a
// room), moved by the debrief's score at the end of a session that produced one (never a restart) and in which the
// player had at least one fault (Ruling 11), in storage "trust.json" under the career's key (Silly Season 1.1.51's: a
// tracker key mapped to its save slot; a career created this launch is "<tracker>:new" until its first save).
#include <swofty/events.hpp>
#include <swofty/hud_slot.hpp>
#include <swofty/keybind.hpp>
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
#include <atomic>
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
#include "debrief.hpp"
#include "draw.hpp"
#include "engine.hpp"
#include "era.hpp"
#include "game.hpp"
#include "quickfix.hpp"
#include "saved.hpp"
#include "screen.hpp"
#include "trust.hpp"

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
SWOFTY_SETTING(std::string_view, quick_button, "none"); // a keybind token
SWOFTY_SETTING(bool, quick_wheel, false);
SWOFTY_SETTING(std::string_view, practice_fault, "random"); // a fault's id, or random
SWOFTY_SETTING(bool, voice, true);
SWOFTY_SETTING(bool, always_show, false);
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
        std::vector<cars::live::Layer> made;
        for (const sw::EffectSpec &x : sw::on_car(e, field_or(*c, "ers.max_deploy_power", -1))) {
            cars::live::Layer l = x.op == 'x' ? cars::live::Layer::scale(who, x.field, x.value)
                                              : cars::live::Layer::set(who, x.field, x.value);
            if (!l.ok())
                return result_name(l.result()); // all of it or nothing: `made` takes the others off
            made.push_back(std::move(l));
        }
        std::vector<cars::live::Layer> &kept = layers[{car, key}];
        for (cars::live::Layer &l : made)
            kept.push_back(std::move(l));
        return "ok";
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
    sw::RadioPost radio(int car, const std::string &text, const std::vector<std::string> &clips) override
    {
        if (!rd::available())
            return {"unavailable"};
        if (!clips.empty() && !rd::clips_supported())
            return {"off"}; // the text goes alone
        rd::Message m;
        m.text = text;
        m.vehicle = car >= 0 ? uint8_t(car) : rd::NO_CAR;
        m.role = rd::Role::engineer; // with audio it goes through the game's own engineer: his radio, volume and subtitles
        m.category = rd::Category::other;
        m.clips = clips;
        const rd::Posted p = rd::post(m);
        return {rd::name(p.result), p.id};
    }
    std::string radio_cancel(uint32_t id) override { return rd::available() ? rd::name(rd::cancel(id)) : "unavailable"; }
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
    std::string held_trust;    // trust_key of the run a restart ended, for its playback (Game's held debrief)
    sw::Playback playback;     // the highlights or a replay, not a session to drive
    sw::CareerTrack track;     // the career created this launch (career.created .. career.unloaded)
    std::string quick_token = "?"; // the button's setting as last read
};

State &st()
{
    static State s;
    return s;
}

// ---- the screen ----

constexpr bool same_text(const char *a, const char *b)
{
    while (*a && *a == *b)
        ++a, ++b;
    return *a == *b;
}
static_assert(same_text(sw::kSlotAnchor, "left"), "kSlot's anchor must match draw.hpp's kSlotAnchor");
// the screen's slot: the same id, name, rect and anchor as hud/slots.json (plugin_test checks the file)
constexpr hs::Slot kSlot{sw::kSlotId,     sw::kSlotName,    sw::kSlotRect[0], sw::kSlotRect[1],
                         sw::kSlotRect[2], sw::kSlotRect[3], hs::Anchor::left};

// What the screen draws: the flow thread copies the Game's model in (publish), the paint callback (render thread)
// copies it out. The slot fields and the painter are the paint callback's own.
struct Hud {
    std::mutex m;
    sw::ScreenModel model;
    // the debrief: set at session.end, painted for card.seconds of real time from card_t0 (wall_now())
    sw::DebriefCard card;
    double card_t0 = 0;
    bool slot_visible = false; // the slot was visible at the latest paint (is the debrief seen on the screen?)
    bool slot_named = false, slot_logged = false;
    float lx = 0, ly = 0, ls = 0;
    int lvis = -1, lres = -1, llive = -1;
    sw::Painter painter;
    // the quick fix's button: the flow thread writes what to look for (under m), the paint callback reads the input,
    // the only place it can, and counts the presses; on_frame takes them
    swofty::keybind::Binding key;
    int wheel = -1;           // the wheel's button, -1: none
    bool learn_asked = false; // "Set wheel button" was pressed
    std::atomic<int> taps{0};
    std::atomic<int> learnt{-1}; // the button just learnt; -2: given up; -1: nothing to tell
    // the paint callback's own
    bool key_down = false;
    sw::WheelLearn learn;
    sw::Learn learn_said = sw::Learn::waiting;
    double learn_until = -1;
};
Hud hud;
bool own_font = false; // Barlow Semi Condensed loaded (written once, before the paint callback is registered)

// Real seconds on a steady clock (the session clock stops when the session ends).
double wall_now()
{
    static const auto t0 = std::chrono::steady_clock::now();
    return std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
}

void publish(State &s)
{
    std::lock_guard<std::mutex> lk(hud.m);
    hud.model = s.game.screen();
}

// draw.hpp's canvas over the launcher's overlay.
struct OverlayCanvas : sw::Canvas {
    ov::Paint *p;
    explicit OverlayCanvas(ov::Paint *paint) : p(paint) {}

    static ov::TextStyle style(float px, sw::Face f)
    {
        ov::TextStyle s;
        s.size = px;
        if (own_font) s.font = f == sw::Face::medium ? "sb-medium" : "sb-semibold";
        return s;
    }
    void round_rect(float x, float y, float w, float h, float r, uint32_t rgba) override { ov::rect_rounded(p, x, y, w, h, r, rgba); }
    void rect(float x, float y, float w, float h, uint32_t rgba) override { ov::rect(p, x, y, w, h, rgba); }
    void outline(float x, float y, float w, float h, float r, float thick, uint32_t rgba) override
    {
        ov::rect_rounded_outline(p, x, y, w, h, r, thick, rgba);
    }
    void line(const float *xy, int points, float thick, uint32_t rgba, bool closed) override
    {
        ov::polyline(p, xy, uint32_t(points), thick, rgba, closed);
    }
    void text(float x, float y, float px, sw::Face f, uint32_t rgba, std::string_view s, int align) override
    {
        ov::TextStyle st = style(px, f);
        st.rgba = rgba;
        st.align = (align > 0 ? ov::align::right : ov::align::left) | ov::align::top;
        ov::text(p, x, y, st, s);
    }
    float text_width(float px, sw::Face f, std::string_view s) override
    {
        float w = 0, h = 0;
        ov::measure(p, style(px, f), s, &w, &h);
        return w;
    }
    void clip(float x, float y, float w, float h) override { ov::push_clip(p, x, y, w, h); }
    void unclip() override { ov::pop_clip(p); }
};

// The fonts, once, before the first paint. Without them the screen uses the launcher's own.
void load_fonts()
{
    const ov::Result a = ov::load_font("sb-medium", "data/fonts/BarlowSemiCondensed-Medium.ttf");
    const ov::Result b = ov::load_font("sb-semibold", "data/fonts/BarlowSemiCondensed-SemiBold.ttf");
    own_font = a == ov::Result::ok && b == ov::Result::ok;
    log("[switchboard] font medium %s semibold %s", ov::name(a), ov::name(b));
}

// What the HUD editor shows while the player places the slot.
sw::ScreenModel sample()
{
    sw::ScreenModel m;
    m.form = sw::Form::card;
    m.tint = sw::Tint::amber;
    m.icon = sw::Icon::brake;
    m.title = "Switchboard";
    m.right = "2 laps";
    m.line = "Your car's faults show here";
    m.stage = 2;
    m.stages = 4;
    return m;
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

// The quick fix's button, once a frame. `seen`: the screen is on, so the player sees the options; without it a press
// does nothing.
void read_input(SwoftyPaint *p, bool seen)
{
    swofty::keybind::Binding key;
    int wheel;
    {
        std::lock_guard<std::mutex> lk(hud.m);
        key = hud.key;
        wheel = hud.wheel;
        if (hud.learn_asked) {
            hud.learn_asked = false;
            hud.learn.start(wall_now());
        }
    }
    if (key.kind == swofty::keybind::Binding::None && wheel < 0 && !hud.learn.on())
        return; // nobody asked: the input is not read at all
    const ov::Input in = ov::input(p);
    if (hud.learn.on()) {
        const double t = wall_now();
        const std::optional<int> got = hud.learn.frame(in.joy_buttons, t);
        if (!hud.learn.on()) {
            hud.learn_said = got ? sw::Learn::saved : sw::Learn::timeout;
            hud.learn_until = t + 3;
            hud.learnt = got ? *got : -2;
        }
        return; // the button being learnt is not a press
    }
    // steering with the left stick also holds the d-pad: that is not a press
    using Binding = swofty::keybind::Binding;
    const sw::Dpad dir = key.kind != Binding::Pad            ? sw::Dpad::none
                         : key.code == SWOFTY_PAD_UP         ? sw::Dpad::up
                         : key.code == SWOFTY_PAD_DOWN       ? sw::Dpad::down
                         : key.code == SWOFTY_PAD_LEFT       ? sw::Dpad::left
                         : key.code == SWOFTY_PAD_RIGHT      ? sw::Dpad::right
                                                             : sw::Dpad::none;
    const bool pressed = (key.pressed(in, hud.key_down) && !sw::by_stick(dir, in.pad_lx, in.pad_ly)) || (wheel >= 0 && in.joy_hit(uint32_t(wheel)));
    hud.key_down = key.down(in);
    if (pressed && seen)
        ++hud.taps;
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
    read_input(p, drawable && !at.editor_open);
    if (!drawable)
        return;
    const double t = wall_now();
    sw::ScreenModel m;
    if (at.editor_open) {
        m = sample();
    } else if (hud.learn.on() || t < hud.learn_until) {
        m = sw::learn_card(hud.learn.on() ? sw::Learn::waiting : hud.learn_said);
    } else {
        std::lock_guard<std::mutex> lk(hud.m);
        const int page = sw::debrief_page(hud.card, t - hud.card_t0);
        if (page < 0)
            hud.card = sw::DebriefCard{}; // none, or its time is over
        m = page < 0 ? hud.model : hud.card.pages[size_t(page)];
    }
    OverlayCanvas canvas(p);
    hud.painter.paint(canvas, {at.x, at.y, at.w, at.h, at.opacity, fw, fh}, m, t);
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
sw::FileIs read_file(const char *name, std::string &text)
{
    text.clear();
    const storage::Result r = storage::read(name, text);
    uint64_t n = 0;
    const storage::Result z = r == storage::Result::ok ? r : storage::size(name, &n);
    const sw::FileIs f = sw::trust_file_is(io_of(r), io_of(z));
    if (f != sw::FileIs::there)
        text.clear();
    return f;
}

sw::FileIs read_trust_file(std::string &text) { return read_file(sw::kTrustFile, text); }

// state.json; one that is not there or does not read gives the defaults.
void load_saved(State &s)
{
    std::string text;
    const sw::FileIs f = storage::available() ? read_file(sw::kStateFile, text) : sw::FileIs::unreadable;
    const sw::Saved v = f == sw::FileIs::there ? sw::parse_saved(text) : sw::Saved{};
    s.game.set_saved(v);
    swofty::log("[switchboard] state %s intro %d dry %d wheel %d", file_is_name(f), v.intro_done ? 1 : 0, v.dry, v.wheel);
}

// Writes state.json when a run changed it. If it cannot, the Game still remembers it until the game closes.
void keep_saved(State &s)
{
    if (!s.game.saved_changed())
        return;
    const sw::Saved &v = s.game.saved();
    const storage::Result w = storage::write(sw::kStateFile, sw::saved_text(v));
    swofty::log("[switchboard] state write %s intro %d dry %d wheel %d", storage::name(w), v.intro_done ? 1 : 0, v.dry, v.wheel);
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
    if (db->intro) { // the first race's guided fault moves nobody's trust
        s.trust_done = true;
        return;
    }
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
                      : ct == events::SessionType::qualifying ? sw::Kind::qualifying
                      : ct == events::SessionType::practice ? sw::Kind::practice : sw::Kind::other;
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
        hud.card = sw::DebriefCard{}; // a new session: the last card is over
    }
    s.in_session = true;
    s.paused = false;
    s.clock = 0;
    s.wait_logged = false;
    s.cars.clear();
    s.playback.reset();
    s.trust_key.clear();
    s.trust_done = false;
    s.start_time = int64_t(std::time(nullptr));
    auto sess = live::session();
    swofty::log("[switchboard] session start type %d player %d", sess ? int(sess->type) : -1, sess ? int(sess->player) : -1);
    s.game.open();
    publish(s);
}

// The debrief of the session that just ended: on the screen when its slot was visible at the last paint, and, with a
// fault to tell, always as a popup.
void show_debrief(State &s)
{
    const auto &db = s.game.debrief();
    if (!db)
        return;
    const sw::DebriefCard card = sw::debrief_card(*db);
    bool visible;
    {
        std::lock_guard<std::mutex> lk(hud.m);
        visible = hud.slot_visible;
        if (visible) {
            hud.card = card;
            hud.card_t0 = wall_now();
        }
    }
    const char *result = card.popup ? pu::name(pu::show(card.title, card.text)) : "-";
    swofty::log("[switchboard] debrief card %s pages %u result %s",
                visible ? (card.popup ? "screen+popup" : "screen") : (card.popup ? "popup" : "none"),
                unsigned(card.pages.size()), result);
}

// session.end: e->a is 0 (the session state exited), 1 (a restart: session.start follows) or 2 (still open when
// unloading began); only a restart is not an end for the debrief.
void on_session_end(const SwoftyEvent *e, void *)
{
    State &s = st();
    std::lock_guard<std::recursive_mutex> lk(s.m);
    const bool was_in = s.in_session;
    s.held_trust = was_in && e && e->a == 1 ? s.trust_key : std::string();
    s.game.end(e && e->a == 1 ? "restart" : "end");
    s.in_session = false;
    publish(s);
    if (was_in) {
        show_debrief(s);
        apply_trust(s);
        keep_saved(s);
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

// The highlights and the replays: the game plays them back in a session of their own. Nothing is known on a launcher that
// can't tell what is on the screen: everything is then a session to drive, as before.
void watch_playback(State &s, double dt)
{
    const auto sess = live::session();
    const auto shown = sess ? live::hud_visible(*sess) : std::nullopt;
    if (!shown)
        return;
    const bool was_on = s.playback.on(), had_driven = s.playback.drove();
    s.playback.step(dt, *shown, (live::hud_hidden_by(*sess) & SWOFTY_LIVE_HUD_REPLAY) != 0);
    if (s.playback.on() && !was_on) {
        s.game.playback();
        s.trust_key = std::exchange(s.held_trust, std::string()); // the race's debrief moves its career's trust
    }
    if (s.playback.drove() && !had_driven) {
        s.held_trust.clear();
        s.game.driven();
    }
}

void step(State &s, double dt)
{
    if (!s.in_session)
        return;
    watch_playback(s, dt);
    if (s.paused || s.playback.on() || s.playback.replay()) // a flashback's replay shows the past: nothing moves on it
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

// The button's settings and presses, on the flow thread.
void quick_button_step(State &s)
{
    // what was learnt on the wheel
    if (const int got = hud.learnt.exchange(-1); got >= 0) {
        s.game.set_wheel(got);
        s.quick_token = "?"; // said again below
        const storage::Result w = storage::write(sw::kStateFile, sw::saved_text(s.game.saved()));
        swofty::log("[switchboard] wheel learn saved %d result %s", got, storage::name(w));
    } else if (got == -2) {
        swofty::log("[switchboard] wheel learn timeout");
    }
    const std::string token(std::string_view{quick_button});
    const int wheel = quick_wheel ? s.game.saved().wheel : -1;
    using Binding = swofty::keybind::Binding;
    const std::string now = token + " " + std::to_string(wheel);
    if (now != s.quick_token) {
        s.quick_token = now;
        Binding b = Binding::parse(token);
        // the mouse's wheel only reaches an addon that holds the focus, so never on track
        const bool usable = b.kind != Binding::WheelUp && b.kind != Binding::WheelDown && (b.kind != Binding::None || token == "none");
        if (!usable)
            b = Binding{};
        swofty::log("[switchboard] quick input %s %s", token.c_str(),
                    !usable ? "unusable" : ("wheel " + (wheel < 0 ? std::string("off") : std::to_string(wheel))).c_str());
        s.game.set_quick_button(b.kind != Binding::None || wheel >= 0);
        std::lock_guard<std::mutex> lk(hud.m);
        hud.key = b;
        hud.wheel = wheel;
    }
    const int taps = hud.taps.exchange(0);
    if (s.in_session && !s.paused)
        for (int i = 0; i < std::min(taps, 3); ++i)
            s.game.quick_tap();
}

// The settings page's buttons (addon.action: only this addon's reach it).
void on_action(const SwoftyEvent *e, void *)
{
    const auto *a = e ? static_cast<const SwoftyAddonAction *>(e->data) : nullptr;
    if (!a || !a->action_id)
        return;
    if (std::string_view(a->action_id) == "set_wheel") {
        swofty::log("[switchboard] wheel learn start");
        std::lock_guard<std::mutex> lk(hud.m);
        hud.learn_asked = true;
    } else if (std::string_view(a->action_id) == "practice_start") {
        State &s = st();
        std::lock_guard<std::recursive_mutex> lk(s.m);
        const std::string id(std::string_view{practice_fault});
        s.game.practice(id == "random" ? "" : id);
    }
}

void on_frame(double dt, void *)
{
    State &s = st();
    std::lock_guard<std::recursive_mutex> lk(s.m);
    s.game.set_always(always_show);
    s.game.set_voice(voice);
    quick_button_step(s);
    step(s, dt);
    keep_saved(s);
    publish(s); // the screen's model for the paint callback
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
        load_saved(s);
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
    sub(SWOFTY_EVENT_ADDON_ACTION, on_action);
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

    // the screen, inside its hud.slot
    if (ov::available())
        load_fonts();
    log("[switchboard] overlay available %d v2 %d slots available %d", ov::available() ? 1 : 0, ov::v2() ? 1 : 0,
        hs::available() ? 1 : 0);
    log("[switchboard] overlay on_paint: %s",
        ov::available() ? (ov::on_paint(paint) == ov::Result::ok ? "ok" : "failed") : "unavailable");
}

SWOFTY_ADDON()
