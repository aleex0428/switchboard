// Paints a ScreenModel (screen.hpp) on a Canvas. Pure C++: plugin.cpp gives it the overlay's canvas and
// tests/preview.cpp one that writes SVG, so the pictures come from the code the game runs.
//
// Sizes at 1080p: the card 300 x 66, the pill 176 x 34 (wider only when its two texts need it); everything scales with
// the slot. The pill stands at the slot's left edge, or at its right one when the slot is on the right half of the
// screen. A change of form takes 0.2 s.
#pragma once
#include <cstdint>
#include <string_view>

#include "screen.hpp"

namespace sw {

enum class Face { medium, semibold };

// What the painter needs of a drawing surface. Colours are 0xRRGGBBAA. A text's (x, y) is the top of its line box,
// `px` tall, with the capitals and the descenders centred in it (the overlay's rule).
struct Canvas {
    virtual ~Canvas() = default;
    virtual void round_rect(float x, float y, float w, float h, float r, uint32_t rgba) = 0;
    virtual void rect(float x, float y, float w, float h, uint32_t rgba) = 0;
    virtual void outline(float x, float y, float w, float h, float r, float thick, uint32_t rgba) = 0;
    virtual void line(const float *xy, int points, float thick, uint32_t rgba, bool closed) = 0;
    virtual void text(float x, float y, float px, Face f, uint32_t rgba, std::string_view s, int align) = 0; // -1 left, 1 right
    virtual float text_width(float px, Face f, std::string_view s) = 0;
    virtual void clip(float x, float y, float w, float h) = 0;
    virtual void unclip() = 0;
};

inline constexpr float kCardW = 300, kCardH = 66, kPillW = 176, kPillH = 34;
inline constexpr float kBlockW = 36;     // the coloured block with the icon

// The screen's hud.slot (hud/slots.json must say the same; plugin_test checks it): the card's box, on the left edge
// below the game's timing tower, clear of the dial and the MFD on the right.
inline constexpr const char *kSlotId = "switchboard";
inline constexpr const char *kSlotName = "SWITCHBOARD";
inline constexpr float kSlotRect[4] = {0.02f, 0.46f, kCardW / 1920, kCardH / 1080};
inline constexpr const char *kSlotAnchor = "left";
inline constexpr float kQuickH = 28, kQuickBarH = 3; // the quick fix: each option's height, and the bar's under them
inline constexpr float kQuickRight = 96;            // where an option's value starts, from the card's text
inline constexpr double kMoveSeconds = 0.2;

struct Frame { // the slot, as the HUD editor places it, and the screen
    float x = 0, y = 0, w = 0, h = 0, opacity = 1, screen_w = 0, screen_h = 0;
};

// An icon in a size x size box.
void draw_icon(Canvas &c, Icon i, float x, float y, float size, uint32_t rgba);

class Painter {
public:
    // wall: real seconds, for the transition only.
    void paint(Canvas &c, const Frame &f, const ScreenModel &m, double wall);

private:
    ScreenModel shown_; // the latest one with a form: it fades out when there is none
    float from_w_ = 0, from_h_ = 0, from_o_ = 0, to_w_ = 0, to_h_ = 0, to_o_ = 0;
    double t0_ = -1;
};

} // namespace sw
