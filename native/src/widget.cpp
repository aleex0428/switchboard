#include "widget.hpp"

#include <algorithm>
#include <cmath>

namespace sw {

namespace {

constexpr uint32_t kDot = 0xB7; // ·

// 5x7 dot-matrix glyphs, after the classic character-LCD ROM: 7 rows, top first, bit 4 the leftmost dot.
struct GlyphDef {
    uint32_t cp;
    uint8_t rows[7];
};
constexpr GlyphDef kGlyphs[] = {
    {' ', {0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00}},
    {'!', {0x04, 0x04, 0x04, 0x04, 0x00, 0x00, 0x04}},
    {'%', {0x18, 0x19, 0x02, 0x04, 0x08, 0x13, 0x03}},
    {'\'', {0x0C, 0x04, 0x08, 0x00, 0x00, 0x00, 0x00}},
    {'(', {0x02, 0x04, 0x08, 0x08, 0x08, 0x04, 0x02}},
    {')', {0x08, 0x04, 0x02, 0x02, 0x02, 0x04, 0x08}},
    {'+', {0x00, 0x04, 0x04, 0x1F, 0x04, 0x04, 0x00}},
    {',', {0x00, 0x00, 0x00, 0x00, 0x0C, 0x04, 0x08}},
    {'-', {0x00, 0x00, 0x00, 0x1F, 0x00, 0x00, 0x00}},
    {'.', {0x00, 0x00, 0x00, 0x00, 0x00, 0x0C, 0x0C}},
    {'/', {0x00, 0x01, 0x02, 0x04, 0x08, 0x10, 0x00}},
    {'0', {0x0E, 0x11, 0x13, 0x15, 0x19, 0x11, 0x0E}},
    {'1', {0x04, 0x0C, 0x04, 0x04, 0x04, 0x04, 0x0E}},
    {'2', {0x0E, 0x11, 0x01, 0x02, 0x04, 0x08, 0x1F}},
    {'3', {0x1F, 0x02, 0x04, 0x02, 0x01, 0x11, 0x0E}},
    {'4', {0x02, 0x06, 0x0A, 0x12, 0x1F, 0x02, 0x02}},
    {'5', {0x1F, 0x10, 0x1E, 0x01, 0x01, 0x11, 0x0E}},
    {'6', {0x06, 0x08, 0x10, 0x1E, 0x11, 0x11, 0x0E}},
    {'7', {0x1F, 0x01, 0x02, 0x04, 0x08, 0x08, 0x08}},
    {'8', {0x0E, 0x11, 0x11, 0x0E, 0x11, 0x11, 0x0E}},
    {'9', {0x0E, 0x11, 0x11, 0x0F, 0x01, 0x02, 0x0C}},
    {':', {0x00, 0x0C, 0x0C, 0x00, 0x0C, 0x0C, 0x00}},
    {'<', {0x02, 0x04, 0x08, 0x10, 0x08, 0x04, 0x02}},
    {'=', {0x00, 0x00, 0x1F, 0x00, 0x1F, 0x00, 0x00}},
    {'>', {0x08, 0x04, 0x02, 0x01, 0x02, 0x04, 0x08}},
    {'?', {0x0E, 0x11, 0x01, 0x02, 0x04, 0x00, 0x04}},
    {'A', {0x0E, 0x11, 0x11, 0x11, 0x1F, 0x11, 0x11}},
    {'B', {0x1E, 0x11, 0x11, 0x1E, 0x11, 0x11, 0x1E}},
    {'C', {0x0E, 0x11, 0x10, 0x10, 0x10, 0x11, 0x0E}},
    {'D', {0x1C, 0x12, 0x11, 0x11, 0x11, 0x12, 0x1C}},
    {'E', {0x1F, 0x10, 0x10, 0x1E, 0x10, 0x10, 0x1F}},
    {'F', {0x1F, 0x10, 0x10, 0x1E, 0x10, 0x10, 0x10}},
    {'G', {0x0E, 0x11, 0x10, 0x17, 0x11, 0x11, 0x0F}},
    {'H', {0x11, 0x11, 0x11, 0x1F, 0x11, 0x11, 0x11}},
    {'I', {0x0E, 0x04, 0x04, 0x04, 0x04, 0x04, 0x0E}},
    {'J', {0x07, 0x02, 0x02, 0x02, 0x02, 0x12, 0x0C}},
    {'K', {0x11, 0x12, 0x14, 0x18, 0x14, 0x12, 0x11}},
    {'L', {0x10, 0x10, 0x10, 0x10, 0x10, 0x10, 0x1F}},
    {'M', {0x11, 0x1B, 0x15, 0x15, 0x11, 0x11, 0x11}},
    {'N', {0x11, 0x11, 0x19, 0x15, 0x13, 0x11, 0x11}},
    {'O', {0x0E, 0x11, 0x11, 0x11, 0x11, 0x11, 0x0E}},
    {'P', {0x1E, 0x11, 0x11, 0x1E, 0x10, 0x10, 0x10}},
    {'Q', {0x0E, 0x11, 0x11, 0x11, 0x15, 0x12, 0x0D}},
    {'R', {0x1E, 0x11, 0x11, 0x1E, 0x14, 0x12, 0x11}},
    {'S', {0x0F, 0x10, 0x10, 0x0E, 0x01, 0x01, 0x1E}},
    {'T', {0x1F, 0x04, 0x04, 0x04, 0x04, 0x04, 0x04}},
    {'U', {0x11, 0x11, 0x11, 0x11, 0x11, 0x11, 0x0E}},
    {'V', {0x11, 0x11, 0x11, 0x11, 0x11, 0x0A, 0x04}},
    {'W', {0x11, 0x11, 0x11, 0x15, 0x15, 0x15, 0x0A}},
    {'X', {0x11, 0x11, 0x0A, 0x04, 0x0A, 0x11, 0x11}},
    {'Y', {0x11, 0x11, 0x11, 0x0A, 0x04, 0x04, 0x04}},
    {'Z', {0x1F, 0x01, 0x02, 0x04, 0x08, 0x10, 0x1F}},
    {kDot, {0x00, 0x00, 0x04, 0x0E, 0x04, 0x00, 0x00}},
};

void put_utf8(std::string &out, uint32_t cp)
{
    if (cp < 0x80) {
        out += char(cp);
    } else if (cp < 0x800) {
        out += char(0xC0 | (cp >> 6));
        out += char(0x80 | (cp & 0x3F));
    } else if (cp < 0x10000) {
        out += char(0xE0 | (cp >> 12));
        out += char(0x80 | ((cp >> 6) & 0x3F));
        out += char(0x80 | (cp & 0x3F));
    } else {
        out += char(0xF0 | (cp >> 18));
        out += char(0x80 | ((cp >> 12) & 0x3F));
        out += char(0x80 | ((cp >> 6) & 0x3F));
        out += char(0x80 | (cp & 0x3F));
    }
}

// The LCD character for a code point (one with a glyph).
uint32_t lcd_char(uint32_t cp)
{
    if (cp >= 'a' && cp <= 'z') return cp - 'a' + 'A';
    if (glyph(cp)) return cp;
    switch (cp) {
    case '\t': case '\n': case '\r': case '\v': case '\f': case 0xA0: return ' ';
    case '"': case '`': case 0x2018: case 0x2019: case 0x201C: case 0x201D: case 0xB4: return '\'';
    case '_': case '~': case 0x2010: case 0x2011: case 0x2012: case 0x2013: case 0x2014: case 0x2212: return '-';
    case ';': return ',';
    case '[': case '{': return '(';
    case ']': case '}': return ')';
    case '|': case '\\': return '/';
    case '*': case 0x2022: case 0x2219: case 0x22C5: return kDot;
    case 0x2192: case 0xBB: return '>';
    case 0x2190: case 0xAB: return '<';
    case 0x2026: return '.';
    default: break;
    }
    // Latin-1 letters with accents: the plain letter
    struct Range {
        uint32_t from, to;
        char base;
    };
    static constexpr Range kAccents[] = {
        {0xC0, 0xC5, 'A'}, {0xC7, 0xC7, 'C'}, {0xC8, 0xCB, 'E'}, {0xCC, 0xCF, 'I'}, {0xD1, 0xD1, 'N'},
        {0xD2, 0xD6, 'O'}, {0xD8, 0xD8, 'O'}, {0xD9, 0xDC, 'U'}, {0xDD, 0xDD, 'Y'}, {0xE0, 0xE5, 'A'},
        {0xE7, 0xE7, 'C'}, {0xE8, 0xEB, 'E'}, {0xEC, 0xEF, 'I'}, {0xF1, 0xF1, 'N'}, {0xF2, 0xF6, 'O'},
        {0xF8, 0xF8, 'O'}, {0xF9, 0xFC, 'U'}, {0xFD, 0xFD, 'Y'}, {0xFF, 0xFF, 'Y'}};
    for (const Range &r : kAccents)
        if (cp >= r.from && cp <= r.to) return uint32_t(r.base);
    return '?';
}

std::string countdown(int left, bool sectors)
{
    const char *unit = sectors ? (left == 1 ? "SECTOR" : "SECTORS") : (left == 1 ? "LAP" : "LAPS");
    return std::to_string(left) + " " + unit;
}

const char *off_text(const std::string &reason)
{
    if (reason == "multiplayer") return "ONLINE SESSION";
    if (reason == "no_data") return "DATA NOT LOADED";
    if (reason == "no_player") return "NO PLAYER CAR";
    return nullptr;
}

} // namespace

// ---- text -----------------------------------------------------------------------------------------------------

std::vector<uint32_t> codepoints(std::string_view s)
{
    std::vector<uint32_t> out;
    size_t i = 0;
    while (i < s.size()) {
        const unsigned char c = (unsigned char)s[i];
        int n = c < 0x80 ? 0 : (c >> 5) == 0x6 ? 1 : (c >> 4) == 0xE ? 2 : (c >> 3) == 0x1E ? 3 : -1;
        if (n < 0 || (n > 0 && i + size_t(n) >= s.size())) { // a stray byte, or a sequence cut short
            out.push_back(0xFFFD);
            i++;
            continue;
        }
        uint32_t cp = n == 0 ? c : n == 1 ? c & 0x1F : n == 2 ? c & 0x0F : c & 0x07;
        bool ok = true;
        for (int k = 1; k <= n; ++k) {
            const unsigned char cc = (unsigned char)s[i + k];
            if ((cc & 0xC0) != 0x80) {
                ok = false;
                break;
            }
            cp = (cp << 6) | (cc & 0x3F);
        }
        if (!ok) {
            out.push_back(0xFFFD);
            i++;
            continue;
        }
        out.push_back(cp);
        i += size_t(n) + 1;
    }
    return out;
}

int columns(std::string_view s) { return int(codepoints(s).size()); }

std::string cut(std::string_view s, int cols)
{
    std::string out;
    int n = 0;
    for (uint32_t cp : codepoints(s)) {
        if (n++ >= cols) break;
        put_utf8(out, cp);
    }
    return out;
}

std::string lcd_text(std::string_view utf8)
{
    std::string out;
    for (uint32_t cp : codepoints(utf8)) put_utf8(out, lcd_char(cp));
    return out;
}

std::vector<std::string> wrap(std::string_view s, int cols)
{
    std::vector<std::string> lines;
    if (cols < 1) return lines;
    std::vector<std::vector<uint32_t>> words;
    std::vector<uint32_t> w;
    for (uint32_t cp : codepoints(s)) {
        if (cp == ' ') {
            if (!w.empty()) words.push_back(std::move(w));
            w.clear();
        } else {
            w.push_back(cp);
        }
    }
    if (!w.empty()) words.push_back(std::move(w));
    std::vector<uint32_t> line;
    auto flush = [&] {
        std::string t;
        for (uint32_t cp : line) put_utf8(t, cp);
        lines.push_back(std::move(t));
        line.clear();
    };
    for (const std::vector<uint32_t> &word : words) {
        size_t at = 0;
        // a word longer than a line: cut across lines
        while (word.size() - at > size_t(cols)) {
            if (!line.empty()) flush();
            line.assign(word.begin() + at, word.begin() + at + cols);
            flush();
            at += size_t(cols);
        }
        const size_t len = word.size() - at;
        if (!line.empty() && line.size() + 1 + len > size_t(cols)) flush();
        if (!line.empty()) line.push_back(' ');
        line.insert(line.end(), word.begin() + at, word.end());
    }
    if (!line.empty()) flush();
    return lines;
}

const uint8_t *glyph(uint32_t cp)
{
    for (const GlyphDef &g : kGlyphs)
        if (g.cp == cp) return g.rows;
    return nullptr;
}

const std::vector<uint32_t> &glyph_set()
{
    static const std::vector<uint32_t> set = [] {
        std::vector<uint32_t> v;
        for (const GlyphDef &g : kGlyphs) v.push_back(g.cp);
        return v;
    }();
    return set;
}

// ---- the model ------------------------------------------------------------------------------------------------

WidgetModel model(const EngineView &view, const WidgetInput &in)
{
    WidgetModel m;
    if (in.mode == WidgetMode::none) return m;
    if (in.mode == WidgetMode::off) {
        const char *why = off_text(in.off_reason);
        if (!why) return m; // practice, time trial: the addon has nothing to say there
        m.visible = true;
        m.leds.fill(Led::off);
        m.title = "SWITCHBOARD OFF";
        m.title_ink = Ink::amber;
        m.message = why;
        return m;
    }
    m.visible = true;
    m.reduced = in.reduced;
    const bool active = view.fault && view.stage > 0 && view.stages > 0;
    if (active && view.stage >= view.stages) {
        m.leds.fill(Led::red);
        m.blink = true;
    } else if (active) {
        m.leds.fill(Led::off);
        const int lit = std::clamp((kLeds * view.stage + view.stages - 1) / view.stages, 1, kLeds);
        for (int i = 0; i < lit; ++i) m.leds[i] = Led::amber;
    } else {
        m.leds.fill(Led::green);
    }
    if (active) {
        m.title = lcd_text(view.name);
        m.title_ink = Ink::amber;
        if (view.left > 0) {
            m.right = countdown(view.left, view.sectors);
            m.right_ink = Ink::amber;
        } else if (view.no_fix) { // past saving (P2)
            m.right = "NO FIX";
            m.right_ink = Ink::amber;
        }
    } else if (!view.name.empty()) {
        m.title = lcd_text(view.name);
        m.title_ink = Ink::green;
        m.right = view.safe ? "SAFE" : "FIXED";
        m.right_ink = Ink::green;
    } else {
        m.title = "SYSTEMS OK";
        m.title_ink = Ink::green;
    }
    if (!view.name.empty()) m.message = lcd_text(view.message);
    if (!in.notice.empty() && in.notice_at >= 0 && in.now >= in.notice_at && in.now - in.notice_at < kNoticeSeconds) {
        m.rival = lcd_text(in.notice);
        m.leds[kLeds - 2] = m.leds[kLeds - 1] = Led::blue;
    }
    return m;
}

WidgetModel preview_model()
{
    WidgetModel m;
    m.visible = true;
    m.leds = {Led::green, Led::green, Led::green, Led::amber, Led::amber,
              Led::amber, Led::red,   Led::red,   Led::blue,  Led::blue};
    m.title = "SWITCHBOARD";
    m.title_ink = Ink::amber;
    m.right = "2 LAPS";
    m.right_ink = Ink::amber;
    m.message = "STEERING WHEEL SCREEN";
    m.rival = "ISSUE \xC2\xB7 VER \xC2\xB7 -0.8 S/LAP";
    return m;
}

std::array<LcdLine, 3> layout(const WidgetModel &m, int cols, double t)
{
    std::array<LcdLine, 3> out{};
    if (!m.visible || cols < 1) return out;
    // line 1: the title, cut so the right part always fits
    out[0].left_ink = m.title_ink;
    out[0].right_ink = m.right_ink;
    out[0].right = cut(m.right, cols);
    const int rc = columns(out[0].right);
    out[0].left = cut(m.title, rc ? std::max(0, cols - rc - 1) : cols);
    // line 3: REDUCED MODE (fixed) > the rival notice > the message
    bool free1 = true, free2 = true;
    if (m.reduced) {
        out[2] = {"REDUCED MODE", Ink::amber, "", Ink::amber};
        free2 = false;
    }
    if (!m.rival.empty()) {
        if (free2) {
            out[2] = {cut(m.rival, cols), Ink::amber, "", Ink::amber};
            free2 = false;
        } else if (m.message.empty()) {
            out[1] = {cut(m.rival, cols), Ink::amber, "", Ink::amber};
            free1 = false;
        }
        // else: the blue LEDs alone tell it
    }
    const std::vector<std::string> lines = wrap(m.message, cols);
    const int slots = (free1 ? 1 : 0) + (free2 ? 1 : 0);
    if (lines.empty() || slots == 0) return out;
    const int pages = (int(lines.size()) + slots - 1) / slots;
    const int page = pages > 1 ? int(std::floor(std::max(0.0, t) / kPageSeconds)) % pages : 0;
    int at = page * slots;
    for (int i = 1; i <= 2; ++i) {
        if ((i == 1 && !free1) || (i == 2 && !free2)) continue;
        if (at < int(lines.size())) out[i] = {lines[at], Ink::green, "", Ink::amber};
        at++;
    }
    return out;
}

// ---- the debrief card -----------------------------------------------------------------------------------------

namespace {

std::string plural(int n, const char *one, const char *many) { return std::to_string(n) + " " + (n == 1 ? one : many); }

LcdLine line(std::string left, Ink ink = Ink::green, std::string right = "", Ink right_ink = Ink::amber)
{
    LcdLine l;
    l.left = cut(lcd_text(left), kCols);
    l.left_ink = ink;
    l.right = cut(lcd_text(right), kCols);
    l.right_ink = right_ink;
    if (!l.right.empty() && columns(l.left) + 1 + columns(l.right) > kCols) l.left = cut(l.left, kCols - columns(l.right) - 1);
    return l;
}

} // namespace

DebriefModel debrief_model(const Debrief &d)
{
    DebriefModel m;
    m.show = true;
    m.title = "SWITCHBOARD DEBRIEF";
    const int score = std::clamp(d.score, 0, 100);
    const Led meter = score >= 80 ? Led::green : score >= 50 ? Led::amber : Led::red;
    const int lit = std::clamp((score + 5) / 10, 1, kLeds);
    for (int i = 0; i < lit; ++i) m.leds[size_t(i)] = meter;
    const Ink score_ink = score >= 80 ? Ink::green : Ink::amber;
    const std::string sense = "MECHANICAL SENSE " + std::to_string(score);
    const std::string stray = plural(d.unrelated_touches, "UNRELATED CHANGE", "UNRELATED CHANGES");

    DebriefPage first;
    if (d.items.empty()) {
        first.lines[0] = line("CLEAN RUN", Ink::green);
        first.lines[1] = line(sense, score_ink);
        first.lines[2] = line(d.unrelated_touches > 0 ? stray : "NOTHING TO FIX", Ink::green);
        m.pages.push_back(first);
    } else {
        std::string third = plural(int(d.items.size()), "FAULT", "FAULTS");
        if (d.unrelated_touches > 0) third += " \xC2\xB7 " + std::to_string(d.unrelated_touches) + " UNRELATED";
        first.lines[0] = line("SESSION DEBRIEF", Ink::amber);
        first.lines[1] = line(sense, score_ink);
        first.lines[2] = line(third, Ink::green);
        m.pages.push_back(first);
        for (size_t i = 0; i < d.items.size(); ++i) {
            const Debrief::Item &it = d.items[i];
            DebriefPage p;
            const bool bad = it.retired || (it.laps_to_fix < 0 && !it.in_box);
            std::string outcome;
            if (it.retired) outcome = "RETIRED";
            else if (it.in_box) outcome = "IN BOX";
            else if (it.laps_to_fix < 0) outcome = "UNFIXED";
            else if (it.laps_to_fix == 0) outcome = "FIXED SAME LAP";
            else outcome = "FIXED IN " + plural(it.laps_to_fix, "LAP", "LAPS");
            std::string detail;
            auto add = [&](const std::string &t) { detail += (detail.empty() ? "" : " \xC2\xB7 ") + t; };
            if (it.wrong > 0) add("WRONG " + std::to_string(it.wrong));
            if (it.cost_laps_after_safe > 0) add("COST " + plural(it.cost_laps_after_safe, "LAP", "LAPS"));
            if (detail.empty() && !bad) detail = "CLEAN FIX";
            p.lines[0] = line(it.fault, bad ? Ink::amber : Ink::green, std::to_string(i + 1) + "/" + std::to_string(d.items.size()),
                              Ink::green);
            p.lines[1] = line(outcome, bad ? Ink::amber : Ink::green, it.asked ? "ASKED" : "", Ink::amber);
            p.lines[2] = line(detail, Ink::green);
            m.pages.push_back(p);
        }
    }
    // the popup's text: the same lines
    for (size_t i = 0; i < m.pages.size(); ++i) {
        if (i) m.text += "\n\n";
        for (size_t k = 0; k < 3; ++k) {
            const LcdLine &l = m.pages[i].lines[k];
            std::string t = l.left;
            if (!l.right.empty()) t += (t.empty() ? "" : " ") + l.right;
            if (t.empty()) continue;
            if (k) m.text += "\n";
            m.text += t;
        }
    }
    return m;
}

int debrief_page(const DebriefModel &m, double elapsed)
{
    const int n = int(m.pages.size());
    if (n < 2) return 0;
    const double per = std::min(kDebriefPageSeconds, kDebriefSeconds / n);
    return int(std::floor(std::max(0.0, elapsed) / per)) % n;
}

DebriefWhere debrief_where(bool has_card, bool widget_visible)
{
    if (!has_card) return {};
    return {widget_visible, true};
}

} // namespace sw
