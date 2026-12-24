#include "screen.hpp"

namespace sw {

namespace {

std::string countdown(int left, bool sectors)
{
    const char *unit = sectors ? (left == 1 ? " sector" : " sectors") : (left == 1 ? " lap" : " laps");
    return std::to_string(left) + unit;
}

// Why the addon is off, for the pill; nullptr: nothing to say (practice, time trial).
const char *off_text(const std::string &reason)
{
    if (reason == "multiplayer") return "Online: off";
    if (reason == "no_data") return "No data";
    if (reason == "no_player") return "No car";
    return nullptr;
}

ScreenModel addon_pill(const std::string &right)
{
    ScreenModel m;
    m.form = Form::pill;
    m.title = "Switchboard";
    m.right = right;
    return m;
}

} // namespace

Icon row_icon(Row r)
{
    switch (r) {
    case Row::strat: return Icon::strat;
    case Row::brake: return Icon::brake;
    case Row::energy: return Icon::energy;
    case Row::ecu: return Icon::ecu;
    case Row::cooling: return Icon::cooling;
    case Row::aero: return Icon::aero;
    default: return Icon::mark;
    }
}

const char *form_name(Form f) { return f == Form::card ? "card" : f == Form::pill ? "pill" : "none"; }

const char *tint_name(Tint t)
{
    return t == Tint::amber ? "amber" : t == Tint::red ? "red" : t == Tint::green ? "green" : "grey";
}

ScreenModel learn_card(Learn l)
{
    ScreenModel m;
    m.form = Form::card;
    m.icon = l == Learn::saved ? Icon::check : Icon::mark;
    m.tint = l == Learn::waiting ? Tint::amber : l == Learn::saved ? Tint::green : Tint::grey;
    m.title = "Wheel button";
    m.right = l == Learn::waiting ? "" : l == Learn::saved ? "Saved" : "Not set";
    m.line = l == Learn::waiting ? "Hold the button for a second"
             : l == Learn::saved ? "Press it to fix a fault"
                                 : "Nothing was held, try again";
    return m;
}

void Screen::reset() { *this = Screen{}; }

void Screen::update(const ScreenInput &in)
{
    if (in.mode == WidgetMode::none) {
        reset();
        return;
    }
    const EngineView &v = in.view;
    const double now = in.now;
    const bool mine = in.mode == WidgetMode::on && !v.title.empty();

    // what the addon says about itself: as the run starts, and when that changes
    auto tell = [&](const std::string &text, double seconds) {
        notice_ = text;
        notice_until_ = now + seconds;
    };
    if (in.mode == WidgetMode::off) {
        const char *why = off_text(in.off_reason);
        if (why && notice_ != why) tell(why, kNotice);
        if (!why) notice_.clear();
    } else {
        if (in.reduced && !reduced_told_) tell("Limited", kNotice);
        else if (!started_ && !in.quiet) tell("Ready", kReady);
        reduced_told_ = in.reduced;
    }
    started_ = true;

    // what just happened to the player's fault: how long its card stays open
    if (mine) {
        const bool fresh = prev_.title != v.title;
        if (v.warning) {
            if (fresh || !prev_.warning) card_until_ = now + kSign;
            else if (v.holding && !prev_.holding) card_until_ = now + kFixed;
        } else if (v.fault && (fresh || !prev_.fault)) card_until_ = now + kNew;
        else if (v.fault && v.stage != prev_.stage) card_until_ = now + (v.stage >= v.stages ? kNoFix : kWorse);
        else if (!v.fault && v.safe && (fresh || !prev_.safe)) card_until_ = now + kSafe;
        else if (!v.fault && !v.safe && (fresh || prev_.fault)) card_until_ = now + kFixed;
    }
    // a rival's notice: only while nothing of the player's is on; the others are lost
    if (in.rival_at >= 0 && in.rival_at != rival_seen_) {
        rival_seen_ = in.rival_at;
        rival_until_ = mine || in.mode != WidgetMode::on ? 0 : now + kRival;
    }
    if (mine) rival_until_ = 0;
    // a word of the addon's, the same way
    if (in.note_at >= 0 && in.note_at != note_seen_) {
        note_seen_ = in.note_at;
        if (!mine && in.mode == WidgetMode::on) tell(in.note, kNote);
    }
    prev_ = mine ? v : EngineView{};

    ScreenModel m;
    if (mine) {
        const bool over = v.fault && v.stage >= v.stages; // its last stage: past saving, or the car is out
        // the first race's fault does not fold: it explains itself
        m.form = v.last_chance || (v.fault && v.intro) || now < card_until_ ? Form::card : Form::pill;
        m.edge = v.warning && !v.holding;
        m.tint = m.edge ? Tint::grey : !v.fault ? Tint::green : over || v.last_chance ? Tint::red : Tint::amber;
        m.icon = v.fault || v.safe || v.warning ? row_icon(v.row) : Icon::check;
        m.right = v.fault ? (v.left > 0 ? countdown(v.left, v.sectors) : v.no_fix ? "No fix" : v.last_chance ? "Fix it" : "Retired")
                  : v.warning ? (v.holding ? "Holding" : "Watch")
                              : v.safe ? (v.avoided ? "Avoided" : "Safe") : "Fixed";
        if (in.quick.open) m.form = Form::card;
        if (m.form == Form::card) {
            m.title = (v.practice ? "Practice: " : "") + v.title;
            m.line = v.line;
            m.quick = in.quick; // the clue stays in the line: it is what one chooses by
            if (v.fault) m.stage = v.stage, m.stages = v.stages;
        } else if (v.safe) {
            m.title = "Set to normal"; // the icon says which row
            m.right.clear();
        } else {
            m.title = v.tag;
        }
    } else if (now < rival_until_) {
        m.form = Form::pill;
        m.icon = Icon::rival;
        m.title = in.rival_title;
        m.right = in.rival_right;
    } else if (now < notice_until_ && !notice_.empty()) {
        m = addon_pill(notice_);
    } else if (in.always && in.mode == WidgetMode::on && !in.quiet) {
        m = addon_pill(in.reduced ? "Limited" : "OK");
    } else if (in.always && !notice_.empty()) {
        m = addon_pill(notice_);
    }
    model_ = std::move(m);
}

} // namespace sw
