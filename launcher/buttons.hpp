// Retour vers le Passe : the buttons drawn the way the player's controller labels them. The drawings are simple shapes and letters
// made for this project (no maker's logo or artwork).
#pragma once

#include <string>
#include <vector>
#include <algorithm>
#include <cstdint>

namespace pads {

enum class Style { keyboard, xbox, playstation, nintendo, steamdeck };
// where the button is on the controller: the game's confirm is the bottom one (the PS2's cross), cancel the right one
enum class Face { bottom, right, left, top };

inline const char *style_name(Style s) {
    switch (s) {
    case Style::keyboard: return "clavier";
    case Style::xbox: return "xbox";
    case Style::playstation: return "playstation";
    case Style::nintendo: return "nintendo";
    case Style::steamdeck: return "steamdeck";
    }
    return "clavier";
}

inline Style style_from(const std::string &s) {
    if (s == "xbox") return Style::xbox;
    if (s == "playstation") return Style::playstation;
    if (s == "nintendo") return Style::nintendo;
    if (s == "steamdeck") return Style::steamdeck;
    return Style::keyboard;
}

// the letter of the button that does that job (bottom: OK, the PS2's cross; right: back, its circle). On Nintendo controllers A
// does OK and B goes back, as on that console (the game swaps them: A jumps).
inline const char *letter(Style s, Face f) {
    static const char *const kXbox[] = {"A", "B", "X", "Y"}, *const kNintendo[] = {"A", "B", "Y", "X"},
                             *const kKeys[] = {"Entree", "Echap", "Suppr", "Tab"};
    switch (s) {
    case Style::xbox: case Style::steamdeck: return kXbox[static_cast<int>(f)];
    case Style::nintendo: return kNintendo[static_cast<int>(f)];
    case Style::keyboard: return kKeys[static_cast<int>(f)];
    default: return "";
    }
}

// the pack's picture for that button (launcher/boutons): "" when the style has none (the keyboard)
inline std::string picture(Style s, Face f) {
    static const char *const kPlay[] = {"ps5_cross_noir", "ps5_circle_noir", "ps5_square_noir", "ps5_triangle_noir"};
    static const char *const kXbox[] = {"xbox_a_couleur", "xbox_b_couleur", "xbox_x_couleur", "xbox_y_couleur"};
    static const char *const kDeck[] = {"a_light", "b_light", "x_light", "y_light"}, *const kNintendo[] = {"a_light", "b_light", "y_light", "x_light"};
    static const char *const kKeys[] = {"clavier/return", "clavier/escape", "clavier/space", "clavier/tab"};  // the launcher's own keys
    const int i = static_cast<int>(f);
    switch (s) {
    case Style::playstation: return kPlay[i];
    case Style::xbox: return kXbox[i];
    case Style::steamdeck: return kDeck[i];
    case Style::nintendo: return kNintendo[i];
    case Style::keyboard: return kKeys[i];
    default: return "";
    }
}

// Draws the button, `size` pixels high, its left edge at x and its middle at cy; returns its width. `pictures`: the pack's folder.
template <class Canvas, class Loader>
int draw(Canvas &c, Style s, Face f, int x, int cy, int size, unsigned dark, unsigned light, const std::string &pictures, Loader load) {
    if (const std::string name = picture(s, f); !name.empty()) {
        const std::vector<std::uint32_t> px = load(pictures, name, size);
        if (!px.empty()) {
            for (int j = 0; j < size; ++j)
                for (int i = 0; i < size; ++i) {
                    const std::uint32_t p = px[static_cast<std::size_t>(j) * size + i];
                    if (p >> 24) c.put(x + i, cy - size / 2 + j, p);
                }
            return size;
        }
    }
    return draw(c, s, f, x, cy, size, dark, light);
}

template <class Canvas>
int draw(Canvas &c, Style s, Face f, int x, int cy, int size, unsigned dark, unsigned light) {
    const int r = size / 2, cx = x + r, t = std::max(2, size / 10);
    if (s == Style::keyboard) {
        const std::string word = letter(s, f);
        const int scale = std::max(1, size / 14), w = Canvas::text_width(scale, word) + size / 2;
        c.box(x, cy - r, w, size, size / 5, light, light);
        c.box(x + t / 2, cy - r + t / 2, w - t, size - t, size / 6, dark, dark);
        c.text(x + size / 4, cy - 4 * scale, scale, word, light);
        return w;
    }
    c.disc(cx, cy, r, light);
    c.disc(cx, cy, r - t / 2, dark);
    if (s == Style::playstation) {
        const int k = r * 5 / 10;
        switch (f) {
        case Face::bottom:  // a cross
            c.line(cx - k, cy - k, cx + k, cy + k, t, light);
            c.line(cx - k, cy + k, cx + k, cy - k, t, light);
            break;
        case Face::right: c.ring(cx, cy, k + t / 2, t, light); break;  // a circle
        case Face::left:  // a square
            c.line(cx - k, cy - k, cx + k, cy - k, t, light);
            c.line(cx + k, cy - k, cx + k, cy + k, t, light);
            c.line(cx + k, cy + k, cx - k, cy + k, t, light);
            c.line(cx - k, cy + k, cx - k, cy - k, t, light);
            break;
        case Face::top:  // a triangle
            c.line(cx, cy - k - t / 2, cx + k + t / 2, cy + k - t / 2, t, light);
            c.line(cx + k + t / 2, cy + k - t / 2, cx - k - t / 2, cy + k - t / 2, t, light);
            c.line(cx - k - t / 2, cy + k - t / 2, cx, cy - k - t / 2, t, light);
            break;
        }
        return size;
    }
    const int scale = std::max(1, size / 12);
    const std::string l = letter(s, f);
    c.text(cx - Canvas::text_width(scale, l) / 2, cy - 4 * scale, scale, l, light);
    return size;
}

}  // namespace pads
