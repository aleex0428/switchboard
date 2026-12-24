// What SWITCHBOARD shows on the screen, and for how long. Pure C++ (no Swofty SDK): Game feeds it the engine's view and
// the session's clock, draw.cpp paints the ScreenModel it answers with.
//
// Three forms: a card (300 x 66 at 1080p) when something happens, a pill (176 x 34) while there is still something to
// know, and nothing when all is well. The table, first match first:
//   your fault   card amber 8 s when it starts (or comes back), 5 s when it gets worse, then the pill;
//                card red for as long as it lasts at its last chance; card red 6 s once past saving, then the pill;
//   a sign       card grey with an amber edge 5 s, then the pill "Watch"; with the fix on, green, "Holding", 4 s;
//   fixed        card green 4 s, then the pill; safe: card green 6 s, then the pill "Set to normal" until it is done;
//   a rival      pill grey 5 s, only with nothing of yours on (one that comes meanwhile is lost);
//   the addon    pill grey: "Ready" 4 s as the run starts, "Limited" or why it is off 6 s;
//   all well     nothing, or the pill "OK" with the Always show setting.
// Times are session seconds (ScreenInput::now), so a pause stops them.
#pragma once
#include <string>

#include "engine.hpp"
#include "quickfix.hpp"

namespace sw {

enum class WidgetMode { none, off, on }; // none: no session (or not started yet); off: the engine is off; on: running

enum class Form { none, pill, card };
enum class Tint { grey, amber, red, green };
enum class Icon { strat, brake, energy, ecu, cooling, aero, rival, check, mark }; // mark: the addon's own

struct ScreenModel {
    Form form = Form::none;
    Tint tint = Tint::grey;
    Icon icon = Icon::mark;
    std::string title; // the fault's name; on the pill, its tag
    std::string right; // "2 laps", "1 sector", "No fix", "Fixed", "Safe"
    std::string line;  // the card's second line
    int stage = 0, stages = 0; // the card's bar; 0: none
    bool edge = false;         // an amber edge: a sign, the fault is not there yet
    QuickView quick;           // the quick fix's options, under the card
    bool operator==(const ScreenModel &) const = default;
};

struct ScreenInput {
    WidgetMode mode = WidgetMode::none;
    std::string off_reason; // mode off: multiplayer | practice | no_player | no_data
    bool reduced = false;   // no effects on the car
    bool always = false;    // the Always show the screen setting
    bool quiet = false;     // free practice: no "Ready" and no "OK"
    std::string note;       // a word of the addon's ("No KERS"), 5 s from note_at
    double note_at = -1;
    EngineView view;
    QuickView quick;
    std::string rival_title, rival_right; // the latest rival's trouble: "VER issue", "−0.8 s"
    double rival_at = -1;                 // the session time it came
    double now = 0;                       // session seconds, without the pauses
};

Icon row_icon(Row r);
const char *form_name(Form f);
const char *tint_name(Tint t);

// The card while the wheel's button is being learnt, and after it: learnt or given up.
enum class Learn { waiting, saved, timeout };
ScreenModel learn_card(Learn l);

class Screen {
public:
    static constexpr double kReady = 4, kNotice = 6, kNew = 8, kWorse = 5, kNoFix = 6, kFixed = 4, kSafe = 6, kRival = 5, kSign = 5, kNote = 5;
    void reset(); // the session is over
    void update(const ScreenInput &in);
    const ScreenModel &model() const { return model_; }

private:
    ScreenModel model_;
    EngineView prev_;
    bool started_ = false, reduced_told_ = false;
    double card_until_ = 0, notice_until_ = 0, rival_until_ = 0, rival_seen_ = -1, note_seen_ = -1;
    std::string notice_;
};

} // namespace sw
