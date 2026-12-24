#include "draw.hpp"

#include <algorithm>
#include <cmath>
#include <string>

namespace sw {

namespace {

// 0xRRGGBB
constexpr uint32_t kGlass = 0x111315, kInk = 0xF4F4F2, kSoft = 0xB9BEC4, kDark = 0x3A3F45;
constexpr uint32_t kAmber = 0xFFB000, kRed = 0xFF4B3E, kGreen = 0x58D68D;
constexpr float kGlassAlpha = 235.0f / 255.0f; // 92 %
constexpr uint32_t kOff = 0x7D848B; // a choice already tried
constexpr float kPillPx = 16, kNamePx = 18, kLinePx = 15;
constexpr float kPillPad = 10, kPillGap = 8, kPillEnd = 12, kCardPad = 12;

uint32_t rgba(uint32_t rgb, float a)
{
    return rgb << 8 | uint32_t(std::lround(std::clamp(a, 0.0f, 1.0f) * 255.0f));
}

uint32_t tint_rgb(Tint t) { return t == Tint::amber ? kAmber : t == Tint::red ? kRed : t == Tint::green ? kGreen : kSoft; }

struct Size {
    float w, h;
};

// The settled size at 1080p.
Size size_of(Canvas &c, const ScreenModel &m)
{
    if (m.form == Form::card)
        return {kCardW, m.quick.open ? kCardH + kQuickH * float(m.quick.options.size()) + kQuickBarH : kCardH};
    float w = kBlockW + kPillPad + c.text_width(kPillPx, Face::semibold, m.title) + kPillEnd;
    if (!m.right.empty()) w += kPillGap + c.text_width(kPillPx, Face::semibold, m.right);
    return {std::max(kPillW, std::ceil(w)), kPillH};
}

// The content of a form in a box at (x, y), u pixels per unit, o its opacity. bw, bh: the box now (it may be moving).
void content(Canvas &c, const ScreenModel &m, float x, float y, float bw, float bh, float u, float o)
{
    const uint32_t tint = tint_rgb(m.tint);
    const uint32_t ink = rgba(kInk, o), accent = rgba(m.edge ? kAmber : tint, o);
    const float icon = 20 * u;
    draw_icon(c, m.icon, x + (kBlockW * u - icon) / 2, y + (bh - icon) / 2, icon, rgba(kGlass, o));
    if (m.form == Form::pill) {
        const float ty = y + (bh - kPillPx * u) / 2;
        c.text(x + (kBlockW + kPillPad) * u, ty, kPillPx * u, Face::semibold, ink, m.title, -1);
        if (!m.right.empty()) c.text(x + bw - kPillEnd * u, ty, kPillPx * u, Face::semibold, accent, m.right, 1);
        return;
    }
    const float tx = x + (kBlockW + kCardPad) * u, end = x + bw - kCardPad * u;
    const float down = m.stages > 0 ? 0 : 4 * u; // no bar: the two lines stand in the middle
    c.text(tx, y + 8 * u + down, kNamePx * u, Face::semibold, ink, m.title, -1);
    if (!m.right.empty()) c.text(end, y + 8 * u + down, kNamePx * u, Face::semibold, accent, m.right, 1);
    c.text(tx, y + 31 * u + down, kLinePx * u, Face::medium, rgba(kSoft, o), m.line, -1);
    if (m.stages <= 0) return;
    const float gap = 3 * u, w = (end - tx - gap * float(m.stages - 1)) / float(m.stages);
    for (int i = 0; i < m.stages; ++i)
        c.rect(tx + float(i) * (w + gap), y + 53 * u, w, 4 * u, rgba(i < m.stage ? tint : kDark, o));
}

// The quick fix's options: a list of rows from (x, y), w wide.
void options(Canvas &c, const QuickView &q, Tint t, float x, float y, float w, float u, float o)
{
    const uint32_t tint = tint_rgb(t);
    const float tx = x + (kBlockW + kCardPad) * u;
    for (size_t i = 0; i < q.options.size(); ++i) {
        const QuickOption &op = q.options[i];
        const float ry = y + float(i) * kQuickH * u, ty = ry + (kQuickH - kPillPx) / 2 * u;
        const bool on = int(i) == q.marked;
        if (on) {
            c.rect(x, ry, w, kQuickH * u, rgba(tint, 0.18f * o));
            c.rect(x, ry, 3 * u, kQuickH * u, rgba(tint, o));
        }
        const uint32_t ink = rgba(on ? tint : op.used ? kOff : kInk, o);
        c.text(tx, ty, kPillPx * u, Face::semibold, ink, op.left, -1);
        c.text(tx + kQuickRight * u, ty, kPillPx * u, Face::semibold, ink, op.right, -1);
        if (op.used) {
            const float end = tx + kQuickRight * u + c.text_width(kPillPx * u, Face::semibold, op.right);
            const float line[] = {tx, ry + kQuickH * u / 2, end, ry + kQuickH * u / 2};
            c.line(line, 2, 1.5f * u, ink, false);
        }
    }
    if (q.marked >= 0) c.rect(x, y + kQuickH * u * float(q.options.size()), w * q.progress, kQuickBarH * u, rgba(tint, o));
}

} // namespace

void Painter::paint(Canvas &c, const Frame &f, const ScreenModel &m, double wall)
{
    const bool on = m.form != Form::none;
    if (on) shown_ = m;
    if (shown_.form == Form::none) return;
    const float u = std::min(f.w / kCardW, f.h / kCardH);
    if (!(u > 0)) return;

    // where the transition is now
    auto now = [&](float from, float to) {
        const double k = t0_ < 0 || wall < t0_ ? 1.0 : std::min(1.0, (wall - t0_) / kMoveSeconds);
        const float e = float(1 - (1 - k) * (1 - k) * (1 - k)); // fast, then soft
        return from + (to - from) * e;
    };
    const Size s = size_of(c, shown_);
    const float o_to = on ? 1.0f : 0.0f;
    if (s.w != to_w_ || s.h != to_h_ || o_to != to_o_) {
        const float w = now(from_w_, to_w_), h = now(from_h_, to_h_), o = now(from_o_, to_o_);
        from_w_ = o > 0 ? w : s.w; // from nothing it only fades in
        from_h_ = o > 0 ? h : s.h;
        from_o_ = o;
        to_w_ = s.w, to_h_ = s.h, to_o_ = o_to;
        t0_ = wall;
    }
    const float bw = now(from_w_, to_w_) * u, bh = now(from_h_, to_h_) * u, o = now(from_o_, to_o_) * f.opacity;
    if (!on && now(from_o_, to_o_) <= 0.001f) {
        shown_ = ScreenModel{};
        return;
    }
    // the slot's near edge, and never off the screen. The options open downwards, or upwards from a slot on the lower
    // half of the screen, so the card itself never moves.
    const bool up = f.y + f.h / 2 > f.screen_h / 2;
    const float extra = std::max(0.0f, bh - kCardH * u);
    float x = f.x + f.w / 2 > f.screen_w / 2 ? f.x + f.w - bw : f.x, y = up ? f.y - extra : f.y;
    x = std::clamp(x, 0.0f, std::max(0.0f, f.screen_w - bw));
    y = std::clamp(y, 0.0f, std::max(0.0f, f.screen_h - bh));
    const float head = y + (up ? extra : 0), head_h = bh - extra; // the card's own part

    const float r = 5 * u;
    c.round_rect(x, y, bw, bh, r, rgba(kGlass, kGlassAlpha * o));
    c.clip(x, head, kBlockW * u, head_h);
    c.round_rect(x, y, bw, bh, r, rgba(tint_rgb(shown_.tint), o)); // the block, with the box's own corners
    c.unclip();
    if (shown_.edge) c.outline(x, y, bw, bh, r, 1.5f * u, rgba(kAmber, o));
    c.clip(x, y, bw, bh);
    content(c, shown_, x, head, bw, head_h, u, o);
    if (shown_.quick.open) options(c, shown_.quick, shown_.tint, x, up ? y : head + head_h, bw, u, o);
    c.unclip();
}

} // namespace sw
