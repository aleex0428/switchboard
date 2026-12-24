#include "debrief.hpp"

#include <algorithm>
#include <cmath>

namespace sw {

namespace {

constexpr double kCardSeconds = 20, kPageSeconds = 4, kCleanSeconds = 5;

std::string count(int n, const char *one, const char *many) { return std::to_string(n) + " " + (n == 1 ? one : many); }

std::string outcome(const Debrief::Item &it)
{
    std::string s = it.avoided           ? "Avoided"
                    : it.retired         ? "Out of the race"
                    : it.in_box          ? "Fixed in the box"
                    : it.laps_to_fix < 0 ? "Not fixed"
                    : it.laps_to_fix == 0 ? "Fixed on the same lap"
                                          : "Fixed in " + count(it.laps_to_fix, "lap", "laps");
    if (it.wrong > 0) s += ", " + std::to_string(it.wrong) + " wrong";
    if (it.asked) s += ", asked";
    return s;
}

} // namespace

DebriefCard debrief_card(const Debrief &d)
{
    DebriefCard c;
    if (d.items.empty()) {
        ScreenModel m;
        m.form = Form::pill;
        m.title = "Switchboard";
        m.right = "No faults";
        c.pages.push_back(m);
        c.seconds = kCleanSeconds;
        return c;
    }
    const int score = std::clamp(d.score, 0, 100);
    ScreenModel sum;
    sum.form = Form::card;
    sum.tint = score >= 80 ? Tint::green : score >= 50 ? Tint::amber : Tint::red;
    sum.title = "Session debrief";
    sum.right = std::to_string(score) + "/100";
    sum.line = count(int(d.items.size()), "fault", "faults");
    if (d.unrelated_touches > 0) sum.line += ", " + count(d.unrelated_touches, "unrelated change", "unrelated changes");
    sum.stage = std::clamp((score + 5) / 10, 1, 10);
    sum.stages = 10;
    c.pages.push_back(sum);
    c.title = "SWITCHBOARD debrief";
    c.text = "Mechanical sense " + sum.right + "\n" + sum.line;
    for (size_t i = 0; i < d.items.size(); ++i) {
        const Debrief::Item &it = d.items[i];
        ScreenModel m;
        m.form = Form::card;
        m.icon = row_icon(it.row);
        m.tint = it.retired || (it.laps_to_fix < 0 && !it.in_box) ? Tint::red : it.wrong > 0 ? Tint::amber : Tint::green;
        m.title = it.title;
        m.right = std::to_string(i + 1) + "/" + std::to_string(d.items.size());
        m.line = outcome(it);
        c.pages.push_back(m);
        c.text += "\n\n" + m.title + "\n" + m.line;
        if (it.cost_laps_after_safe > 0) c.text += "\n" + count(it.cost_laps_after_safe, "lap", "laps") + " late back to normal";
    }
    c.seconds = kCardSeconds;
    c.popup = true;
    return c;
}

int debrief_page(const DebriefCard &c, double elapsed)
{
    const int n = int(c.pages.size());
    if (n == 0 || elapsed < 0 || elapsed >= c.seconds) return -1;
    const double per = std::min(kPageSeconds, c.seconds / n);
    return n == 1 ? 0 : int(std::floor(elapsed / per)) % n;
}

} // namespace sw
