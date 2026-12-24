// The screen's icons, as strokes on a 24 x 24 grid (2 units thick): SWITCHBOARD's own drawings.
#include <algorithm>
#include <cmath>
#include <utility>
#include <vector>

#include "draw.hpp"

namespace sw {

namespace {

struct Pen {
    Canvas &c;
    float x, y, u;
    uint32_t rgba;
    float thick = 2;

    void path(std::vector<float> xy, bool closed = false)
    {
        for (size_t i = 0; i + 1 < xy.size(); i += 2) xy[i] = x + xy[i] * u, xy[i + 1] = y + xy[i + 1] * u;
        c.line(xy.data(), int(xy.size() / 2), thick * u, rgba, closed);
    }
    // degrees, 0 to the right and clockwise
    void arc(float cx, float cy, float r, float from, float to)
    {
        const bool ring = to - from >= 360;
        const int n = std::max(6, int((to - from) / 15));
        std::vector<float> xy;
        for (int i = 0; i < n + (ring ? 0 : 1); ++i) {
            const float a = (from + (to - from) * float(i) / float(n)) * 3.14159265f / 180;
            xy.push_back(cx + r * std::cos(a));
            xy.push_back(cy + r * std::sin(a));
        }
        path(std::move(xy), ring);
    }
};

} // namespace

void draw_icon(Canvas &c, Icon i, float x, float y, float size, uint32_t rgba)
{
    Pen p{c, x, y, size / 24, rgba};
    switch (i) {
    case Icon::strat: // three sliders
        for (const auto &[k, at] : {std::pair{5.0f, 15.5f}, {12.0f, 7.5f}, {19.0f, 13.0f}}) {
            p.path({k, 3, k, at - 2.2f});
            p.path({k, at + 2.2f, k, 21});
            p.path({k - 2.6f, at, k + 2.6f, at});
        }
        break;
    case Icon::brake: // a disc, its bell and the caliper
        p.arc(11, 12, 8.5f, 0, 360);
        p.arc(11, 12, 3, 0, 360);
        p.thick = 4;
        p.arc(11, 12, 9.4f, -38, 38);
        break;
    case Icon::energy: // a bolt
        p.path({13.5f, 2.5f, 5, 13.5f, 11.5f, 13.5f, 10.5f, 21.5f, 19, 10.5f, 12.5f, 10.5f}, true);
        break;
    case Icon::ecu: // a chip
        p.path({6.5f, 6.5f, 17.5f, 6.5f, 17.5f, 17.5f, 6.5f, 17.5f}, true);
        for (const float k : {9.5f, 14.5f}) {
            p.path({k, 2.5f, k, 6});
            p.path({k, 18, k, 21.5f});
            p.path({2.5f, k, 6, k});
            p.path({18, k, 21.5f, k});
        }
        break;
    case Icon::cooling: // a thermometer
        p.arc(12, 17, 4, -55, 235);
        p.path({9.7f, 13.8f, 9.7f, 5.2f, 10.6f, 3.4f, 12, 2.8f, 13.4f, 3.4f, 14.3f, 5.2f, 14.3f, 13.8f});
        p.path({12, 17, 12, 8.5f});
        p.path({17.5f, 6, 20.5f, 6});
        p.path({17.5f, 10, 20.5f, 10});
        break;
    case Icon::aero: // a rear wing from behind
        p.path({3.5f, 4, 3.5f, 18});
        p.path({20.5f, 4, 20.5f, 18});
        p.path({3.5f, 6.5f, 20.5f, 6.5f});
        p.path({3.5f, 11, 20.5f, 11});
        p.path({12, 11, 12, 20});
        break;
    case Icon::rival: // a flag
        p.path({5.5f, 2.5f, 5.5f, 21.5f});
        p.path({5.5f, 4, 19.5f, 4, 16.5f, 8.5f, 19.5f, 13, 5.5f, 13});
        break;
    case Icon::check:
        p.thick = 2.6f;
        p.path({4.5f, 12.5f, 10, 18, 19.5f, 6.5f});
        break;
    case Icon::mark: // the steering wheel and its screen
        p.path({6, 4.5f, 18, 4.5f, 21, 8, 21, 14.5f, 18, 19.5f, 15.5f, 19.5f, 14, 16.5f, 10, 16.5f, 8.5f, 19.5f, 6, 19.5f, 3,
                14.5f, 3, 8}, true);
        p.path({8.5f, 8.5f, 15.5f, 8.5f, 15.5f, 12.5f, 8.5f, 12.5f}, true);
        break;
    }
}

} // namespace sw
