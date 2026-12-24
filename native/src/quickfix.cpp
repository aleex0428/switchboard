#include "quickfix.hpp"

#include <algorithm>
#include <bit>

namespace sw {

namespace {

// The same choices, whatever has been tried of them.
bool same(const std::vector<QuickOption> &a, const std::vector<QuickOption> &b)
{
    return std::equal(a.begin(), a.end(), b.begin(), b.end(),
                      [](const QuickOption &x, const QuickOption &y) { return x.row == y.row && x.value == y.value; });
}

} // namespace

void QuickFix::close() { *this = QuickFix{}; }

void QuickFix::tap(double now, const std::vector<QuickOption> &options)
{
    if (options.empty() || (open_ && !same(options, options_))) return close();
    if (open_ && now - last_ < kBounce) return;
    options_ = options;
    if (!open_) {
        open_ = true;
        marked_ = -1;
    } else {
        do ++marked_;
        while (marked_ < int(options_.size()) && options_[marked_].used);
        if (marked_ >= int(options_.size())) marked_ = -1;
    }
    last_ = now;
}

std::optional<QuickOption> QuickFix::frame(double now, const std::vector<QuickOption> &options)
{
    if (!open_) return std::nullopt;
    if (options.empty() || !same(options, options_)) {
        close();
        return std::nullopt;
    }
    options_ = options;
    if (now - last_ < (marked_ < 0 ? kClose : kApply)) return std::nullopt;
    std::optional<QuickOption> chosen;
    if (marked_ >= 0 && !options_[marked_].used) chosen = options_[marked_];
    close();
    return chosen;
}

QuickView QuickFix::view(double now) const
{
    QuickView v;
    if (!open_) return v;
    v.open = true;
    v.options = options_;
    v.marked = marked_;
    if (marked_ >= 0) v.progress = float(std::clamp((now - last_) / kApply, 0.0, 1.0));
    return v;
}

bool by_stick(Dpad d, float x, float y)
{
    constexpr float kFrom = 0.4f; // the overlay counts it from half way
    switch (d) {
    case Dpad::left: return x <= -kFrom;
    case Dpad::right: return x >= kFrom;
    case Dpad::up:
    case Dpad::down: return y >= kFrom || y <= -kFrom;
    default: return false;
    }
}

void WheelLearn::start(double now)
{
    *this = WheelLearn{};
    on_ = true;
    t0_ = now;
}

std::optional<int> WheelLearn::frame(uint32_t held, double now)
{
    if (!on_) return std::nullopt;
    ignore_ = first_ ? held : ignore_ & held; // what was down as it started, until it is let go
    first_ = false;
    const uint32_t down = held & ~ignore_;
    const uint32_t one = std::has_single_bit(down) ? down : 0;
    if (one != one_) {
        one_ = one;
        since_ = now;
    }
    if (one_ && now - since_ >= kHold) {
        on_ = false;
        return std::countr_zero(one_);
    }
    if (now - t0_ >= kGiveUp) on_ = false;
    return std::nullopt;
}

} // namespace sw
