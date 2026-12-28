#include "ttf.hpp"

#include <cmath>

#define STB_TRUETYPE_IMPLEMENTATION
#define STBTT_STATIC
#include "../third_party/stb/stb_truetype.h"

namespace ttf {
namespace {

#include "fonts.inc"

struct Glyph {
    int w = 0, h = 0, xoff = 0, yoff = 0, advance = 0;
    std::vector<unsigned char> alpha;
};

struct Font {
    stbtt_fontinfo info{};
    bool ok = false;
    std::map<std::pair<int, int>, Glyph> cache;  // (size, code point)
    explicit Font(const unsigned char *data) { ok = stbtt_InitFont(&info, data, stbtt_GetFontOffsetForIndex(data, 0)) != 0; }
    const Glyph &glyph(int px, int cp) {
        auto it = cache.find({px, cp});
        if (it != cache.end()) return it->second;
        Glyph g;
        const float scale = stbtt_ScaleForPixelHeight(&info, static_cast<float>(px));
        int adv = 0, lsb = 0;
        stbtt_GetCodepointHMetrics(&info, cp, &adv, &lsb);
        g.advance = static_cast<int>(std::lround(adv * scale));
        unsigned char *bmp = stbtt_GetCodepointBitmap(&info, scale, scale, cp, &g.w, &g.h, &g.xoff, &g.yoff);
        if (bmp) {
            g.alpha.assign(bmp, bmp + static_cast<std::size_t>(g.w) * g.h);
            stbtt_FreeBitmap(bmp, nullptr);
        }
        return cache.emplace(std::make_pair(px, cp), std::move(g)).first->second;
    }
    int ascent(int px) {
        int a, d, l;
        stbtt_GetFontVMetrics(&info, &a, &d, &l);
        return static_cast<int>(std::lround(a * stbtt_ScaleForPixelHeight(&info, static_cast<float>(px))));
    }
};

Font &font(Face f) {
    static Font title(kOrbitron), text(kRajdhani);
    return f == Face::title ? title : text;
}

}  // namespace

std::string upper(const std::string &text) {
    std::string out;
    for (std::size_t i = 0; i < text.size(); ++i) {
        const unsigned char c = static_cast<unsigned char>(text[i]);
        if (c == 0xC3 && i + 1 < text.size()) {  // é è ê à â ç ô û ù î ï -> capitals (Latin-1 lower range 0xA0-0xBF in UTF-8)
            const unsigned char d = static_cast<unsigned char>(text[i + 1]);
            out += static_cast<char>(c);
            out += static_cast<char>(d >= 0xA0 && d <= 0xBE && d != 0xB7 ? d - 0x20 : d);
            ++i;
        } else
            out += static_cast<char>(std::toupper(c));
    }
    return out;
}

int draw(ui::Canvas *c, Face face, int x, int y, int px, const std::string &text, std::uint32_t color, bool bold) {
    Font &f = font(face);
    if (!f.ok) return 0;
    const int base = y + f.ascent(px);
    int pen = x;
    for (const int cp : codepoints(text)) {
        const Glyph &g = f.glyph(px, cp);
        if (c)
            for (int pass = 0; pass < (bold ? 2 : 1); ++pass)
                for (int j = 0; j < g.h; ++j)
                    for (int i = 0; i < g.w; ++i) {
                        const int a = g.alpha[static_cast<std::size_t>(j) * g.w + i];
                        if (!a) continue;
                        const int ca = static_cast<int>(color >> 24) * a / 255;
                        c->put(pen + g.xoff + i + pass, base + g.yoff + j, (color & 0xFFFFFFu) | static_cast<std::uint32_t>(ca) << 24);
                    }
        pen += g.advance + (bold ? 1 : 0);
    }
    return pen - x;
}

}  // namespace ttf
