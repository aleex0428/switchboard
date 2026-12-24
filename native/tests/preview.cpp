// Draws SWITCHBOARD's screen without the game, with the code the game runs (screen.cpp, draw.cpp) and the real texts,
// into HTML pages with one SVG each:
//   preview.exe <out dir>     hoja.html (every state, twice the 1080p size), arreglo.html (the quick fix, step by step),
//                             novedades.html (signs, the first race and practice) and
//                             pantalla-<w>x<h>.html (the whole screen at four resolutions)
#include <windows.h>

#include <algorithm>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

#include "../src/data.hpp"
#include "../src/draw.hpp"
#include "../src/screen.hpp"
#include "../src/debrief.hpp"
#include "ttf.hpp"

namespace fs = std::filesystem;

namespace {
fs::path addon_dir()
{
    wchar_t buf[MAX_PATH * 4] = {};
    GetModuleFileNameW(nullptr, buf, (DWORD)std::size(buf));
    return fs::path(buf).parent_path().parent_path().parent_path();
}

std::string esc(std::string_view s)
{
    std::string o;
    for (char c : s) o += c == '&' ? "&amp;" : c == '<' ? "&lt;" : c == '>' ? "&gt;" : std::string(1, c);
    return o;
}

std::string paintcol(const char *what, uint32_t rgba)
{
    char b[80];
    std::snprintf(b, sizeof b, " %s=\"#%06X\" %s-opacity=\"%.3f\"", what, rgba >> 8, what, (rgba & 0xFF) / 255.0);
    return b;
}

struct Svg : sw::Canvas {
    std::string out;
    Ttf medium{(addon_dir() / "data/fonts/BarlowSemiCondensed-Medium.ttf").string()};
    Ttf semibold{(addon_dir() / "data/fonts/BarlowSemiCondensed-SemiBold.ttf").string()};
    int clips = 0;
    template <class... A> void put(const char *f, A... a)
    {
        char b[600];
        std::snprintf(b, sizeof b, f, a...);
        out += b;
    }
    void round_rect(float x, float y, float w, float h, float r, uint32_t c) override
    {
        put("<rect x=\"%.2f\" y=\"%.2f\" width=\"%.2f\" height=\"%.2f\" rx=\"%.2f\"%s/>", x, y, w, h, r, paintcol("fill", c).c_str());
    }
    void outline(float x, float y, float w, float h, float r, float t, uint32_t c) override
    {
        put("<rect x=\"%.2f\" y=\"%.2f\" width=\"%.2f\" height=\"%.2f\" rx=\"%.2f\" fill=\"none\" stroke-width=\"%.2f\"%s/>", x + t / 2, y + t / 2,
            w - t, h - t, r, t, paintcol("stroke", c).c_str());
    }
    void rect(float x, float y, float w, float h, uint32_t c) override { round_rect(x, y, w, h, 0, c); }
    void line(const float *xy, int n, float t, uint32_t c, bool closed) override
    {
        out += closed ? "<polygon points=\"" : "<polyline points=\"";
        for (int i = 0; i < n; ++i) put("%.2f,%.2f ", xy[2 * i], xy[2 * i + 1]);
        put("\" fill=\"none\" stroke-width=\"%.2f\" stroke-linejoin=\"miter\"%s/>", t, paintcol("stroke", c).c_str());
    }
    void text(float x, float y, float px, sw::Face f, uint32_t c, std::string_view s, int align) override
    {
        put("<text x=\"%.2f\" y=\"%.2f\" font-size=\"%.2f\" font-weight=\"%d\" text-anchor=\"%s\"%s>", x, y + px * 0.75f, px,
            f == sw::Face::medium ? 500 : 600, align > 0 ? "end" : "start", paintcol("fill", c).c_str());
        out += esc(s) + "</text>";
    }
    float text_width(float px, sw::Face f, std::string_view s) override { return px * (f == sw::Face::medium ? medium : semibold).width(s); }
    void clip(float x, float y, float w, float h) override
    {
        clips++;
        put("<clipPath id=\"c%d\"><rect x=\"%.2f\" y=\"%.2f\" width=\"%.2f\" height=\"%.2f\"/></clipPath><g clip-path=\"url(#c%d)\">",
            clips, x, y, w, h, clips);
    }
    void unclip() override { out += "</g>"; }
    void label(float x, float y, float px, const char *fill, const std::string &s)
    {
        put("<text x=\"%.1f\" y=\"%.1f\" font-size=\"%.1f\" font-weight=\"500\" fill=\"%s\">", x, y, px, fill);
        out += esc(s) + "</text>";
    }
};

void save(const fs::path &p, const Svg &s, int w, int h)
{
    std::string dir = (addon_dir() / "data" / "fonts").generic_string();
    for (size_t i; (i = dir.find(' ')) != std::string::npos;) dir.replace(i, 1, "%20");
    std::ofstream f(p, std::ios::binary);
    f << "<!doctype html><meta charset=\"utf-8\"><style>@font-face{font-family:B;font-weight:500;src:url('file:///" << dir
      << "/BarlowSemiCondensed-Medium.ttf')}@font-face{font-family:B;font-weight:600;src:url('file:///" << dir
      << "/BarlowSemiCondensed-SemiBold.ttf')}html,body{margin:0;background:#20242a}svg{display:block;font-family:B}</style>"
      << "<svg xmlns=\"http://www.w3.org/2000/svg\" width=\"" << w << "\" height=\"" << h << "\" viewBox=\"0 0 " << w << " " << h
      << "\">" << s.out << "</svg>";
}

struct World {
    sw::Data d;
    const sw::Fault &fault(const std::string &id) const
    {
        for (const sw::Fault &f : d.faults)
            if (f.id == id) return f;
        std::printf("no fault %s\n", id.c_str());
        std::exit(1);
    }
    // the view of a fault: stage 1..n, or 0 fixed, -1 safe
    sw::EngineView view(const std::string &id, int stage, int left, bool opening = true) const
    {
        const sw::Fault &f = fault(id);
        sw::EngineView v;
        v.name = f.name, v.title = f.title, v.tag = f.tag, v.row = f.row;
        v.stages = int(f.stages.size());
        v.fault = stage > 0;
        v.stage = std::max(0, stage);
        v.left = stage == v.stages ? 0 : left;
        v.last_chance = stage == v.stages - 1;
        v.no_fix = stage == v.stages;
        v.safe = stage == -1;
        std::string row = sw::row_label(f.row);
        if (f.row != sw::Row::ecu) row[0] = char(row[0] | 0x20);
        v.line = stage == 0 ? "Keep it there until it is safe" : stage == -1 ? "Set " + row + " back to normal"
                 : v.no_fix ? "Too late, live with it" : opening ? f.hint_short : f.stages[stage - 1].brief;
        return v;
    }
};

// A model `age` seconds after the view appeared.
sw::ScreenModel shown(const sw::EngineView &v, double age)
{
    sw::Screen s;
    sw::ScreenInput in;
    in.mode = sw::WidgetMode::on;
    s.update(in);
    in.view = v;
    in.now = 100;
    s.update(in);
    in.now = 100 + age;
    s.update(in);
    return s.model();
}

sw::ScreenModel own(const char *title, const char *right, sw::Icon icon = sw::Icon::mark)
{
    sw::ScreenModel m;
    m.form = sw::Form::pill;
    m.title = title, m.right = right, m.icon = icon;
    return m;
}

void settled(sw::Canvas &c, const sw::ScreenModel &m, const sw::Frame &f)
{
    struct Null : sw::Canvas {
        sw::Canvas &real;
        explicit Null(sw::Canvas &r) : real(r) {}
        void round_rect(float, float, float, float, float, uint32_t) override {}
        void rect(float, float, float, float, uint32_t) override {}
        void outline(float, float, float, float, float, float, uint32_t) override {}
        void line(const float *, int, float, uint32_t, bool) override {}
        void text(float, float, float, sw::Face, uint32_t, std::string_view, int) override {}
        float text_width(float px, sw::Face f, std::string_view s) override { return real.text_width(px, f, s); }
        void clip(float, float, float, float) override {}
        void unclip() override {}
    } none(c);
    sw::Painter p;
    p.paint(none, f, m, 0);
    p.paint(c, f, m, 9);
}

// A plain scene: sky, trees, grass and asphalt, to judge how the box reads over light and dark.
void scene(Svg &s, float w, float h)
{
    s.rect(0, 0, w, h * 0.44f, 0x9FBBD3FF);
    s.rect(0, h * 0.38f, w, h * 0.08f, 0x46583FFF);
    s.rect(0, h * 0.46f, w, h * 0.54f, 0x6E8A4EFF);
    s.put("<polygon points=\"%.0f,%.0f %.0f,%.0f %.0f,%.0f %.0f,%.0f\" fill=\"#55585c\"/>", w * 0.44f, h * 0.46f, w * 0.56f, h * 0.46f,
          w * 1.15f, h, -w * 0.15f, h);
}
} // namespace

