// The end of a race, sprint or qualifying: what the screen shows of its debrief and the popup's text. Pure C++.
//
// With a fault of the player's: a card with the summary (the score, and a bar with a lit part for every ten points),
// then one per fault, turning over for 20 s of REAL time (the session's clock has stopped by then), and a popup with
// the same and a little more. With none there is nothing to score: only the pill "No faults", 5 s, and no popup.
#pragma once
#include <string>
#include <vector>

#include "engine.hpp"
#include "screen.hpp"

namespace sw {

struct DebriefCard {
    std::vector<ScreenModel> pages;
    double seconds = 0;
    bool popup = false;
    std::string title, text; // the popup's
};

DebriefCard debrief_card(const Debrief &d);
// The page to draw `elapsed` real seconds after the card appeared; -1: none (it is over, or there is no card).
int debrief_page(const DebriefCard &c, double elapsed);

} // namespace sw
