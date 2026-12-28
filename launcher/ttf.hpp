// Retour vers le Passe : text with real fonts (Orbitron for titles and buttons, Rajdhani for the rest; both SIL Open Font License
// 1.1, launcher/fonts/OFL-*.txt), drawn with stb_truetype (public domain, third_party/stb).
#pragma once

#include <cstdint>
#include <map>
#include <string>
#include <vector>

#include "draw.hpp"

namespace ttf {

enum class Face { title, text };

// UTF-8 to code points
inline std::vector<int> codepoints(const std::string &s) {
    std::vector<int> out;
    for (std::size_t i = 0; i < s.size();) {
        const unsigned char c = static_cast<unsigned char>(s[i]);
        int cp = c, n = 0;
        if (c >= 0xF0) cp = c & 7, n = 3;
        else if (c >= 0xE0) cp = c & 15, n = 2;
        else if (c >= 0xC0) cp = c & 31, n = 1;
        ++i;
        for (; n > 0 && i < s.size(); --n, ++i) cp = cp << 6 | (static_cast<unsigned char>(s[i]) & 63);
        out.push_back(cp);
    }
    return out;
}

// Draws `text` with its top left at (x, y), `px` pixels high; returns the width. `bold` draws it twice, a pixel apart.
int draw(ui::Canvas *c, Face face, int x, int y, int px, const std::string &text, std::uint32_t color, bool bold = false);
inline int width(Face face, int px, const std::string &text) { return draw(nullptr, face, 0, 0, px, text, 0, false); }
// the same, upper case (the titles and buttons are in capitals, as in the art direction); accents kept
std::string upper(const std::string &text);

}  // namespace ttf