int main(int argc, char **argv)
{
    if (argc != 2) return std::printf("usage: preview.exe <out dir>\n"), 2;
    const fs::path out = argv[1];
    fs::create_directories(out);
    std::vector<std::string> texts, errors;
    auto read = [&](const fs::path &p) {
        std::ifstream in(p, std::ios::binary);
        std::ostringstream ss;
        ss << in.rdbuf();
        texts.push_back(ss.str());
    };
    read(addon_dir() / "data" / "eras.json");
    for (const auto &e : fs::directory_iterator(addon_dir() / "data" / "faults")) read(e.path());
    World w{sw::load(std::vector<std::string_view>(texts.begin(), texts.end()), errors)};
    for (const std::string &e : errors) std::printf("error %s\n", e.c_str());

    sw::Debrief db;
    db.items = {{"", 1, 0, false, false, 0}, {"", -1, 2, true, false, 0}};
    db.items[0].title = w.fault("bbw").title, db.items[0].row = sw::Row::brake;
    db.items[1].title = w.fault("engine_overheat").title, db.items[1].row = sw::Row::cooling;
    db.score = 65, db.unrelated_touches = 1;
    const sw::DebriefCard debrief = sw::debrief_card(db);

    struct Cell {
        const char *what;
        sw::ScreenModel m;
    };
    const std::vector<Cell> cells = {
        {"Empieza la carrera (4 s)", own("Switchboard", "Ready")},
        {"Fallo nuevo (8 s)", shown(w.view("bbw", 1, 2), 0)},
        {"Después, encogido", shown(w.view("bbw", 1, 2), 20)},
        {"Empeora (5 s)", shown(w.view("bbw", 2, 2, false), 0)},
        {"Última oportunidad: no se encoge", shown(w.view("bbw", 3, 1, false), 60)},
        {"Ya no tiene arreglo (6 s)", shown(w.view("bbw", 4, 0), 0)},
        {"Arreglado (4 s)", shown(w.view("bbw", 0, 0), 0)},
        {"Mientras pagas el arreglo", shown(w.view("bbw", 0, 0), 20)},
        {"Ya puedes volver a NORMAL (6 s)", shown(w.view("bbw", -1, 0), 0)},
        {"Hasta que lo hagas", shown(w.view("bbw", -1, 0), 20)},
        {"Le pasa a un rival (5 s)", own("VER issue", "\xE2\x88\x92" "0.8 s", sw::Icon::rival)},
        {"Carrera sin fallos (5 s)", sw::debrief_card({}).pages[0]},
        {"Resumen final", debrief.pages[0]},
        {"Resumen: arreglado", debrief.pages[1]},
        {"Resumen: sin arreglar", debrief.pages[2]},
        {"Motor", shown(w.view("engine_overheat", 1, 2), 0)},
        {"Energía", shown(w.view("mguk_fail", 1, 2), 0)},
        {"ECU", shown(w.view("fuel_pressure", 1, 2), 0)},
        {"Aero (3 etapas)", shown(w.view("drs_open", 1, 2), 0)},
        {"Estrategia", shown(w.view("hydraulics", 1, 2), 0)},
        {"Clasificación, en sectores", [&] { auto v = w.view("kers_temp", 1, 2); v.sectors = true; return shown(v, 0); }()},
    };
    {
        Svg s;
        const int cols = 3, rows = int(cells.size() + cols - 1) / cols;
        const float cw = 660, ch = 206, W = cw * cols + 40, H = ch * rows + 40;
        s.rect(0, 0, W, H, 0x20242AFF);
        for (size_t i = 0; i < cells.size(); ++i) {
            const float x = 40 + cw * float(i % cols), y = 40 + ch * float(i / cols);
            s.label(x, y + 14, 20, "#c9ced4", cells[i].what);
            s.rect(x, y + 28, 620, 74, 0x9FBBD3FF);
            s.rect(x, y + 102, 620, 74 - 14, 0x55585CFF);
            settled(s, cells[i].m, {x + 10, y + 32, 600 * 0.985f, 132 * 0.985f, 1, 1e6f, 1e6f});
        }
        save(out / "hoja.html", s, int(W), int(H));
    }
    {
        // the quick fix on a real fault, with the options the engine draws for it
        auto quick = [&](const sw::EngineView &v, std::vector<sw::QuickOption> o, int marked, float progress) {
            sw::Screen s;
            sw::ScreenInput in;
            in.mode = sw::WidgetMode::on;
            s.update(in);
            in.view = v;
            in.now = 100;
            in.quick = {true, std::move(o), marked, progress};
            s.update(in);
            return s.model();
        };
        const std::vector<sw::QuickOption> o = {{sw::Row::brake, 1, "Brakes", "Default"}, {sw::Row::ecu, 3, "ECU", "Reset"},
                                                {sw::Row::brake, 3, "Brakes", "Cool"}};
        std::vector<sw::QuickOption> tried = o;
        tried[0].used = true;
        const std::vector<Cell> steps = {
            {"1. Un toque: las opciones, sin nada marcado", quick(w.view("brake_temp", 1, 2), o, -1, 0)},
            {"2. Otro toque: marca la primera", quick(w.view("brake_temp", 1, 2), o, 0, 0.1f)},
            {"3. Dos toques más y sueltas: se aplica en 1,5 s", quick(w.view("brake_temp", 1, 2), o, 2, 0.7f)},
            {"Si fallas: empeora y queda tachada", quick(w.view("brake_temp", 2, 2, false), tried, 2, 0.4f)},
            {"Con la ayuda en Engineer: solo la buena", quick(w.view("brake_temp", 1, 2), {o[2]}, 0, 0.5f)},
            {"Cuando ya es seguro: volver a NORMAL", quick(w.view("brake_temp", -1, 0), {{sw::Row::brake, 0, "Brakes", "Back to normal"}}, 0, 0.5f)},
            {"Elegir el botón del volante", sw::learn_card(sw::Learn::waiting)},
            {"Guardado", sw::learn_card(sw::Learn::saved)},
        };
        Svg s;
        const int cols = 3, rows = int(steps.size() + cols - 1) / cols;
        const float cw = 660, ch = 380, W = cw * cols + 40, H = ch * rows + 20;
        s.rect(0, 0, W, H, 0x20242AFF);
        for (size_t i = 0; i < steps.size(); ++i) {
            const float x = 40 + cw * float(i % cols), y = 30 + ch * float(i / cols);
            s.label(x, y + 14, 20, "#c9ced4", steps[i].what);
            s.rect(x, y + 28, 620, 110, 0x9FBBD3FF);
            s.rect(x, y + 138, 620, 206, 0x55585CFF);
            settled(s, steps[i].m, {x + 10, y + 38, 600, 132, 1, 1e6f, 1e6f});
        }
        save(out / "arreglo.html", s, int(W), int(H));
    }
    {
        auto sign = [&](const std::string &id, bool holding) {
            sw::EngineView v = w.view(id, 1, 2);
            v.fault = v.last_chance = false;
            v.stage = 0;
            v.warning = true;
            v.holding = holding;
            v.line = holding ? "Keep it there for now" : w.fault(id).warning->brief;
            return v;
        };
        auto with = [&](sw::EngineView v, auto change) {
            change(v);
            return v;
        };
        const std::vector<Cell> news = {
            {"Señal: aún no ha fallado (5 s)", shown(sign("brake_temp", false), 0)},
            {"Señal, encogida", shown(sign("brake_temp", false), 20)},
            {"Pones el arreglo a tiempo (4 s)", shown(sign("brake_temp", true), 0)},
            {"El fallo no llega (6 s)", shown(with(w.view("brake_temp", -1, 0), [](auto &v) { v.avoided = true; }), 0)},
            {"Primera carrera, sin botón elegido", shown(with(w.view("engine_overheat", 1, 2), [](auto &v) { v.intro = true, v.line = "Switchboard MFD: Cooling Max"; }), 60)},
            {"Primera carrera, con botón", shown(with(w.view("engine_overheat", 1, 2), [](auto &v) { v.intro = true, v.line = "Press your quick fix button"; }), 60)},
            {"Práctica", shown(with(w.view("drs_open", 1, 1), [](auto &v) { v.practice = true; }), 0)},
            {"Práctica: no lo arreglaste", shown(with(w.view("drs_open", 3, 0), [](auto &v) { v.practice = true, v.line = "The fix was Aero DRS disabled"; }), 0)},
            {"Práctica: tu coche no lo lleva", own("Switchboard", "No KERS")},
        };
        Svg s;
        const int cols = 3, rows = int(news.size() + cols - 1) / cols;
        const float cw = 660, ch = 206, W = cw * cols + 40, H = ch * rows + 40;
        s.rect(0, 0, W, H, 0x20242AFF);
        for (size_t i = 0; i < news.size(); ++i) {
            const float x = 40 + cw * float(i % cols), y = 40 + ch * float(i / cols);
            s.label(x, y + 14, 20, "#c9ced4", news[i].what);
            s.rect(x, y + 28, 620, 74, 0x9FBBD3FF);
            s.rect(x, y + 102, 620, 60, 0x55585CFF);
            settled(s, news[i].m, {x + 10, y + 32, 591, 130, 1, 1e6f, 1e6f});
        }
        save(out / "novedades.html", s, int(W), int(H));
    }
    for (const auto &[W, H] : {std::pair{1920, 1080}, {2560, 1440}, {3840, 2160}, {3440, 1440}}) {
        Svg s;
        scene(s, float(W), float(H));
        const float u = std::min(W / 1920.0f, H / 1080.0f);
        settled(s, shown(w.view("bbw", 2, 2, false), 0), {0.02f * W, 0.46f * H, 300 * u, 66 * u, 1, float(W), float(H)});
        save(out / ("pantalla-" + std::to_string(W) + "x" + std::to_string(H) + ".html"), s, W, H);
    }
    std::printf("preview: %zu states in %s\n", cells.size(), out.string().c_str());
    return 0;
}
