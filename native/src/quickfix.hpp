// The quick fix: one button instead of the MFD page. Pure C++; the engine says which options there are
// (Engine::quick_options), Game applies the one chosen.
//
// The first tap only opens the options, with none marked: a stray tap never changes the car. Each later tap marks the
// next one that has not been tried (after the last, none again). A marked option is applied once kApply seconds pass
// without a tap, as the MFD's rows settle; with none marked they close after kClose. If the options change under it
// (the fault got fixed, ended, or an ASK made the hint clearer) it closes and applies nothing.
#pragma once
#include <cstdint>
#include <optional>
#include <vector>

#include "engine.hpp"

namespace sw {

struct QuickView { // what the screen draws of it
    bool open = false;
    std::vector<QuickOption> options;
    int marked = -1;    // -1: none
    float progress = 0; // 0-1, towards applying the marked one
    bool operator==(const QuickView &) const = default;
};

class QuickFix {
public:
    static constexpr double kClose = 2.0, kApply = 1.5;
    static constexpr double kBounce = 0.06; // two presses this close are one (a pad can be read through two APIs)
    void tap(double now, const std::vector<QuickOption> &options);
    // Every frame, with the options as they are now: the option to apply, once.
    std::optional<QuickOption> frame(double now, const std::vector<QuickOption> &options);
    void close();
    bool open() const { return open_; }
    QuickView view(double now) const;

private:
    bool open_ = false;
    std::vector<QuickOption> options_;
    int marked_ = -1;
    double last_ = -1;
};

// The pad's left stick past half way also holds its d-pad (the overlay's rule), so steering would press a d-pad button.
// by_stick: a press of that direction with the stick there (x, y in -1..1, right positive) is the stick's.
enum class Dpad { none, up, down, left, right };
bool by_stick(Dpad d, float x, float y);

// Learning the wheel's button ("Set wheel button"): the launcher's own key setting takes no wheel, so the player holds
// the button for a second. A paddle or a tap does not count, nor a button already down when it starts, nor two at once.
class WheelLearn {
public:
    static constexpr double kHold = 1.0, kGiveUp = 15.0;
    void start(double now);
    bool on() const { return on_; } // false again once it is learnt, or given up
    // Every frame with the buttons held (bit n: button n): the button learnt, once.
    std::optional<int> frame(uint32_t held, double now);

private:
    bool on_ = false, first_ = true;
    uint32_t ignore_ = 0, one_ = 0;
    double t0_ = 0, since_ = 0;
};

} // namespace sw
