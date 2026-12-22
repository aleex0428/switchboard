// SWITCHBOARD's steering-wheel screen: what the widget shows, as pure C++ (no Swofty SDK), so the host tests check it.
// plugin.cpp paints a WidgetModel with the overlay inside the "switchboard" hud.slot; Game builds the model.
//
// The look: an F1 steering-wheel LCD. Black glass, a row of 10 LEDs on top, three lines of 5x7 dot-matrix characters
// drawn with rectangles (no game fonts), in amber and green.
//
//   [ LED LED LED LED LED LED LED LED LED LED ]   green: no fault; amber: the fault's stages before the last, filling
//   ENGINE TEMP                       2 LAPS          from the left as it gets worse; red (blinking): its last stage;
//   WATER TEMP IS CLIMBING, 125 DEGREES               blue (the two on the right): a rival's notice, 6 s
//   ISSUE · VER · -0.8 S/LAP                         line 3: REDUCED MODE (fixed) > the rival notice > the message
//
// Text. Every string the model holds went through lcd_text(): upper case, and only characters with a glyph (glyph()).
// Columns count characters (UTF-8 code points: "·" is one column).
#pragma once
#include <array>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include "engine.hpp"

namespace sw {

// The widget's hud.slot (hud/slots.json must say the same; plugin_test checks it). The default box sits on the left
// edge below the game's timing tower, above the bottom-left corner and clear of the dial and the MFD on the right.
inline constexpr const char *kSlotId = "switchboard";
inline constexpr const char *kSlotName = "SWITCHBOARD";
inline constexpr float kSlotRect[4] = {0.02f, 0.46f, 0.27f, 0.10f};
inline constexpr const char *kSlotAnchor = "left";

inline constexpr int kLeds = 10;
inline constexpr int kCols = 28;           // characters per line (paint sizes the dots to fit them)
inline constexpr double kNoticeSeconds = 6; // a rival's notice stays this long (session time)
inline constexpr double kPageSeconds = 3;   // a message longer than its lines shows page by page, this long each

enum class Led : uint8_t { off, green, amber, red, blue };
enum class Ink : uint8_t { green, amber };

// What the game layer knows besides the engine's view.
enum class WidgetMode { none, off, on }; // none: no session (or not started yet); off: the engine is off; on: running
struct WidgetInput {
    WidgetMode mode = WidgetMode::none;
    std::string off_reason; // mode off: multiplayer | practice | no_player | no_data
    bool reduced = false;   // cars::live unavailable: no effects on the car
    std::string notice;     // the latest rival notice (Act::rival_notice's text), empty if none
    double notice_at = -1;  // the session time it arrived
    double now = 0;         // the session time now
};

struct WidgetModel {
    bool visible = false;
    std::array<Led, kLeds> leds{};
    bool blink = false;     // the red LEDs blink (the fault's last stage)
    std::string title;      // line 1, left
    Ink title_ink = Ink::green;
    std::string right;      // line 1, right: "2 LAPS", "1 SECTOR", "NO FIX", "FIXED", "SAFE"
    Ink right_ink = Ink::amber;
    std::string message;    // the engineer's line (or why the widget is off), wrapped over the free lines
    std::string rival;      // the rival notice while it lasts
    bool reduced = false;   // "REDUCED MODE" on line 3

    bool operator==(const WidgetModel &) const = default;
};

WidgetModel model(const EngineView &view, const WidgetInput &in);
// What the editor shows while the player places the slot: every LED colour and a sample of each line.
WidgetModel preview_model();

struct LcdLine {
    std::string left;
    Ink left_ink = Ink::green;
    std::string right; // drawn right-aligned
    Ink right_ink = Ink::amber;
    bool operator==(const LcdLine &) const = default;
};
// The three text lines for `cols` columns at time `t` (seconds, any clock: only the message pages use it).
std::array<LcdLine, 3> layout(const WidgetModel &m, int cols, double t);

// Text for the LCD: upper case; accents dropped; −, –, — and _ ~ as '-', → as '>', • * as '·', ; as ',', " ` as ',
// [ { as (, ] } as ), | \ as /, tabs and line breaks as spaces; anything else '?'. Every code point it returns has a
// glyph.
std::string lcd_text(std::string_view utf8);
std::vector<uint32_t> codepoints(std::string_view utf8); // UTF-8 decoding; a bad byte is U+FFFD
int columns(std::string_view utf8);                      // code points
std::string cut(std::string_view utf8, int cols);       // the first `cols` code points
// Word wrap on spaces to lines of at most `cols` code points; a longer word is cut across lines.
std::vector<std::string> wrap(std::string_view utf8, int cols);

// The 5x7 glyph of a code point: 7 rows, top first, bit 4 the leftmost dot; nullptr if there is none.
const uint8_t *glyph(uint32_t cp);
const std::vector<uint32_t> &glyph_set(); // every code point with a glyph

// ---- the debrief card -------------------------------------------------------------------------------------------
// At the end of a race, sprint or qualifying the engine ran in, the same LCD shows a card for kDebriefSeconds of REAL
// time (the session clock has stopped by then): page 0 the summary and the score, then one page per fault. Pages
// rotate every kDebriefPageSeconds (less when there are many, so each gets its turn inside the 20 s).
//
//   SESSION DEBRIEF                     CLEAN RUN                       ENGINE TEMP                  1/2
//   MECHANICAL SENSE 65                 MECHANICAL SENSE 100            FIXED IN 3 LAPS            ASKED
//   1 FAULT · 2 UNRELATED               NOTHING TO FIX                  WRONG 1 · COST 1 LAP
//
// Outcomes: FIXED IN <n> LAP(S) | FIXED SAME LAP | IN BOX | RETIRED | UNFIXED. The LEDs are a score meter (one per ten
// points, at least one; green from 80, amber from 50, red below).
inline constexpr double kDebriefSeconds = 20;
inline constexpr double kDebriefPageSeconds = 4;

struct DebriefPage {
    std::array<LcdLine, 3> lines{};
    bool operator==(const DebriefPage &) const = default;
};
struct DebriefModel {
    bool show = false;
    std::array<Led, kLeds> leds{};
    std::vector<DebriefPage> pages;
    std::string title; // popup title
    std::string text;  // popup body: the pages' lines, a blank line between pages
};
DebriefModel debrief_model(const Debrief &d);
// The page to draw `elapsed` real seconds after the card appeared (0 when there are no pages).
int debrief_page(const DebriefModel &m, double elapsed);
inline bool debrief_live(double elapsed) { return elapsed >= 0 && elapsed < kDebriefSeconds; }

// Where the card goes (Ruling 10): always a popup with the same text (proven in game), and also onto the widget when it
// was visible at its last paint (whether the slot still paints after session.end is only known in Task 11). Nowhere
// when there is no card.
struct DebriefWhere {
    bool widget = false, popup = false;
    bool operator==(const DebriefWhere &) const = default;
};
DebriefWhere debrief_where(bool has_card, bool widget_visible);

} // namespace sw
