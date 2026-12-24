// A TrueType font's advances in ems (cmap format 4 and hmtx, no kerning), for the host tests and the preview.
#pragma once
#include <fstream>
#include <map>
#include <sstream>
#include <string>
#include <string_view>

struct Ttf {
    std::map<uint32_t, float> adv;
    bool ok = false;

    explicit Ttf(const std::string &path)
    {
        std::ifstream f(path, std::ios::binary);
        std::ostringstream ss;
        ss << f.rdbuf();
        const std::string b = ss.str();
        auto u16 = [&](size_t o) { return o + 2 <= b.size() ? uint32_t((unsigned char)b[o]) << 8 | (unsigned char)b[o + 1] : 0u; };
        auto u32 = [&](size_t o) { return u16(o) << 16 | u16(o + 2); };
        std::map<std::string, uint32_t> t;
        for (uint32_t i = 0; i < u16(4); ++i) t[b.substr(12 + 16 * i, 4)] = u32(12 + 16 * i + 8);
        if (!t.count("cmap") || !t.count("hmtx") || !t.count("hhea") || !t.count("head")) return;
        const float em = float(u16(t["head"] + 18));
        const uint32_t metrics = u16(t["hhea"] + 34);
        for (uint32_t i = 0; i < u16(t["cmap"] + 2); ++i) {
            const uint32_t s = t["cmap"] + u32(t["cmap"] + 4 + 8 * i + 4);
            if (u16(s) != 4) continue;
            const uint32_t n = u16(s + 6) / 2, ends = s + 14, starts = s + 16 + 2 * n, deltas = starts + 2 * n, offs = deltas + 2 * n;
            for (uint32_t k = 0; k < n; ++k)
                for (uint32_t ch = u16(starts + 2 * k); ch <= u16(ends + 2 * k) && ch != 0xFFFF; ++ch) {
                    const uint32_t ro = u16(offs + 2 * k);
                    const uint32_t g = ro ? u16(offs + 2 * k + ro + 2 * (ch - u16(starts + 2 * k)))
                                          : (ch + u16(deltas + 2 * k)) & 0xFFFF;
                    if (g) adv[ch] = float(u16(t["hmtx"] + 4 * std::min(g, metrics - 1))) / em;
                }
        }
        ok = em > 0 && !adv.empty();
    }

    // The width of a UTF-8 text in ems; `missing` counts the letters the font lacks.
    float width(std::string_view s, int *missing = nullptr) const
    {
        float w = 0;
        for (size_t i = 0; i < s.size();) {
            const unsigned char c = (unsigned char)s[i];
            const int n = c < 0x80 ? 1 : c < 0xE0 ? 2 : c < 0xF0 ? 3 : 4;
            uint32_t cp = n == 1 ? c : c & (0xFF >> (n + 1));
            for (int k = 1; k < n && i + k < s.size(); ++k) cp = cp << 6 | ((unsigned char)s[i + k] & 0x3F);
            i += n;
            const auto it = adv.find(cp);
            if (it != adv.end()) w += it->second;
            else if (missing) ++*missing;
        }
        return w;
    }
};
