// Host tests of the screen: what it shows and when (screen.cpp). Exit code 0 when every check passes.
#include <windows.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <string>
#include <vector>

#include "../src/data.hpp"
#include "../src/draw.hpp"
#include "../src/quickfix.hpp"
#include "../src/saved.hpp"
#include "../src/screen.hpp"
#include "ttf.hpp"

namespace {
int failures = 0;
void check_impl(bool ok, const char *what, int line)
{
    if (!ok) {
        failures++;
        std::printf("FALLO (linea %d): %s\n", line, what);
    }
}
#define check(...) check_impl((__VA_ARGS__), #__VA_ARGS__, __LINE__)

using sw::Form;
using sw::Icon;
using sw::Screen;
using sw::ScreenInput;
using sw::ScreenModel;
using sw::Tint;
using sw::WidgetMode;

ScreenInput running(double now)
{
    ScreenInput in;
    in.mode = WidgetMode::on;
    in.now = now;
    return in;
}

// the BBW fault at a stage of 4
sw::EngineView failing(int stage, int left = 2)
{
    sw::EngineView v;
    v.fault = true;
    v.name = "BBW FAULT";
    v.title = "BBW fault";
    v.tag = "BBW";
    v.row = sw::Row::brake;
    v.line = "Rear locking: check the brakes";
    v.stage = stage;
    v.stages = 4;
    v.left = stage == 4 ? 0 : left;
    v.last_chance = stage == 3;
    v.no_fix = stage == 4;
    return v;
}

sw::EngineView held(bool safe)
{
    sw::EngineView v = failing(1);
    v.fault = false;
    v.stage = v.left = 0;
    v.safe = safe;
    v.line = safe ? "Set brakes back to normal" : "Keep it there until it is safe";
    return v;
}

struct Rig { // a screen fed over time
    Screen s;
    ScreenInput in = running(0);
    const ScreenModel &at(double now)
    {
        in.now = now;
        s.update(in);
        return s.model();
    }
};

bool is(const ScreenModel &m, Form f, Tint t, const char *title, const char *right)
{
    const bool ok = m.form == f && m.tint == t && m.title == title && m.right == right;
    if (!ok)
        std::printf("  got %s %s \"%s\" \"%s\"\n", sw::form_name(m.form), sw::tint_name(m.tint), m.title.c_str(), m.right.c_str());
    return ok;
}

void start_tests()
{
    Rig r;
    check(r.s.model().form == Form::none);
    check(is(r.at(0), Form::pill, Tint::grey, "Switchboard", "Ready") && r.s.model().icon == Icon::mark);
    check(r.at(3.99).form == Form::pill);
    check(r.at(4.01).form == Form::none); // all well: nothing
    check(r.at(500).form == Form::none);
    r.in.always = true;
    check(is(r.at(501), Form::pill, Tint::grey, "Switchboard", "OK"));
    r.in.always = false;
    check(r.at(502).form == Form::none);
    r.in.mode = WidgetMode::none;
    check(r.at(503).form == Form::none);
    // the session's end, then another one: "Ready" again
    r.s.reset();
    check(r.s.model() == ScreenModel{});
    r.in = running(0);
    check(is(r.at(0), Form::pill, Tint::grey, "Switchboard", "Ready"));
}

void fault_tests()
{
    Rig r;
    r.at(0);
    r.at(50);
    r.in.view = failing(1);
    const ScreenModel &m = r.at(100);
    check(is(m, Form::card, Tint::amber, "BBW fault", "2 laps"));
    check(m.line == "Rear locking: check the brakes" && m.stage == 1 && m.stages == 4 && m.icon == Icon::brake);
    check(r.at(107.99).form == Form::card);
    check(is(r.at(108.01), Form::pill, Tint::amber, "BBW", "2 laps"));
    r.in.view.left = 1; // a lap later: the pill counts, the card does not come back
    check(is(r.at(150), Form::pill, Tint::amber, "BBW", "1 lap"));
    // worse: 5 s
    r.in.view = failing(2);
    check(is(r.at(200), Form::card, Tint::amber, "BBW fault", "2 laps") && r.s.model().stage == 2);
    check(r.at(204.99).form == Form::card);
    check(r.at(205.01).form == Form::pill);
    // the last chance: red and it stays
    r.in.view = failing(3);
    check(is(r.at(300), Form::card, Tint::red, "BBW fault", "2 laps"));
    check(is(r.at(900), Form::card, Tint::red, "BBW fault", "2 laps"));
    // past saving
    r.in.view = failing(4);
    check(is(r.at(1000), Form::card, Tint::red, "BBW fault", "No fix"));
    check(r.at(1005.99).form == Form::card);
    check(is(r.at(1006.01), Form::pill, Tint::red, "BBW", "No fix"));
}

void fixed_tests()
{
    Rig r;
    r.at(0);
    r.in.view = failing(3);
    r.at(100);
    r.in.view = held(false);
    check(is(r.at(110), Form::card, Tint::green, "BBW fault", "Fixed") && r.s.model().icon == Icon::check);
    check(r.s.model().stages == 0 && r.s.model().line == "Keep it there until it is safe");
    check(r.at(113.99).form == Form::card);
    check(is(r.at(114.01), Form::pill, Tint::green, "BBW", "Fixed"));
    r.in.view = held(true);
    check(is(r.at(200), Form::card, Tint::green, "BBW fault", "Safe") && r.s.model().line == "Set brakes back to normal");
    check(r.at(205.99).form == Form::card);
    check(is(r.at(206.01), Form::pill, Tint::green, "Set to normal", "") && r.s.model().icon == Icon::brake);
    check(r.at(900).form == Form::pill); // until it is done
    r.in.view = sw::EngineView{};
    check(r.at(901).form == Form::none);
    // the row left the fix too early: the fault is back, as a new one
    r.in.view = failing(2);
    r.at(1000);
    r.in.view = held(false);
    r.at(1010);
    r.in.view = failing(2);
    check(is(r.at(1011), Form::card, Tint::amber, "BBW fault", "2 laps"));
    check(r.at(1018.99).form == Form::card && r.at(1019.01).form == Form::pill);
    // fixed and safe in the same update: safe
    r.in.view = held(true);
    check(is(r.at(1100), Form::card, Tint::green, "BBW fault", "Safe"));
    check(r.at(1105.99).form == Form::card);
}

void words_tests()
{
    Rig r;
    r.at(0);
    r.in.view = failing(1, 1);
    check(r.at(10).right == "1 lap");
    r.in.view.sectors = true;
    check(r.at(11).right == "1 sector");
    r.in.view.left = 3;
    check(r.at(12).right == "3 sectors");
    // the car is out (a retirement): not "No fix"
    r.in.view = failing(4);
    r.in.view.no_fix = false;
    check(is(r.at(20), Form::card, Tint::red, "BBW fault", "Retired"));
    check(sw::row_icon(sw::Row::strat) == Icon::strat && sw::row_icon(sw::Row::energy) == Icon::energy);
    check(sw::row_icon(sw::Row::ecu) == Icon::ecu && sw::row_icon(sw::Row::cooling) == Icon::cooling);
    check(sw::row_icon(sw::Row::aero) == Icon::aero && sw::row_icon(sw::Row::status) == Icon::mark);
}

void rival_tests()
{
    Rig r;
    r.at(0);
    r.at(50);
    r.in.rival_title = "VER issue";
    r.in.rival_right = "\xE2\x88\x92" "0.8 s";
    r.in.rival_at = 60;
    check(is(r.at(60), Form::pill, Tint::grey, "VER issue", "\xE2\x88\x92" "0.8 s") && r.s.model().icon == Icon::rival);
    check(r.at(64.99).form == Form::pill && r.at(65.01).form == Form::none);
    // a rival during your fault is lost, not kept for later
    r.in.view = failing(1);
    r.at(100);
    r.in.rival_at = 101;
    check(r.at(101).title == "BBW fault");
    r.in.view = sw::EngineView{};
    check(r.at(102).form == Form::none);
    // your fault cuts a rival short
    r.in.rival_at = 200;
    check(r.at(200).icon == Icon::rival);
    r.in.view = failing(1);
    check(r.at(201).title == "BBW fault");
    r.in.view = sw::EngineView{};
    check(r.at(202).form == Form::none);
    // with Always show, the rival first and then OK
    r.in.always = true;
    r.in.rival_at = 300;
    check(r.at(300).icon == Icon::rival && r.at(306).right == "OK");
}

void off_tests()
{
    struct Off {
        const char *reason, *right;
    };
    for (const Off &o : {Off{"multiplayer", "Online: off"}, Off{"no_data", "No data"}, Off{"no_player", "No car"}}) {
        Rig r;
        r.in.mode = WidgetMode::off;
        r.in.off_reason = o.reason;
        check(is(r.at(0), Form::pill, Tint::grey, "Switchboard", o.right));
        check(r.at(5.99).form == Form::pill && r.at(6.01).form == Form::none);
        r.in.always = true; // Always show: it says so all along
        check(is(r.at(7), Form::pill, Tint::grey, "Switchboard", o.right));
    }
    Rig p; // practice, time trial: nothing to say there
    p.in.mode = WidgetMode::off;
    p.in.off_reason = "practice";
    p.in.always = true;
    check(p.at(0).form == Form::none && p.at(1).form == Form::none);
    // no effects on the car: said once, instead of "Ready" when it is so from the start
    Rig a;
    a.in.reduced = true;
    check(is(a.at(0), Form::pill, Tint::grey, "Switchboard", "Limited"));
    check(a.at(5.99).form == Form::pill && a.at(6.01).form == Form::none);
    Rig b;
    b.at(0);
    b.at(100);
    b.in.reduced = true;
    check(b.at(101).right == "Limited" && b.at(106.99).right == "Limited" && b.at(107.01).form == Form::none);
    // a room seen mid-run: off is said then
    Rig c;
    c.at(0);
    c.at(100);
    c.in.mode = WidgetMode::off;
    c.in.off_reason = "multiplayer";
    check(c.at(101).right == "Online: off" && c.at(107.01).form == Form::none);
}

void pause_tests()
{
    Rig r;
    r.at(0);
    r.in.view = failing(1);
    r.at(100);
    for (int i = 0; i < 1000; ++i) r.at(103); // paused: the clock stands still
    check(r.s.model().form == Form::card);
    check(r.at(108.01).form == Form::pill);
}

// --- the quick fix's taps (quickfix.cpp) ----------------------------------------------------------------------------
using sw::QuickFix;
using sw::QuickOption;

const std::vector<QuickOption> kThree = {{sw::Row::brake, 1, "Brakes", "Default"}, {sw::Row::brake, 3, "Brakes", "Cool"},
                                         {sw::Row::ecu, 3, "ECU", "Reset"}};

void tap_tests()
{
    { // one tap opens with none marked, and it closes by itself: nothing is applied
        QuickFix q;
        check(!q.open() && !q.view(0).open && !q.frame(0, kThree));
        q.tap(10, kThree);
        check(q.open() && q.view(10).marked == -1 && q.view(10).options == kThree && q.view(11).progress == 0);
        check(!q.frame(11.99, kThree) && q.open());
        check(!q.frame(12.01, kThree) && !q.open());
    }
    { // two taps and a wait: the first, once
        QuickFix q;
        q.tap(10, kThree);
        q.tap(10.5, kThree);
        check(q.view(10.5).marked == 0 && q.view(11.25).progress > 0.49f && q.view(11.25).progress < 0.51f);
        check(!q.frame(11.99, kThree));
        const auto got = q.frame(12.01, kThree);
        check(got && *got == kThree[0]);
        check(!q.open() && !q.frame(12.02, kThree) && !q.frame(20, kThree));
    }
    { // each tap the next one and its own wait; after the last, none
        QuickFix q;
        const int want[] = {-1, 0, 1, 2, -1, 0};
        double t = 10;
        for (int w : want) {
            q.tap(t, kThree);
            check(q.view(t).marked == w && !q.frame(t + 0.9, kThree));
            t += 1;
        }
    }
    { // the tried ones are skipped; all tried: none to mark
        std::vector<QuickOption> o = kThree;
        o[0].used = o[1].used = true;
        QuickFix q;
        q.tap(10, o);
        q.tap(10.5, o);
        check(q.view(10.5).marked == 2);
        q.tap(11, o);
        check(q.view(11).marked == -1);
        o[2].used = true;
        q.tap(11.5, o);
        check(q.view(11.5).marked == -1);
        // the marked one gets tried meanwhile (from the MFD): it is not applied again
        std::vector<QuickOption> p = kThree;
        QuickFix r;
        r.tap(10, p);
        r.tap(10.5, p);
        p[0].used = true;
        check(!r.frame(12.1, p));
    }
    { // the options change under it: closed, nothing applied; only `used` changing keeps it open
        QuickFix q;
        q.tap(10, kThree);
        q.tap(10.5, kThree);
        std::vector<QuickOption> o = kThree;
        o[2].used = true;
        check(!q.frame(11, o) && q.open() && q.view(11).options[2].used);
        check(!q.frame(11.5, {kThree[1]}) && !q.open());
        QuickFix r;
        r.tap(10, kThree);
        r.tap(10.5, kThree);
        check(!r.frame(12.5, {}) && !r.open()); // the fault ended in the same frame
        r.tap(13, {});
        check(!r.open()); // nothing to choose: the button does nothing
    }
    { // paused: the clock stands still; a bounce is one tap
        QuickFix q;
        q.tap(10, kThree);
        for (int i = 0; i < 1000; ++i) check(!q.frame(10, kThree));
        check(q.open());
        q.tap(10.03, kThree);
        check(q.view(10.03).marked == -1);
        q.tap(10.1, kThree);
        check(q.view(10.1).marked == 0);
        q.close();
        check(!q.open() && !q.frame(15, kThree));
    }
}

void wheel_tests()
{
    using sw::WheelLearn;
    { // held for a second
        WheelLearn w;
        check(!w.on() && !w.frame(1u << 5, 0));
        w.start(10);
        check(w.on() && !w.frame(0, 10));
        check(!w.frame(1u << 5, 11) && !w.frame(1u << 5, 11.9));
        const auto b = w.frame(1u << 5, 12.01);
        check(b && *b == 5 && !w.on() && !w.frame(1u << 5, 14));
    }
    { // let go before: it does not count, and the next one starts from zero
        WheelLearn w;
        w.start(0);
        w.frame(1u << 3, 0.1);
        w.frame(0, 0.9);
        check(!w.frame(1u << 3, 1.0) && !w.frame(1u << 3, 1.9));
        const auto b = w.frame(1u << 3, 2.05);
        check(b && *b == 3);
    }
    { // two at once: not until one is left; another one: from zero
        WheelLearn w;
        w.start(0);
        w.frame(0, 0);
        w.frame(1u << 1 | 1u << 2, 0.5);
        check(!w.frame(1u << 1 | 1u << 2, 3));
        check(!w.frame(1u << 2, 3.1) && !w.frame(1u << 7, 4.0) && !w.frame(1u << 7, 4.9));
        const auto b = w.frame(1u << 7, 5.0);
        check(b && *b == 7);
    }
    { // one already down as it starts (a switch, the button that opened it): only after letting it go
        WheelLearn w;
        w.start(0);
        check(!w.frame(1u << 0, 0) && !w.frame(1u << 0, 5) && w.on());
        check(!w.frame(1u << 0 | 1u << 31, 5.1));
        const auto b = w.frame(1u << 0 | 1u << 31, 6.2); // the switch stays on: the other one counts
        check(b && *b == 31);
        w.start(20);
        w.frame(1u << 0, 20);
        w.frame(0, 20.5);
        w.frame(1u << 0, 21);
        const auto c = w.frame(1u << 0, 22.01);
        check(c && *c == 0);
    }
    { // nothing in 15 s: it gives up
        WheelLearn w;
        w.start(100);
        check(!w.frame(0, 114.9) && w.on());
        check(!w.frame(0, 115.1) && !w.on());
    }
    const ScreenModel m = sw::learn_card(sw::Learn::waiting);
    check(m.form == Form::card && m.tint == Tint::amber && m.title == "Wheel button" && m.line == "Hold the button for a second");
    check(sw::learn_card(sw::Learn::saved).right == "Saved" && sw::learn_card(sw::Learn::saved).tint == Tint::green);
    check(sw::learn_card(sw::Learn::timeout).right == "Not set" && sw::learn_card(sw::Learn::timeout).tint == Tint::grey);
}

// The left stick past half way also holds the pad's d-pad (overlay.md): steering is not a press.
void stick_tests()
{
    using sw::by_stick;
    using sw::Dpad;
    check(by_stick(Dpad::left, -0.6f, 0) && by_stick(Dpad::left, -1, 0.3f) && !by_stick(Dpad::left, 0, 0) && !by_stick(Dpad::left, 0.9f, 0));
    check(by_stick(Dpad::right, 0.51f, 0) && !by_stick(Dpad::right, -0.9f, 0) && !by_stick(Dpad::right, 0.1f, 0));
    // up and down: whichever way the pad counts them
    check(by_stick(Dpad::up, 0, 0.7f) && by_stick(Dpad::up, 0, -0.7f) && by_stick(Dpad::down, 0, -0.7f) && !by_stick(Dpad::down, 0.9f, 0.1f));
    check(!by_stick(Dpad::none, -1, -1) && !by_stick(Dpad::none, 1, 1)); // the other buttons, whatever the stick does
}

void saved_tests()
{
    using sw::parse_saved;
    using sw::Saved;
    const Saved s{true, 2, 17};
    check(parse_saved(sw::saved_text(s)) == s && parse_saved(sw::saved_text({})) == Saved{});
    for (const char *bad : {"", "{", "[]", "null", "12", "{\"dry\":\"x\",\"wheel\":true,\"intro_done\":3}", "\xff\xfe"})
        check(parse_saved(bad) == Saved{});
    check(parse_saved("{\"wheel\":32}").wheel == -1 && parse_saved("{\"wheel\":-5}").wheel == -1);
    check(parse_saved("{\"wheel\":0,\"dry\":-3}") == Saved{false, 0, 0});
    check(parse_saved("{\"dry\":99999,\"intro_done\":true,\"later\":[1]}") == Saved{true, 99, -1}); // unknown keys: fine
}

void next_saved_tests()
{
    using sw::Kind;
    using sw::Saved;
    auto after = [](Saved s, sw::SessionResult r) {
        sw::next_saved(s, r);
        return s;
    };
    const Saved fresh, old{true, 1, 4};
    // a race or a sprint to the end: one more without a fault, or back to none
    check(after(old, {Kind::race, true, false, 0}) == Saved{true, 2, 4});
    check(after(old, {Kind::sprint, true, false, 0}) == Saved{true, 2, 4});
    check(after(old, {Kind::race, true, false, 2}) == Saved{true, 0, 4});
    // left before the end, with none: it does not count; with one, it was seen
    check(after(old, {Kind::race, false, false, 0}) == old);
    check(after(old, {Kind::race, false, false, 1}) == Saved{true, 0, 4});
    // qualifying and practice never do
    check(after(old, {Kind::qualifying, true, false, 0}) == old && after(old, {Kind::qualifying, true, false, 1}) == old);
    check(after(old, {Kind::other, true, false, 0}) == old);
    // the first race: done once its fault came, finished or not; if it never came, it is for the next one
    check(after(fresh, {Kind::race, true, true, 1}).intro_done && after(fresh, {Kind::race, false, true, 1}).intro_done);
    check(!after(fresh, {Kind::race, false, true, 0}).intro_done && !after(fresh, {Kind::race, true, false, 1}).intro_done);
    check(after({true, 99, -1}, {Kind::race, true, false, 0}).dry == 99);
}

void first_race_screen_tests()
{
    Rig r;
    r.at(0);
    r.in.view = failing(1);
    r.in.view.intro = true;
    check(r.at(100).form == Form::card && r.at(500).form == Form::card); // it does not fold: it explains itself
    r.in.view = failing(3, 0); // its last chance has no deadline
    r.in.view.intro = true;
    check(is(r.at(600), Form::card, Tint::red, "BBW fault", "Fix it"));
    r.in.view = held(false);
    r.in.view.intro = true;
    r.at(700);
    check(r.at(705).form == Form::pill);
}

void warning_screen_tests()
{
    Rig r;
    r.at(0);
    sw::EngineView v = failing(1);
    v.fault = false;
    v.stage = 0;
    v.warning = true;
    v.line = "Brake temps creeping up";
    r.in.view = v;
    check(is(r.at(100), Form::card, Tint::grey, "BBW fault", "Watch") && r.s.model().edge && r.s.model().icon == Icon::brake);
    check(r.s.model().line == v.line && r.s.model().stages == 0);
    check(r.at(104.99).form == Form::card && is(r.at(105.01), Form::pill, Tint::grey, "BBW", "Watch") && r.s.model().edge);
    r.in.view.holding = true;
    r.in.view.line = "Keep it there for now";
    check(is(r.at(110), Form::card, Tint::green, "BBW fault", "Holding") && !r.s.model().edge);
    check(r.at(113.99).form == Form::card && is(r.at(114.01), Form::pill, Tint::green, "BBW", "Holding"));
    r.in.view = held(true);
    r.in.view.avoided = true;
    check(is(r.at(120), Form::card, Tint::green, "BBW fault", "Avoided"));
    check(r.at(125.99).form == Form::card && r.at(126.01).title == "Set to normal");
    // nothing done: the fault, as a new one
    Rig q;
    q.at(0);
    q.in.view = v;
    q.at(100);
    q.in.view = failing(1);
    check(is(q.at(150), Form::card, Tint::amber, "BBW fault", "2 laps") && !q.s.model().edge && q.at(157.9).form == Form::card);
}

void practice_screen_tests()
{
    Rig r;
    r.in.quiet = true; // free practice: nothing until a fault is asked for, with Always show neither
    r.in.always = true;
    check(r.at(0).form == Form::none && r.at(10).form == Form::none);
    r.in.view = failing(1, 1);
    r.in.view.practice = true;
    check(is(r.at(20), Form::card, Tint::amber, "Practice: BBW fault", "1 lap"));
    check(is(r.at(40), Form::pill, Tint::amber, "BBW", "1 lap"));
    // the addon's word: 5 s, but never over a fault
    Rig q;
    q.in.quiet = true;
    q.at(0);
    q.in.note = "No KERS";
    q.in.note_at = 10;
    check(is(q.at(10), Form::pill, Tint::grey, "Switchboard", "No KERS") && q.at(14.9).right == "No KERS" && q.at(15.1).form == Form::none);
    q.in.note_at = 20;
    check(q.at(20).right == "No KERS"); // the same words again
    q.in.view = failing(1);
    check(q.at(21).title == "BBW fault");
    Rig o; // off (a time trial says nothing by itself), told all the same if there is something to tell
    o.in.mode = WidgetMode::off;
    o.in.off_reason = "practice";
    o.in.note = "Practice only";
    o.in.note_at = 0;
    check(o.at(0).form == Form::none);
}

void quick_screen_tests()
{
    Rig r;
    r.at(0);
    r.in.view = failing(2);
    r.at(100);
    check(r.at(150).form == Form::pill);
    r.in.quick.open = true;
    r.in.quick.options = kThree;
    const ScreenModel &m = r.at(151); // it opens from the pill
    check(is(m, Form::card, Tint::amber, "BBW fault", "2 laps") && m.line == r.in.view.line && m.quick.options.size() == 3);
    r.in.quick.marked = 1;
    check(r.at(152).line == r.in.view.line && r.s.model().quick.marked == 1); // the clue stays: it is what one chooses by
    r.in.quick = {};
    check(r.at(153).form == Form::pill && !r.s.model().quick.open); // and folds back
    r.in.view = held(true);
    r.at(200);
    r.at(250);
    r.in.quick.open = true;
    r.in.quick.options = {{sw::Row::brake, 0, "Brakes", "Back to normal"}};
    check(is(r.at(251), Form::card, Tint::green, "BBW fault", "Safe") && r.s.model().quick.options.size() == 1);
}

// --- the drawing (draw.cpp) ---------------------------------------------------------------------------------------
std::filesystem::path addon_dir()
{
    wchar_t buf[MAX_PATH * 4] = {};
    GetModuleFileNameW(nullptr, buf, (DWORD)std::size(buf));
    return std::filesystem::path(buf).parent_path().parent_path().parent_path();
}

const Ttf &face(sw::Face f)
{
    static const Ttf medium((addon_dir() / "data" / "fonts" / "BarlowSemiCondensed-Medium.ttf").string());
    static const Ttf semibold((addon_dir() / "data" / "fonts" / "BarlowSemiCondensed-SemiBold.ttf").string());
    return f == sw::Face::medium ? medium : semibold;
}

// Records what is drawn, with the letters' real widths.
struct FakeCanvas : sw::Canvas {
    struct Box {
        float x, y, w, h;
        uint32_t rgba;
    };
    struct Word {
        float x, y, px, w;
        std::string s;
        uint32_t rgba;
    };
    std::vector<Box> rounds, rects, clips;
    std::vector<Word> words;
    int lines = 0, open = 0, missing = 0, outlines = 0;
    float x0 = 1e9f, y0 = 1e9f, x1 = -1e9f, y1 = -1e9f; // everything drawn, cut by the clip
    void grow(float x, float y, float w, float h)
    {
        if (!clips.empty() && open > 0) {
            const Box &k = clips.back();
            const float ax = std::max(x, k.x), ay = std::max(y, k.y), bx = std::min(x + w, k.x + k.w), by = std::min(y + h, k.y + k.h);
            if (bx <= ax || by <= ay) return;
            x = ax, y = ay, w = bx - ax, h = by - ay;
        }
        x0 = std::min(x0, x), y0 = std::min(y0, y), x1 = std::max(x1, x + w), y1 = std::max(y1, y + h);
    }
    void round_rect(float x, float y, float w, float h, float, uint32_t c) override { rounds.push_back({x, y, w, h, c}), grow(x, y, w, h); }
    void rect(float x, float y, float w, float h, uint32_t c) override { rects.push_back({x, y, w, h, c}), grow(x, y, w, h); }
    void line(const float *xy, int n, float t, uint32_t, bool) override
    {
        lines++;
        for (int i = 0; i < n; ++i) grow(xy[2 * i] - t / 2, xy[2 * i + 1] - t / 2, t, t);
    }
    void outline(float x, float y, float w, float h, float, float, uint32_t c) override { outlines += c >> 8 == 0xFFB000, grow(x, y, w, h); }
    void text(float x, float y, float px, sw::Face f, uint32_t c, std::string_view s, int align) override
    {
        const float w = text_width(px, f, s);
        words.push_back({align > 0 ? x - w : x, y, px, w, std::string(s), c});
        grow(words.back().x, y, w, px);
    }
    float text_width(float px, sw::Face f, std::string_view s) override { return px * face(f).width(s, &missing); }
    void clip(float x, float y, float w, float h) override { clips.push_back({x, y, w, h, 0}), open++; }
    void unclip() override { open--; }
};

bool about(float a, float b, float e = 0.05f) { return std::fabs(a - b) <= e; }

sw::Frame slot(float sw_, float sh, float x = 0.02f, float y = 0.46f, float scale = 1)
{
    const float u = std::min(sw_ / 1920, sh / 1080) * scale;
    return {x * sw_, y * sh, 300 * u, 66 * u, 1, sw_, sh};
}

ScreenModel card_model()
{
    Rig r;
    r.at(0);
    r.in.view = failing(2);
    return r.at(10);
}

ScreenModel pill_model()
{
    Rig r;
    r.at(0);
    r.in.view = failing(2);
    r.at(10);
    return r.at(100);
}

// The settled picture of a model.
FakeCanvas settled(const ScreenModel &m, const sw::Frame &f)
{
    sw::Painter p;
    FakeCanvas first, c;
    p.paint(first, f, m, 0);
    p.paint(c, f, m, 10);
    return c;
}

void size_tests()
{
    check(face(sw::Face::medium).ok && face(sw::Face::semibold).ok);
    for (const auto &[w, h] : {std::pair{1920.f, 1080.f}, {2560.f, 1440.f}, {3840.f, 2160.f}, {3440.f, 1440.f}}) {
        const float u = std::min(w / 1920, h / 1080);
        const sw::Frame f = slot(w, h);
        FakeCanvas c = settled(card_model(), f);
        if (check(!c.rounds.empty()), c.rounds.empty()) return;
        check(about(c.rounds[0].w, 300 * u) && about(c.rounds[0].h, 66 * u));
        check(about(c.rounds[0].x, f.x) && about(c.rounds[0].y, f.y));
        check((c.rounds[0].rgba & 0xFF) == 235 && c.rounds[0].rgba >> 8 == 0x111315); // 92 %
        bool name = false, line = false;
        for (const auto &t : c.words) name |= t.s == "BBW fault" && about(t.px, 18 * u), line |= about(t.px, 15 * u);
        check(name && line);
        c = settled(pill_model(), f);
        check(about(c.rounds[0].w, 176 * u) && about(c.rounds[0].h, 34 * u) && about(c.rounds[0].x, f.x));
        check(c.open == 0);
    }
    // the slot on the right half: the pill at its right edge; the editor's scale counts
    const sw::Frame right = slot(1920, 1080, 0.7f, 0.46f, 1.5f);
    const FakeCanvas c = settled(pill_model(), right);
    check(about(c.rounds[0].w, 264) && about(c.rounds[0].x + c.rounds[0].w, right.x + right.w));
    // the bar: one segment per stage, the lit ones in the tint
    const FakeCanvas bar = settled(card_model(), slot(1920, 1080));
    int lit = 0, dark = 0;
    for (const auto &b : bar.rects) lit += b.rgba == 0xFFB000FF, dark += b.rgba == 0x3A3F45FF;
    check(lit == 2 && dark == 2);
    // the slot's opacity reaches everything
    sw::Frame half = slot(1920, 1080);
    half.opacity = 0.5f;
    for (const auto &t : settled(card_model(), half).words) check(about(float(t.rgba & 0xFF), 127.5f, 1));
}

void motion_tests()
{
    const sw::Frame f = slot(1920, 1080);
    sw::Painter p;
    auto size = [&](const ScreenModel &m, double t) {
        FakeCanvas c;
        p.paint(c, f, m, t);
        return c.rounds.empty() ? std::pair{0.f, 0.f} : std::pair{c.rounds[0].w, c.rounds[0].h};
    };
    size(card_model(), 0);
    check(about(size(card_model(), 1).first, 300));
    size(pill_model(), 2);
    const auto mid = size(pill_model(), 2.1);
    check(mid.first > 177 && mid.first < 299 && mid.second > 35 && mid.second < 65);
    check(about(size(pill_model(), 2.201).first, 176) && about(size(pill_model(), 2.3).second, 34));
    // turning back half way starts from where it is, without a jump
    size(card_model(), 3);
    const float a = size(card_model(), 3.1).first;
    const float b = size(pill_model(), 3.1).first;
    check(about(a, b, 0.5f));
    // to nothing: it fades, and then nothing at all is drawn
    size(pill_model(), 5);
    FakeCanvas fade, gone;
    p.paint(fade, f, ScreenModel{}, 6);
    p.paint(fade, f, ScreenModel{}, 6.1);
    check(!fade.rounds.empty() && (fade.rounds.back().rgba & 0xFF) < 200);
    p.paint(gone, f, ScreenModel{}, 6.21);
    check(gone.rounds.empty() && gone.words.empty() && gone.rects.empty() && gone.lines == 0);
    // a clock that goes back does not break it
    check(about(size(card_model(), 1).first, 300, 300) && about(size(card_model(), 1.5).first, 300));
}

// Everything stays inside its own box, and the box inside the screen.
void inside_tests()
{
    const Icon icons[] = {Icon::strat, Icon::brake, Icon::energy, Icon::ecu, Icon::cooling, Icon::aero, Icon::rival, Icon::check, Icon::mark};
    for (Icon i : icons) {
        FakeCanvas c;
        sw::draw_icon(c, i, 100, 100, 20, 0xffffffff);
        check(c.lines > 0 && c.x0 >= 100 && c.y0 >= 100 && c.x1 <= 120 && c.y1 <= 120);
    }
    for (const ScreenModel &m : {card_model(), pill_model()}) {
        const FakeCanvas c = settled(m, slot(1920, 1080));
        const auto &b = c.rounds[0];
        check(c.x0 >= b.x - 0.01f && c.y0 >= b.y - 0.01f && c.x1 <= b.x + b.w + 0.01f && c.y1 <= b.y + b.h + 0.01f);
    }
    // a slot dragged against the edge: the whole box stays on the screen
    for (const sw::Frame &f : {slot(1920, 1080, 0.95f, 0.98f), slot(1920, 1080, -0.05f, -0.05f)}) {
        const auto b = settled(card_model(), f).rounds[0];
        check(b.x >= 0 && b.y >= 0 && b.x + b.w <= 1920.01f && b.y + b.h <= 1080.01f);
    }
}

// The quick fix's options under the card.
void quick_draw_tests()
{
    {
        // a sign's edge is drawn, in amber
        ScreenModel m = card_model();
        const int plain = settled(m, slot(1920, 1080)).outlines;
        m.edge = true;
        check(plain == 0 && settled(m, slot(1920, 1080)).outlines == 1);
    }
    Rig r;
    r.at(0);
    r.in.view = failing(2);
    r.at(10);
    r.in.quick = {true, kThree, -1, 0};
    const ScreenModel open = r.at(11);
    FakeCanvas c = settled(open, slot(1920, 1080));
    const float top = 0.46f * 1080;
    check(about(c.rounds[0].w, 300) && about(c.rounds[0].h, 66 + 3 * 28 + 3) && about(c.rounds[0].y, top));
    int rows = 0;
    for (const auto &t : c.words)
        for (const QuickOption &o : kThree) rows += t.s == o.right && t.y > top + 66;
    check(rows == 3);
    check(c.x1 <= 0.02f * 1920 + 300.01f && c.y1 <= top + 153.01f);
    // the marked one is lit, and the bar under them grows
    r.in.quick.marked = 1;
    r.in.quick.progress = 0.5f;
    const FakeCanvas lit = settled(r.at(11.5), slot(1920, 1080));
    int amber = 0;
    for (const auto &t : lit.words) amber += t.s == "Cool" && t.rgba >> 8 == 0xFFB000;
    check(amber == 1);
    bool bar = false;
    for (const auto &b : lit.rects) bar |= about(b.h, 3) && about(b.w, 150) && b.rgba >> 8 == 0xFFB000;
    check(bar);
    // a tried one is struck through
    r.in.quick.options[0].used = true;
    const FakeCanvas used = settled(r.at(11.6), slot(1920, 1080));
    check(used.lines == lit.lines + 1);
    // the slot on the lower half: the card stays where it is and the options open upwards, all on the screen
    const sw::Frame low = slot(1920, 1080, 0.02f, 0.9f);
    c = settled(open, low);
    check(about(c.rounds[0].y + c.rounds[0].h, low.y + 66) && c.y0 >= 0 && c.y1 <= 1080);
    for (const auto &t : c.words)
        if (t.s == "BBW fault") check(t.y > low.y && t.y < low.y + 66);
    check(about(settled(card_model(), low).rounds[0].y, low.y));
}

// No text of the real data is wider than its place, whatever the fault, the era and the hint level.
void width_tests()
{
    std::vector<std::string> texts, errors;
    auto read = [&](const std::filesystem::path &p) {
        std::ifstream in(p, std::ios::binary);
        std::ostringstream ss;
        ss << in.rdbuf();
        texts.push_back(ss.str());
    };
    read(addon_dir() / "data" / "eras.json");
    for (const auto &e : std::filesystem::directory_iterator(addon_dir() / "data" / "faults")) read(e.path());
    std::vector<std::string_view> views(texts.begin(), texts.end());
    const sw::Data d = sw::load(views, errors);
    check(errors.empty() && d.faults.size() == 24 && d.eras.size() == 8);
    const float room = sw::kCardW - sw::kBlockW - 24; // the card's text column
    int missing = 0, bad = 0;
    auto wide = [&](float px, sw::Face f, const std::string &s) { return px * face(f).width(s, &missing); };
    auto line = [&](const std::string &s) {
        if (wide(15, sw::Face::medium, s) > room - 2) std::printf("  ancho: %s\n", s.c_str()), bad++;
    };
    for (const char *s : {"Keep it there until it is safe", "Too late, live with it", "Fixed in 12 laps, 14 wrong, asked",
                          "Hold the button for a second", "Press it to fix a fault", "Keep it there for now", "Press your quick fix button", "Switchboard MFD: Cooling Max", "Fixed on the same lap, 2 wrong, asked", "Out of the race, 12 wrong, asked", "3 faults, 12 unrelated changes"}) line(s);
    for (const sw::Fault &f : d.faults) {
        for (const char *right : {"4 laps", "3 sectors", "No fix", "Retired", "Fixed", "Safe", "Watch", "Holding", "Avoided"})
            if (wide(18, sw::Face::semibold, f.title) + 10 + wide(18, sw::Face::semibold, right) > room)
                std::printf("  ancho: %s / %s\n", f.title.c_str(), right), bad++;
        for (const char *right : {"1 lap", "No fix", "Fixed", "Safe", "Fix it"})
            if (wide(18, sw::Face::semibold, "Practice: " + f.title) + 6 + wide(18, sw::Face::semibold, right) > room)
                std::printf("  ancho: Practice: %s / %s\n", f.title.c_str(), right), bad++;
        for (const sb::Era e : f.eras)
            line("The fix was " + std::string(sw::row_label(f.row)) + " " + sw::value_label(sw::find_era(d, e)->rows[(int)f.row][f.fix_value]));
        line(f.hint_short);
        if (f.warning) line(f.warning->brief);
        for (const sw::Stage &s : f.stages) line(s.brief);
        for (const sb::Era e : f.eras)
            line(std::string(sw::row_label(f.row)) + ": " + sw::value_label(sw::find_era(d, e)->rows[(int)f.row][f.fix_value]));
        // the pill keeps its 176 for every fault in laps
        for (const char *right : {"4 laps", "No fix", "Fixed", "Watch"})
            if (wide(16, sw::Face::semibold, f.tag) + 8 + wide(16, sw::Face::semibold, right) > sw::kPillW - sw::kBlockW - 22)
                std::printf("  ancho: %s / %s\n", f.tag.c_str(), right), bad++;
    }
    // the options: every row's name and every value of every era
    for (const sw::EraData &e : d.eras)
        for (int row = int(sw::Row::strat); row <= int(sw::Row::aero); ++row) {
            if (wide(16, sw::Face::semibold, sw::row_label(sw::Row(row))) > sw::kQuickRight - 6) bad++;
            if (wide(16, sw::Face::semibold, "Back to normal") > room - sw::kQuickRight - 2) bad++;
            for (const std::string &v : e.rows[row])
                if (wide(16, sw::Face::semibold, sw::value_label(v)) > room - sw::kQuickRight - 2)
                    std::printf("  ancho: %s\n", v.c_str()), bad++;
        }
    check(bad == 0);
    check(missing == 0);
    // the pill grows for the addon's own words, and they stay apart
    for (const char *right : {"Ready", "Online: off", "No faults", "Limited", "Practice only", "No Fuel flow", "Not this car"}) {
        ScreenModel m;
        m.form = Form::pill;
        m.title = "Switchboard";
        m.right = right;
        const FakeCanvas c = settled(m, slot(1920, 1080));
        check(c.rounds[0].w >= 176 && c.rounds[0].w <= 235 && c.missing == 0);
        check(c.words.size() == 2 && c.words[0].x + c.words[0].w + 7.9f <= c.words[1].x);
    }
}
} // namespace

int main()
{
    size_tests();
    motion_tests();
    inside_tests();
    quick_draw_tests();
    tap_tests();
    wheel_tests();
    saved_tests();
    stick_tests();
    next_saved_tests();
    first_race_screen_tests();
    warning_screen_tests();
    practice_screen_tests();
    quick_screen_tests();
    width_tests();
    start_tests();
    fault_tests();
    fixed_tests();
    words_tests();
    rival_tests();
    off_tests();
    pause_tests();
    std::printf("screen_test: %d fallos\n", failures);
    return failures ? 1 : 0;
}
