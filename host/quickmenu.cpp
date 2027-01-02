#include "quickmenu.hpp"
#include "lang.hpp"

#include "ps2/lyoko.hpp"

#include <algorithm>
#include <cstdio>
#include <map>
#include <cmath>
#include <cstring>
#include "ps2/debug_flags.hpp"

namespace quickmenu {
namespace {

// The font: 5 x 8 pixels per letter, printable ASCII (32 to 126), drawn for this project (no font file, no licence to carry). One letter a
// line, its 8 rows from the top separated by spaces, '#' a lit pixel. Capitals and digits use rows 0 to 6; row 7 is for the tails of
// g, j, p, q, y and the comma.
constexpr const char *kFont[95] = {
    "..... ..... ..... ..... ..... ..... ..... .....",  // space
    "..#.. ..#.. ..#.. ..#.. ..#.. ..... ..#.. .....",  // !
    ".#.#. .#.#. ..... ..... ..... ..... ..... .....",  // "
    ".#.#. .#.#. ##### .#.#. ##### .#.#. .#.#. .....",  // #
    "..#.. .#### #.#.. .###. ..#.# ####. ..#.. .....",  // $
    "##... ##..# ...#. ..#.. .#... #..## ...## .....",  // %
    ".##.. #..#. #.#.. .#... #.#.# #..#. .##.# .....",  // &
    "..#.. ..#.. ..... ..... ..... ..... ..... .....",  // '
    "...#. ..#.. .#... .#... .#... ..#.. ...#. .....",  // (
    ".#... ..#.. ...#. ...#. ...#. ..#.. .#... .....",  // )
    "..... ..#.. #.#.# .###. #.#.# ..#.. ..... .....",  // *
    "..... ..#.. ..#.. ##### ..#.. ..#.. ..... .....",  // +
    "..... ..... ..... ..... ..... .##.. ..#.. .#...",  // ,
    "..... ..... ..... ##### ..... ..... ..... .....",  // -
    "..... ..... ..... ..... ..... .##.. .##.. .....",  // .
    "..... ....# ...#. ..#.. .#... #.... ..... .....",  // /
    ".###. #...# #..## #.#.# ##..# #...# .###. .....",  // 0
    "..#.. .##.. ..#.. ..#.. ..#.. ..#.. .###. .....",  // 1
    ".###. #...# ....# ...#. ..#.. .#... ##### .....",  // 2
    "##### ...#. ..#.. ...#. ....# #...# .###. .....",  // 3
    "...#. ..##. .#.#. #..#. ##### ...#. ...#. .....",  // 4
    "##### #.... ####. ....# ....# #...# .###. .....",  // 5
    "..##. .#... #.... ####. #...# #...# .###. .....",  // 6
    "##### ....# ...#. ..#.. .#... .#... .#... .....",  // 7
    ".###. #...# #...# .###. #...# #...# .###. .....",  // 8
    ".###. #...# #...# .#### ....# ...#. .##.. .....",  // 9
    "..... .##.. .##.. ..... .##.. .##.. ..... .....",  // :
    "..... .##.. .##.. ..... .##.. ..#.. .#... .....",  // ;
    "...#. ..#.. .#... #.... .#... ..#.. ...#. .....",  // <
    "..... ..... ##### ..... ##### ..... ..... .....",  // =
    ".#... ..#.. ...#. ....# ...#. ..#.. .#... .....",  // >
    ".###. #...# ....# ...#. ..#.. ..... ..#.. .....",  // ?
    ".###. #...# ....# .##.# #.#.# #.#.# .###. .....",  // @
    ".###. #...# #...# ##### #...# #...# #...# .....",  // A
    "####. #...# #...# ####. #...# #...# ####. .....",  // B
    ".###. #...# #.... #.... #.... #...# .###. .....",  // C
    "####. #...# #...# #...# #...# #...# ####. .....",  // D
    "##### #.... #.... ####. #.... #.... ##### .....",  // E
    "##### #.... #.... ####. #.... #.... #.... .....",  // F
    ".###. #...# #.... #.### #...# #...# .#### .....",  // G
    "#...# #...# #...# ##### #...# #...# #...# .....",  // H
    ".###. ..#.. ..#.. ..#.. ..#.. ..#.. .###. .....",  // I
    "..### ...#. ...#. ...#. ...#. #..#. .##.. .....",  // J
    "#...# #..#. #.#.. ##... #.#.. #..#. #...# .....",  // K
    "#.... #.... #.... #.... #.... #.... ##### .....",  // L
    "#...# ##.## #.#.# #.#.# #...# #...# #...# .....",  // M
    "#...# #...# ##..# #.#.# #..## #...# #...# .....",  // N
    ".###. #...# #...# #...# #...# #...# .###. .....",  // O
    "####. #...# #...# ####. #.... #.... #.... .....",  // P
    ".###. #...# #...# #...# #.#.# #..#. .##.# .....",  // Q
    "####. #...# #...# ####. #.#.. #..#. #...# .....",  // R
    ".#### #.... #.... .###. ....# ....# ####. .....",  // S
    "##### ..#.. ..#.. ..#.. ..#.. ..#.. ..#.. .....",  // T
    "#...# #...# #...# #...# #...# #...# .###. .....",  // U
    "#...# #...# #...# #...# #...# .#.#. ..#.. .....",  // V
    "#...# #...# #...# #.#.# #.#.# #.#.# .#.#. .....",  // W
    "#...# #...# .#.#. ..#.. .#.#. #...# #...# .....",  // X
    "#...# #...# .#.#. ..#.. ..#.. ..#.. ..#.. .....",  // Y
    "##### ....# ...#. ..#.. .#... #.... ##### .....",  // Z
    ".###. .#... .#... .#... .#... .#... .###. .....",  // [
    "..... #.... .#... ..#.. ...#. ....# ..... .....",  // backslash
    ".###. ...#. ...#. ...#. ...#. ...#. .###. .....",  // ]
    "..#.. .#.#. #...# ..... ..... ..... ..... .....",  // ^
    "..... ..... ..... ..... ..... ..... ##### .....",  // _
    ".#... ..#.. ..... ..... ..... ..... ..... .....",  // `
    "..... ..... .###. ....# .#### #...# .#### .....",  // a
    "#.... #.... #.##. ##..# #...# #...# ####. .....",  // b
    "..... ..... .###. #.... #.... #...# .###. .....",  // c
    "....# ....# .##.# #..## #...# #...# .#### .....",  // d
    "..... ..... .###. #...# ##### #.... .###. .....",  // e
    "..##. .#..# .#... ###.. .#... .#... .#... .....",  // f
    "..... ..... .#### #...# #...# .#### ....# .###.",  // g
    "#.... #.... #.##. ##..# #...# #...# #...# .....",  // h
    "..#.. ..... .##.. ..#.. ..#.. ..#.. .###. .....",  // i
    "...#. ..... ..##. ...#. ...#. ...#. #..#. .##..",  // j
    "#.... #.... #..#. #.#.. ##... #.#.. #..#. .....",  // k
    ".##.. ..#.. ..#.. ..#.. ..#.. ..#.. .###. .....",  // l
    "..... ..... ##.#. #.#.# #.#.# #.#.# #.#.# .....",  // m
    "..... ..... #.##. ##..# #...# #...# #...# .....",  // n
    "..... ..... .###. #...# #...# #...# .###. .....",  // o
    "..... ..... ####. #...# #...# ####. #.... #....",  // p
    "..... ..... .#### #...# #...# .#### ....# ....#",  // q
    "..... ..... #.##. ##..# #.... #.... #.... .....",  // r
    "..... ..... .###. #.... .###. ....# ####. .....",  // s
    ".#... .#... ###.. .#... .#... .#..# ..##. .....",  // t
    "..... ..... #...# #...# #...# #..## .##.# .....",  // u
    "..... ..... #...# #...# #...# .#.#. ..#.. .....",  // v
    "..... ..... #...# #...# #.#.# #.#.# .#.#. .....",  // w
    "..... ..... #...# .#.#. ..#.. .#.#. #...# .....",  // x
    "..... ..... #...# #...# #...# .#### ....# .###.",  // y
    "..... ..... ##### ...#. ..#.. .#... ##### .....",  // z
    "...#. ..#.. ..#.. .#... ..#.. ..#.. ...#. .....",  // {
    "..#.. ..#.. ..#.. ..#.. ..#.. ..#.. ..#.. .....",  // |
    ".#... ..#.. ..#.. ...#. ..#.. ..#.. .#... .....",  // }
    "..... ..... .#... #.#.# ...#. ..... ..... .....",  // ~
};

constexpr int kEntries = 27;
constexpr Command kCommands[kEntries] = {Command::resume,     Command::save,         Command::load,       Command::renderer,     Command::scale,        Command::widescreen,
                                         Command::fullscreen, Command::vsync, Command::films16, Command::skip_films, Command::pad, Command::look,         Command::sharp_2d,   Command::view,         Command::stick_camera,
                                         Command::invert_y,   Command::camera_speed, Command::free_camera, Command::heroes,      Command::overscan,
                                         Command::cheats,     Command::keys,         Command::change_keys,  Command::quit, Command::mouse_camera, Command::volume, Command::defaults};
// the program's key for the same thing, shown dim at the right end of the entry
constexpr const char *kKeys[kEntries] = {"F1", "F5", "F8", "", "", "", "F11", "", "", "", "", "F2", "", "", "", "", "", "L3+R3", "", "", "", "", "", "", "", "", ""};
constexpr int kVisibleRows = 11;  // lines of the keys page shown at once; the page scrolls
constexpr int kKeysPageChars = 58;

constexpr std::uint32_t rgba(int r, int g, int b, int a) {
    return static_cast<std::uint32_t>(r) | static_cast<std::uint32_t>(g) << 8 | static_cast<std::uint32_t>(b) << 16 | static_cast<std::uint32_t>(a) << 24;
}
// Our own look, made to sit well over this game: a deep blue-green glass panel with a light edge, rounded bars, the chosen one in gold.
constexpr std::uint32_t kPanel = rgba(6, 30, 40, 228), kPanelLow = rgba(4, 18, 28, 236), kFrame = rgba(110, 214, 222, 255),
                        kTitle = rgba(250, 236, 196, 255), kText = rgba(232, 244, 248, 255), kBar = rgba(244, 190, 84, 250),
                        kBarLow = rgba(214, 140, 44, 250), kBarText = rgba(30, 20, 8, 255), kDim = rgba(128, 168, 180, 255),
                        kBarDim = rgba(110, 70, 20, 255), kRow = rgba(24, 78, 104, 232), kRowLow = rgba(14, 52, 76, 232),
                        kRowDim = rgba(16, 46, 60, 200), kShadow = rgba(0, 0, 0, 160);

std::uint32_t mix(std::uint32_t a, std::uint32_t b, int t, int n) {  // a to b, t of n
    std::uint32_t out = 0;
    for (int k = 0; k < 32; k += 8) {
        const int x = static_cast<int>(a >> k & 255), y = static_cast<int>(b >> k & 255);
        out |= static_cast<std::uint32_t>(x + (y - x) * t / std::max(1, n)) << k;
    }
    return out;
}

struct Canvas {
    Picture &p;
    void fill(int x, int y, int w, int h, std::uint32_t color) {
        const int x0 = std::max(0, x), y0 = std::max(0, y), x1 = std::min(p.width, x + w), y1 = std::min(p.height, y + h);
        for (int j = y0; j < y1; ++j) std::fill(p.rgba.begin() + j * p.width + x0, p.rgba.begin() + j * p.width + x1, color);
    }
    // a rounded box, `top` at its top and `low` at its bottom; the corners' edge pixels are partly see-through
    void box(int x, int y, int w, int h, int r, std::uint32_t top, std::uint32_t low) {
        r = std::min({r, w / 2, h / 2});
        for (int j = 0; j < h; ++j) {
            if (y + j < 0 || y + j >= p.height) continue;
            const std::uint32_t color = mix(top, low, j, h - 1);
            for (int i = 0; i < w; ++i) {
                if (x + i < 0 || x + i >= p.width) continue;
                int dx = i < r ? r - i : i >= w - r ? i - (w - r - 1) : 0, dy = j < r ? r - j : j >= h - r ? j - (h - r - 1) : 0;
                int cover = 4;
                if (dx && dy) {
                    cover = 0;
                    for (int sy = 0; sy < 2; ++sy)
                        for (int sx = 0; sx < 2; ++sx) {
                            const int fx = 4 * dx - 1 - 2 * sx, fy = 4 * dy - 1 - 2 * sy;
                            cover += fx * fx + fy * fy <= 16 * r * r;
                        }
                }
                if (!cover) continue;
                std::uint32_t &d = p.rgba[static_cast<std::size_t>(y + j) * p.width + x + i];
                const std::uint32_t a = (color >> 24) * cover / 4;
                d = cover == 4 || (d >> 24) == 0 ? (color & 0xFFFFFFu) | a << 24 : mix(d, color, cover, 4);
            }
        }
    }
    // the panel: light edge, glass inside; the picture is cleared first (outside the corners stays see-through)
    void panel(int s) {
        std::fill(p.rgba.begin(), p.rgba.end(), 0u);
        const int r = 7 * s, edge = std::max(1, s);
        box(0, 0, p.width, p.height, r, kFrame, mix(kFrame, kPanel, 1, 2));
        box(edge, edge, p.width - 2 * edge, p.height - 2 * edge, r - edge, kPanel, kPanelLow);
    }
    // a row: a capsule, gold when chosen
    void row(int x, int y, int w, int h, bool lit, bool usable) {
        if (lit) box(x, y, w, h, h / 2, kBar, kBarLow);
        else box(x, y, w, h, h / 2, usable ? kRow : kRowDim, usable ? kRowLow : kRowDim);
    }
    void line_across(int x, int y, int w, int s) { box(x, y, w, std::max(1, s / 2), 0, mix(kFrame, kPanel, 1, 3), mix(kFrame, kPanel, 1, 3)); }
    // text with a soft shadow, for over the glass
    void text_lit(int x, int y, int s, const std::string &line, std::uint32_t color) {
        text(x + std::max(1, s / 2), y + std::max(1, s / 2), s, line, kShadow);
        text(x, y, s, line, color);
    }
    // one letter is 5 x 8 pixels of the font, each `s` x `s` screen pixels; a letter is 6 font pixels wide with its gap
    void text(int x, int y, int s, const std::string &line, std::uint32_t color) {
        for (unsigned char c : line) {
            const char *glyph = kFont[(c >= 32 && c <= 126 ? c : '?') - 32];
            for (int row = 0; row < 8; ++row)
                for (int col = 0; col < 5; ++col)
                    if (glyph[row * 6 + col] == '#') fill(x + col * s, y + row * s, s, s, color);
            x += 6 * s;
        }
    }
};

bool of_the_picture(Command c) { return c == Command::look || c == Command::sharp_2d || c == Command::overscan; }

std::string entry_text(int i, const Values &v, bool quit_armed, bool usable, bool defaults_armed = false) {
    const ps2::lyoko::Settings &g = ps2::lyoko::g_settings;
    const auto choice = [](const char *name, const std::string &value) { return std::string(name) + ":  < " + value + " >"; };
    const auto yes = [](bool on) { return std::string(on ? lang::tr("oui") : lang::tr("non")); };
    switch (kCommands[i]) {
    case Command::resume: return lang::tr("Reprendre");
    case Command::save: return lang::tr("Sauvegarde rapide");
    case Command::load: return lang::tr("Chargement rapide");
    case Command::renderer: return usable ? choice(lang::tr("Moteur graphique"), v.renderer) : lang::tr("Moteur graphique: un seul dans ce programme");
    case Command::look: return usable ? choice(lang::tr("Filtre de l'image"), v.look) : lang::tr("Filtre de l'image: indisponible");
    case Command::scale: return choice(lang::tr("Resolution"), "x" + std::to_string(std::max(v.scale_next, 1)) + (v.scale_next >= 3 && v.renderer == lang::tr("ancien") ? lang::tr(" (lourd)") : ""));
    case Command::sharp_2d: {
        if (!usable) return lang::tr("Textes et menus: indisponible");
        static const char *const kNames[] = {lang::tr("doux"), lang::tr("net"), lang::tr("tres net")};
        return choice(lang::tr("Textes et menus"), kNames[std::clamp(v.sharp_next, 0, 2)]) + (v.sharp_next != v.sharp_now ? lang::tr(" au redemarrage") : "");
    }
    case Command::overscan: {
        if (!usable) return lang::tr("Rogner les bords: indisponible");
        static const char *const kCrop[] = {lang::tr("non"), "3%", "5%", "7%", "10%"};
        return choice(lang::tr("Rogner les bords"), kCrop[std::clamp(v.overscan, 0, 4)]);
    }
    case Command::widescreen: return choice(lang::tr("Format"), v.widescreen ? "16:9" : "4:3");
    case Command::fullscreen: return choice(lang::tr("Plein ecran"), yes(v.fullscreen));
    case Command::vsync: return choice(lang::tr("Synchro verticale"), yes(g.vsync.load()));
    case Command::pad: {
        static const char *const kPads[] = {lang::tr("automatique"), lang::tr("clavier"), "Xbox", "PlayStation", "Nintendo", "Steam Deck"};
        return choice(lang::tr("Manette"), kPads[std::clamp(g.pad.load(), 0, 5)]);
    }
    case Command::mouse_camera:
        if (!v.keyboard) return lang::tr("Jouer a la souris: au clavier seulement");
        return choice(lang::tr("Jouer a la souris"), yes(v.mouse_stick == 2));
    case Command::skip_films: return choice(lang::tr("Passer les films"), g.skip_hold.load() ? lang::tr("maintenir 3 s") : lang::tr("un appui"));
    case Command::films16: {
        static const char *const kFilms[] = {lang::tr("4:3 d'origine"), lang::tr("recadres"), lang::tr("etendus")};
        return choice(lang::tr("Films en 16:9"), kFilms[std::clamp(g.films16.load(), 0, 2)]);
    }
    case Command::view: {
        static const char *const kView[] = {lang::tr("d'origine"), "x1.5", "x2", "x4"};
        return choice(lang::tr("Distance de vue"), kView[std::clamp(g.view.load(), 0, 3)]);
    }
    case Command::stick_camera: return choice(lang::tr("Camera au stick droit"), yes(g.stick_camera.load()));
    case Command::invert_y: return choice(lang::tr("Inverser haut / bas"), yes(g.invert_y.load()));
    case Command::camera_speed: return choice(lang::tr("Vitesse de la camera"), std::to_string(g.speed.load()));
    case Command::free_camera: return choice(lang::tr("Camera libre"), yes(g.free_camera_key.load()));  // L3 + R3 allowed
    case Command::heroes: return choice(lang::tr("Personnages a la croix"), yes(g.dpad_heroes.load()));
    case Command::cheats: return lang::tr("Codes de triche");
    case Command::volume: {
        const int vol = std::clamp(g.volume.load(), 0, 10);
        return choice(lang::tr("Volume"), vol == 0 ? std::string(lang::tr("coupe")) : std::to_string(vol * 10) + " %");
    }
    case Command::defaults:
        return defaults_armed ? lang::tr("Vraiment tout remettre ?  ") + v.ok_word : lang::tr("Retablir les reglages par defaut");
    case Command::keys: return lang::tr("Voir les touches");
    case Command::change_keys: return lang::tr("Changer les touches");
    case Command::quit: return quit_armed ? lang::tr("Vraiment quitter ?  ") + v.ok_word : lang::tr("Quitter le jeu");
    default: return "";
    }
}

}  // namespace

bool Menu::usable(int entry) const { return kCommands[entry] == Command::renderer ? renderer_entry_ : picture_entries_ || !of_the_picture(kCommands[entry]); }

constexpr int kCheatRows = 9;  // 8 codes and Back

// the game look's sections: their title and their entries (indices in kCommands); the last one opens the cheats page
struct Section {
    const char *title;
    int entries[12];
    int count;
};
// each section ends with "Retablir les reglages par defaut" (26), which puts back its own settings
constexpr Section kSections[] = {
    // format, resolution, full screen, vertical sync, draw distance, renderer, picture filter, text and menus, crop, 16:9 films
    {"AFFICHAGE ET GRAPHISMES", {5, 4, 6, 7, 13, 3, 11, 12, 19, 8, 26}, 11},
    // controller, playing with the mouse, right stick, invert, camera speed, characters on the d-pad, change the keys
    {"COMMANDES ET TOUCHES", {10, 24, 14, 15, 16, 18, 22, 26}, 8},
    {"SON", {25, 26}, 2},  // volume
    // free camera, skipping the films, the cheats page, quit
    {"JEU ET TRICHES", {17, 9, 20, 26, 23}, 5},
};
constexpr int kSectionCount = 4;
constexpr int kFirstPageLines = kSectionCount + 1;  // the sections, then Reprendre (the game's frame has five bars)
constexpr int kCheatsSection = 3;

void Menu::set_game_look(bool on) {
    if (on == game_look_) return;
    game_look_ = on;
    section_ = -1;
    if (page_ == Page::main) selected_ = 0;
}

int Menu::entry_of(int line) const {
    if (section_ < 0 || section_ >= kSectionCount) return line;
    const Section &s = kSections[section_];
    return s.entries[std::clamp(line, 0, std::max(0, s.count - 1))];
}

int Menu::count() const {
    if (page_ == Page::keys) return key_rows_ + 2;
    if (page_ == Page::cheats) return kCheatRows;
    if (game_look_) return section_ < 0 ? kFirstPageLines : kSections[section_].count;
    return kEntries;
}

void Menu::fit() {
    const int shown = std::min(key_rows_, kVisibleRows);
    if (selected_ < key_rows_) {
        if (selected_ < top_) top_ = selected_;
        if (selected_ >= top_ + shown) top_ = selected_ - shown + 1;
    }
    top_ = std::clamp(top_, 0, std::max(0, key_rows_ - shown));
}

bool Menu::back() {
    if (game_look_ && page_ == Page::main && section_ >= 0) {  // a section: back to the first page, on that section
        selected_ = section_;
        section_ = -1;
        quit_armed_ = false;
        return true;
    }
    if (page_ == Page::main) return false;
    if (game_look_ && page_ == Page::cheats) {
        page_ = Page::main;
        section_ = kCheatsSection;
        selected_ = main_selected_;
        return true;
    }
    page_ = Page::main;
    selected_ = main_selected_;
    capturing_ = false;
    defaults_armed_ = false;
    return true;
}

void Menu::open() {
    open_ = true;
    quit_armed_ = false;
    page_ = Page::main;
    capturing_ = false;
    defaults_armed_ = false;
    top_ = 0;
    section_ = -1;
    selected_ = 0;  // always starts on Resume, so a second press of the key that opened it gives the game back
}

void Menu::move(int delta) {
    quit_armed_ = false;
    defaults_armed_ = false;
    const int n = count();
    selected_ = (selected_ + delta % n + n) % n;
    for (int tries = 0; page_ == Page::main && !(game_look_ && section_ < 0) && !usable(entry_of(selected_)) && tries < n; ++tries)
        selected_ = (selected_ + (delta < 0 ? n - 1 : 1)) % n;
    if (page_ == Page::keys) fit();
}

Command Menu::choose() {
    if (page_ == Page::cheats) {
        if (selected_ == kCheatRows - 1) {
            back();
            return Command::none;
        }
        return Command::cheat;
    }
    if (page_ == Page::keys) {
        if (selected_ < key_rows_) {
            capturing_ = true;
            return Command::key_edit;
        }
        if (selected_ == key_rows_) {
            if (!defaults_armed_) {
                defaults_armed_ = true;  // asks once
                return Command::none;
            }
            defaults_armed_ = false;
            return Command::key_defaults;
        }
        back();
        return Command::none;
    }
    if (game_look_ && section_ < 0) {  // the first page: open the section, or Reprendre
        if (selected_ >= kSectionCount) return Command::resume;
        section_ = selected_;
        selected_ = 0;
        while (selected_ < kSections[section_].count - 1 && !usable(entry_of(selected_))) ++selected_;
        return Command::none;
    }
    Command c = kCommands[entry_of(selected_)];
    if (c == Command::defaults) {  // asks once, like Quit
        if (defaults_armed_) {
            defaults_armed_ = false;
            return c;
        }
        defaults_armed_ = true;
        return Command::none;
    }
    if (c == Command::cheats) {
        main_selected_ = selected_;
        page_ = Page::cheats;
        selected_ = 0;
        return c;
    }
    // "Voir les touches" shows the same page (the keys in force, in the game's look and language; a click changes one)
    if (c == Command::keys) c = Command::change_keys;
    if (c == Command::change_keys) {
        main_selected_ = selected_;
        page_ = Page::keys;
        selected_ = 0;
        top_ = 0;
        capturing_ = false;
        defaults_armed_ = false;
        return c;
    }
    if (c != Command::quit) return c;
    if (quit_armed_) return c;
    quit_armed_ = true;  // asks once
    return Command::none;
}

Command Menu::side() const {
    if (page_ == Page::cheats) return selected_ < 4 ? Command::cheat : Command::none;
    if (page_ == Page::keys) return Command::none;
    if (game_look_ && section_ < 0) return Command::none;
    const Command c = kCommands[entry_of(selected_)];
    return c == Command::look || c == Command::renderer || c == Command::scale || c == Command::sharp_2d || c == Command::overscan ||
                   c == Command::widescreen || c == Command::fullscreen || c == Command::vsync || c == Command::films16 || c == Command::pad || c == Command::skip_films || c == Command::view || c == Command::stick_camera ||
                   c == Command::invert_y || c == Command::camera_speed || c == Command::free_camera || c == Command::heroes || c == Command::mouse_camera ||
                   c == Command::volume
               ? c
               : Command::none;
}

bool Menu::select_at(int x, int y) {
    if (page_ == Page::cheats) {
        if (game_shown_) {
            if (entry_h_ <= 0 || x < entry_x_ || x >= entry_x_ + entry_w_ || y < entry_y_ || y >= entry_y_ + game_shown_ * entry_h_) return false;
            selected_ = std::min(kCheatRows - 1, game_top_ + (y - entry_y_) / entry_h_);
            return true;
        }
        if (entry_h_ <= 0 || x < entry_x_ || x >= entry_x_ + entry_w_ || y < entry_y_ || y >= entry_y_ + kCheatRows * entry_h_) return false;
        selected_ = (y - entry_y_) / entry_h_;
        return true;
    }
    if (page_ == Page::keys) {
        if (capturing_ || entry_h_ <= 0 || x < entry_x_ || x >= entry_x_ + entry_w_) return false;
        int now = -1;
        if (y >= rows_y_ && y < rows_y_ + keys_shown_ * entry_h_) now = top_ + (y - rows_y_) / entry_h_;
        else if (y >= footer_y_ && y < footer_y_ + 2 * entry_h_) now = key_rows_ + (y - footer_y_) / entry_h_;
        if (now < 0) return false;
        if (now != selected_) defaults_armed_ = false;
        selected_ = now;
        return true;
    }
    const int rows = game_shown_ ? game_shown_ : kEntries;
    if (entry_h_ <= 0 || x < entry_x_ || x >= entry_x_ + entry_w_ || y < entry_y_ || y >= entry_y_ + rows * entry_h_) return false;
    const int now = (game_shown_ ? game_top_ : 0) + (y - entry_y_) / entry_h_;
    if (now >= count()) return false;
    if (!(game_look_ && section_ < 0) && !usable(entry_of(now))) return false;
    if (now != selected_) quit_armed_ = false;
    selected_ = now;
    return true;
}

void Menu::draw_keys(int window_width, int window_height, const Values &values, Picture &out) {
    static const std::string kTitleText = lang::tr("CHANGER LES TOUCHES");
    const std::string kHint = lang::tr("Entree / clic : changer     ") + values.back_word + lang::tr(" : retour");
    static const std::string kFixed = lang::tr("Reservees : F1 F2 F5 F6 F7 F8 F9 F11"), kCapture = lang::tr("Appuie sur une touche... (Echap : annuler)");
    key_rows_ = static_cast<int>(values.key_rows.size());
    fit();
    const int n = key_rows_, shown = std::min(n, kVisibleRows);
    keys_shown_ = shown;
    const int pad = 8, bar_h = 12, bar_pad = 5, label_chars = 28, keys_chars = 29;  // (the longest name: "Croix directionnelle gauche")
    const int units_w = 2 * pad + 2 * bar_pad + kKeysPageChars * 6;
    const int units_h = pad + 8 + 12 + shown * bar_h + 3 + 2 * bar_h + 11 + 12 + 12 + 8 + pad;
    const int s = std::clamp(std::min(window_height * 4 / 5 / units_h, window_width * 23 / 25 / units_w), 1, 6);
    out.width = units_w * s;
    out.height = units_h * s;
    out.x = std::max(0, (window_width - out.width) / 2);
    out.y = std::max(0, (window_height - out.height) / 2);
    out.rgba.assign(static_cast<std::size_t>(out.width) * out.height, kPanel);
    Canvas c{out};
    c.panel(s);
    const auto fit_text = [](const std::string &t, std::size_t max) { return t.size() <= max ? t : t.substr(0, max - 3) + "..."; };
    const int text_x = (pad + bar_pad) * s, inner_w = out.width - 2 * pad * s;
    int y = pad * s;
    c.text_lit((out.width - static_cast<int>(kTitleText.size()) * 6 * s) / 2, y, s, kTitleText, kTitle);
    if (n > shown) {
        const std::string where = std::to_string(top_ + 1) + "-" + std::to_string(top_ + shown) + " / " + std::to_string(n);
        c.text(out.width - text_x - static_cast<int>(where.size()) * 6 * s + s, y, s, where, kDim);
    }
    y += 8 * s + 6 * s;
    c.line_across(pad * s, y, inner_w, s);
    y += 6 * s;
    entry_x_ = out.x + pad * s;
    entry_w_ = inner_w;
    entry_h_ = bar_h * s;
    rows_y_ = out.y + y;
    const auto line = [&](int index, const std::string &left, const std::string &right) {
        const bool lit = index == selected_;
        c.row(pad * s, y + s / 2, inner_w, bar_h * s - s, lit, true);
        const std::uint32_t color = lit ? kBarText : kText;
        c.text(text_x, y + 2 * s, s, left, color);
        if (!right.empty()) c.text(text_x + (label_chars + 1) * 6 * s, y + 2 * s, s, fit_text(right, keys_chars), color);
        y += bar_h * s;
    };
    for (int r = 0; r < shown; ++r) {
        const int index = top_ + r;
        const Values::KeyRow &row = values.key_rows[index];
        if (index == selected_ && capturing_) line(index, kCapture, "");
        else line(index, row.label, row.keys);
    }
    y += 3 * s;
    footer_y_ = out.y + y;
    line(n, defaults_armed_ ? lang::tr("Vraiment remettre les touches d'origine ?") : lang::tr("Remettre les touches d'origine"), "");
    line(n + 1, lang::tr("Retour"), "");
    y += 5 * s;
    c.line_across(pad * s, y, inner_w, s);
    y += 6 * s;
    c.text(text_x, y, s, fit_text(values.key_note, kKeysPageChars), kTitle);
    y += 12 * s;
    c.text(text_x, y, s, kHint, kDim);
    y += 12 * s;
    c.text(text_x, y, s, kFixed, kDim);
}

void Menu::draw_cheats(int window_width, int window_height, const Values &values, Picture &out) {
    static const std::string kTitleText = lang::tr("CODES DE TRICHE");
    const std::string kHint = values.ok_word + lang::tr(" : OK    Gauche / droite : changer    ") + values.back_word + lang::tr(" : retour");
    const auto choice = [](const char *name, const std::string &value) { return std::string(name) + ":  < " + value + " >"; };
    const auto yes = [](bool on) { return std::string(on ? lang::tr("oui") : lang::tr("non")); };
    const std::string lines[kCheatRows] = {
        choice(lang::tr("Dommages accrus"), yes(values.cheats & 0x1)),
        choice(lang::tr("Vitesse acceleree"), yes(values.cheats & 0x80)),
        choice(lang::tr("Energie infinie"), yes(values.cheats & 0x100)),
        choice(lang::tr("Configuration des touches"), values.config_b ? "B" : "A"),
        lang::tr("Gagner 900 000 points"),
        lang::tr("Debloquer tous les bonus"),
        lang::tr("Debloquer tous les goodies"),
        lang::tr("Debloquer toutes les specialites"),
        lang::tr("Retour")};
    const std::string note = values.cheat_note.empty() ? (values.cheat_waiting ? lang::tr("En attente : se fait dans un niveau, a l'usine ou sur l'ordinateur.") : "")
                                                       : values.cheat_note;
    std::size_t chars = std::max(kTitleText.size(), kHint.size());
    for (const std::string &l : lines) chars = std::max(chars, l.size() + 2);
    chars = std::max<std::size_t>(chars, 66);
    const int pad = 8, bar_h = 14, bar_pad = 5;
    const int units_w = 2 * pad + 2 * bar_pad + static_cast<int>(chars) * 6;
    const int units_h = pad + 8 + 12 + kCheatRows * bar_h + 11 + 8 + 2 * 11 + pad;
    const int s = std::clamp(std::min(window_height * 4 / 5 / units_h, window_width * 23 / 25 / units_w), 1, 6);
    out.width = units_w * s;
    out.height = units_h * s;
    out.x = std::max(0, (window_width - out.width) / 2);
    out.y = std::max(0, (window_height - out.height) / 2);
    out.rgba.assign(static_cast<std::size_t>(out.width) * out.height, kPanel);
    Canvas c{out};
    c.panel(s);
    int y = pad * s;
    c.text_lit((out.width - static_cast<int>(kTitleText.size()) * 6 * s) / 2, y, s, kTitleText, kTitle);
    y += 8 * s + 6 * s;
    c.line_across(pad * s, y, out.width - 2 * pad * s, s);
    y += 6 * s;
    entry_x_ = out.x + pad * s;
    entry_y_ = out.y + y;
    entry_w_ = out.width - 2 * pad * s;
    entry_h_ = bar_h * s;
    for (int i = 0; i < kCheatRows; ++i) {
        const bool lit = i == selected_;
        c.row(pad * s, y + s, out.width - 2 * pad * s, bar_h * s - 2 * s, lit, true);
        c.text((pad + bar_pad) * s, y + 3 * s, s, lines[i], lit ? kBarText : kText);
        y += bar_h * s;
    }
    y += 5 * s;
    c.line_across(pad * s, y, out.width - 2 * pad * s, s);
    y += 6 * s;
    c.text((pad + bar_pad) * s, y, s, kHint, kDim);
    c.text((pad + bar_pad) * s, y += 11 * s, s, note, kTitle);
}

void Menu::draw(int window_width, int window_height, const Values &values, Picture &out) {
    if (page_ == Page::cheats) {
        draw_cheats(window_width, window_height, values, out);
        return;
    }
    if (page_ == Page::keys) {
        draw_keys(window_width, window_height, values, out);
        return;
    }
    const std::string kHint = values.ok_word + lang::tr(" : OK    Gauche / droite : changer    ") + values.back_word + lang::tr(" : retour");
    static const std::string kTitleText = lang::tr("OPTIONS  -  le jeu est en pause"), kLicense[] = {lang::tr("Logiciel libre, GPL-3.0-or-later, sans garantie"), "Source: github.com/exoteric33/ps2-native-recomp"};
    std::string lines[kEntries];
    std::size_t chars = std::max({kTitleText.size(), kHint.size(), kLicense[0].size(), kLicense[1].size()});
    for (int i = 0; i < kEntries; ++i) {
        lines[i] = entry_text(i, values, quit_armed_, usable(i));
        chars = std::max(chars, lines[i].size() + 5);  // room for the dim key at the right end
    }
    // everything in font pixels first; one font pixel is `s` window pixels, as big as fits in about 80 % of the window
    const int pad = 8, bar_h = 14, bar_pad = 5;
    const int units_w = 2 * pad + 2 * bar_pad + static_cast<int>(chars) * 6;
    const int units_h = pad + 8 + 12 + kEntries * bar_h + 11 + 8 + 2 * 11 + pad;
    const int s = std::clamp(std::min(window_height * 4 / 5 / units_h, window_width * 23 / 25 / units_w), 1, 6);
    out.width = units_w * s;
    out.height = units_h * s;
    out.x = std::max(0, (window_width - out.width) / 2);
    out.y = std::max(0, (window_height - out.height) / 2);
    out.rgba.assign(static_cast<std::size_t>(out.width) * out.height, kPanel);
    Canvas c{out};
    c.panel(s);
    int y = pad * s;
    c.text_lit((out.width - static_cast<int>(kTitleText.size()) * 6 * s) / 2, y, s, kTitleText, kTitle);
    y += 8 * s + 6 * s;
    c.line_across(pad * s, y, out.width - 2 * pad * s, s);
    y += 6 * s;
    entry_x_ = out.x + pad * s;
    entry_y_ = out.y + y;
    entry_w_ = out.width - 2 * pad * s;
    entry_h_ = bar_h * s;
    for (int i = 0; i < kEntries; ++i) {
        const bool lit = i == selected_;
        c.row(pad * s, y + s, out.width - 2 * pad * s, bar_h * s - 2 * s, lit, usable(i));
        c.text((pad + bar_pad) * s, y + 3 * s, s, lines[i], lit ? kBarText : usable(i) ? kText : kDim);
        const std::string key = kKeys[i];
        c.text(out.width - (pad + bar_pad) * s - static_cast<int>(key.size()) * 6 * s + s, y + 3 * s, s, key, lit ? kBarDim : kDim);
        y += bar_h * s;
    }
    y += 5 * s;
    c.line_across(pad * s, y, out.width - 2 * pad * s, s);
    y += 6 * s;
    c.text((pad + bar_pad) * s, y, s, kHint, kDim);
    for (const std::string &line : kLicense) c.text((pad + bar_pad) * s, y += 11 * s, s, line, kDim);
}

void Menu::draw_note(int window_width, int window_height, const std::string &text, Picture &out) {
    const int pad = 5;
    const int units_w = 2 * pad + static_cast<int>(text.size()) * 6, units_h = 2 * pad + 8;
    const int s = std::clamp(std::min(window_height / 240, window_width * 9 / 10 / units_w), 1, 6);
    out.width = units_w * s;
    out.height = units_h * s;
    out.x = std::max(0, (window_width - out.width) / 2);
    out.y = std::max(0, window_height / 20);
    out.rgba.assign(static_cast<std::size_t>(out.width) * out.height, kPanel);
    Canvas c{out};
    c.panel(s);
    c.text_lit(pad * s, pad * s, s, text, kTitle);
}

void draw_prompt(const std::string &text, const std::vector<std::uint32_t> &icon, int icon_size, const std::string &name, double progress, int s,
                 Picture &out) {
    const int pad = 4 * s, ring = icon_size * 3 / 2 + 6 * s;  // the button inside the ring
    const int text_w = static_cast<int>(text.size()) * 6 * 2 * s;
    out.width = pad + ring + 3 * pad + text_w + pad;
    out.height = std::max(ring, 16 * s) + 2 * pad;
    out.x = out.y = 0;
    out.rgba.assign(static_cast<std::size_t>(out.width) * out.height, 0u);
    Canvas c{out};
    c.box(0, 0, out.width, out.height, out.height / 2, rgba(0, 0, 0, 150), rgba(0, 0, 0, 170));
    const int cx = pad + ring / 2, cy = out.height / 2;
    // the progress (a hold's, or the time left before the prompt goes): a light arc from the top, clockwise
    const double r0 = ring / 2.0 - 1, r1 = r0 - 2.5 * s;
    for (int y = -ring / 2; y <= ring / 2; ++y)
        for (int x = -ring / 2; x <= ring / 2; ++x) {
            const double d = std::sqrt(static_cast<double>(x * x + y * y));
            if (d > r0 || d < r1) continue;
            double a = std::atan2(static_cast<double>(x), static_cast<double>(-y)) / (2 * 3.14159265358979);
            if (a < 0) a += 1;
            const std::uint32_t col = a <= progress ? kBar : rgba(255, 255, 255, 60);
            const int px = cx + x, py = cy + y;
            if (px >= 0 && py >= 0 && px < out.width && py < out.height) out.rgba[static_cast<std::size_t>(py) * out.width + px] = col;
        }
    if (icon.size() == static_cast<std::size_t>(icon_size) * icon_size) {
        const int ix = cx - icon_size / 2, iy = cy - icon_size / 2;
        for (int y = 0; y < icon_size; ++y)
            for (int x = 0; x < icon_size; ++x) {
                const std::uint32_t p = icon[static_cast<std::size_t>(y) * icon_size + x];
                if (!(p >> 24)) continue;
                std::uint32_t &d = out.rgba[static_cast<std::size_t>(iy + y) * out.width + ix + x];
                d = mix(d, p | 0xFF000000u, static_cast<int>(p >> 24), 255);
            }
    } else
        c.text_lit(cx - static_cast<int>(name.size()) * 3 * s, cy - 4 * s, s, name, kText);
    c.text_lit(pad + ring + 3 * pad, cy - 8 * s, 2 * s, text, kText);
}

void draw_label(const std::string &text, int s, Picture &out) {
    const int pad = 4 * s, text_w = static_cast<int>(text.size()) * 6 * 2 * s;
    out.width = text_w + 2 * pad + 8 * s;
    out.height = 16 * s + 2 * pad;
    out.x = out.y = 0;
    out.rgba.assign(static_cast<std::size_t>(out.width) * out.height, 0u);
    Canvas c{out};
    c.box(0, 0, out.width, out.height, out.height / 2, rgba(12, 52, 70, 210), rgba(90, 225, 235, 255));  // blue, the game's bubbles' cyan around
    c.text_lit(pad + 4 * s, out.height / 2 - 8 * s, 2 * s, text, rgba(255, 255, 255, 255));
}

}  // namespace quickmenu


// ---------------------------------------------------------------------------------------------------------------------------------------
// The game's own look. Every picture comes from the player's disc or from the chip's memory at run time (window.cpp gathers them); this
// code knows only where things are: the letters' rows on their page, in the game's order.
namespace quickmenu {
namespace {

struct Glyph {
    int x0 = 0, x1 = 0, y0 = 0, y1 = 0;
};

// the letter page: six rows of 32 pixels; each letter is a run of columns with ink, the rows in this order (\1 and \2: the turned ! and ?)
const std::map<char, Glyph> &glyphs(const GameSkin &skin) {
    static const std::vector<std::uint32_t> *built_for = nullptr;
    static std::map<char, Glyph> table;
    if (built_for == skin.letters) return table;
    built_for = skin.letters;
    table.clear();
    static const char *const kRows[] = {"ABCDEFGH", "IJKLMNOP", "QRSTUVWX", "YZ_12345", "67890!\1?\2.", ":()+-/%"};
    const std::vector<std::uint32_t> &px = *skin.letters;
    // the rows: bands of lines with ink, top to bottom; a letter is as high as the first row's
    std::vector<std::pair<int, int>> bands;
    {
        int start = -1;
        for (int y = 0; y <= 256; ++y) {
            bool ink = false;
            for (int x = 0; y < 256 && x < 256 && !ink; ++x) ink = (px[static_cast<std::size_t>(y) * 256 + x] >> 24) > 60;
            if (ink && start < 0) start = y;
            if (!ink && start >= 0) {
                if (y - start >= 6) bands.push_back({start, y});
                start = -1;
            }
        }
    }
    if (bands.size() < 6) {
        std::fprintf(stderr, "[menu] the game's letters: %zu rows found, 6 expected\n", bands.size());
        return table;
    }
    const int letter_h = bands[0].second - bands[0].first;
    for (int row = 0; row < 6; ++row) {
        const int y0 = bands[row].first, y1 = bands[row].second;
        std::vector<std::pair<int, int>> runs;
        int start = -1;
        for (int x = 0; x <= 256; ++x) {
            bool ink = false;
            for (int y = y0; x < 256 && y < y1 && !ink; ++y) ink = (px[static_cast<std::size_t>(y) * 256 + x] >> 24) > 60;
            if (ink && start < 0) start = x;
            if (!ink && start >= 0) {
                runs.push_back({start, x});
                start = -1;
            }
        }
        const std::string chars = kRows[row];
        // letters that touch, or one with a clear column inside: join the closest runs, cut the widest one where it has least ink
        const auto ink_at = [&](int x) {
            int n = 0;
            for (int y = y0; y < y1; ++y) n += (px[static_cast<std::size_t>(y) * 256 + x] >> 24) > 60;
            return n;
        };
        while (runs.size() > chars.size()) {
            std::size_t best = 0;
            for (std::size_t i = 1; i + 1 < runs.size(); ++i)
                if (runs[i + 1].first - runs[i].second < runs[best + 1].first - runs[best].second) best = i;
            runs[best].second = runs[best + 1].second;
            runs.erase(runs.begin() + static_cast<long>(best) + 1);
        }
        while (!runs.empty() && runs.size() < chars.size()) {
            std::size_t wide = 0;
            for (std::size_t i = 1; i < runs.size(); ++i)
                if (runs[i].second - runs[i].first > runs[wide].second - runs[wide].first) wide = i;
            const auto [a0, b0] = runs[wide];
            int cut = (a0 + b0) / 2, least = 1 << 30;
            for (int x = a0 + (b0 - a0) / 4; x < b0 - (b0 - a0) / 4; ++x)
                if (ink_at(x) < least) least = ink_at(x), cut = x;
            runs[wide].second = cut;
            runs.insert(runs.begin() + static_cast<long>(wide) + 1, {cut + 1, b0});
        }
        if (runs.size() != chars.size()) continue;
        // the ink's height over the whole row, so that all letters of a row share it
        int top = y1, bottom = y0;
        for (const auto &[a, b] : runs)
            for (int y = y0; y < y1; ++y)
                for (int x = a; x < b; ++x)
                    if ((px[static_cast<std::size_t>(y) * 256 + x] >> 24) > 20) top = std::min(top, y), bottom = std::max(bottom, y + 1);
        for (std::size_t i = 0; i < chars.size(); ++i) table[chars[i]] = {runs[i].first, runs[i].second, y0, y0 + letter_h};
        (void)top;
        (void)bottom;
    }
    return table;
}

// the thin letters' page (with the button icons): rows of capitals, digits and signs, found between fixed lines of the page; each
// letter is a run of columns with ink, at most up to `right` (the icons that follow on some rows)
const std::map<char, Glyph> &thin_glyphs(const GameSkin &skin) {
    static const std::vector<std::uint32_t> *built_for = nullptr;
    static std::map<char, Glyph> table;
    if (built_for == skin.thin) return table;
    built_for = skin.thin;
    table.clear();
    if (!skin.thin || skin.thin->size() < 256 * 256) return table;
    struct Row {
        int top, bottom, right;
        const char *chars;  // nullptr: only its last letter, the slash
    };
    // \1 the turned ?, \2 the turned !, \3 \4 \5 signs we do not use
    static const Row kRows[] = {{0, 24, 256, "ABCDEFGHIJKLMNOP"}, {23, 48, 150, "QRSTUVWXYZ"}, {96, 122, 150, "0123456789"},
                                {121, 147, 192, ".,:;-+!?\"'\3()\1\2\4\5"}, {166, 194, 256, nullptr}};
    const std::vector<std::uint32_t> &px = *skin.thin;
    // the letters are white inside a dark outline, and the outlines of neighbours touch: the white insides tell them apart
    const auto white = [&](int x, int y) {
        const std::uint32_t p = px[static_cast<std::size_t>(y) * 256 + x];
        return (p >> 24) > 100 && ((p & 255) * 3 + (p >> 8 & 255) * 6 + (p >> 16 & 255)) / 10 > 150;
    };
    constexpr int kOutline = 2;
    int letter_h = 0;  // a capital's height with its outline: all letters are drawn at it, standing on their row's bottom line
    for (const Row &r : kRows) {
        std::vector<std::pair<int, int>> runs;
        int start = -1;
        for (int x = 0; x <= r.right; ++x) {
            bool ink = false;
            for (int y = r.top; x < r.right && y < r.bottom && !ink; ++y) ink = white(x, y);
            if (ink && start < 0) start = x;
            if (!ink && start >= 0) {
                if (!runs.empty() && start - runs.back().second <= 1) runs.back().second = x;  // a sign in two strokes (the quotes)
                else runs.push_back({start, x});
                start = -1;
            }
        }
        if (runs.empty()) continue;
        const auto rows_of = [&](int a, int b, int &y0, int &y1) {
            y0 = r.bottom, y1 = r.top;
            for (int y = r.top; y < r.bottom; ++y)
                for (int x = a; x < b; ++x)
                    if (white(x, y)) y0 = std::min(y0, y), y1 = std::max(y1, y + 1);
        };
        if (!r.chars) {
            if (!letter_h) continue;
            int y0, y1;
            rows_of(runs.back().first, runs.back().second, y0, y1);
            table['/'] = {runs.back().first - kOutline, runs.back().second + kOutline, y1 + kOutline - letter_h, y1 + kOutline};
            continue;
        }
        const std::string chars = r.chars;
        if (runs.size() < chars.size()) {
            std::fprintf(stderr, "[menu] the game's thin letters: %zu letters in a row of %zu\n", runs.size(), chars.size());
            continue;
        }
        int y0, y1;
        rows_of(runs[0].first, runs[0].second, y0, y1);  // the row's first letter (a capital, a digit, the full stop) stands on its line
        if (!letter_h) letter_h = y1 - y0 + 2 * kOutline;
        for (std::size_t i = 0; i < chars.size(); ++i)
            table[chars[i]] = {std::max(0, runs[i].first - kOutline), std::min(256, runs[i].second + kOutline), y1 + kOutline - letter_h, y1 + kOutline};
    }
    if (table.size() < 26) std::fprintf(stderr, "[menu] the game's thin letters: only %zu found\n", table.size());
    return table;
}

// the menu bars' letters (the help boxes' page): white, no outline; rows of capitals, digits and signs between fixed lines of the
// page, each standing on its row's bottom line; a letter is a run of columns with ink (two that touch are cut where ink is least)
const std::map<char, Glyph> &bar_glyphs(const GameSkin &skin) {
    static const std::vector<std::uint32_t> *built_for = nullptr;
    static std::map<char, Glyph> table;
    if (built_for == skin.bar_letters) return table;
    built_for = skin.bar_letters;
    table.clear();
    if (!skin.bar_letters || skin.bar_letters->size() < 256 * 256) return table;
    struct Row {
        int top, bottom, right, base;
        const char *chars;
    };
    static const Row kRows[] = {{0, 27, 244, 19, "ABCDEFGHIJKLMNOP"}, {27, 54, 171, 48, "QRSTUVWXYZ"}, {82, 108, 256, 104, "0123456789!?\"'#%()+"},
                                {108, 136, 28, 132, "-/:."}};
    constexpr int kCap = 12;  // a capital's height on the page
    const std::vector<std::uint32_t> &px = *skin.bar_letters;
    const auto ink_at = [&](int x, int y0, int y1) {
        int n = 0;
        for (int y = y0; y < y1; ++y) n += (px[static_cast<std::size_t>(y) * 256 + x] >> 24) > 60;
        return n;
    };
    for (const Row &r : kRows) {
        std::vector<std::pair<int, int>> runs;
        int start = -1;
        for (int x = 0; x <= r.right; ++x) {
            const bool ink = x < r.right && ink_at(x, r.top, r.bottom) > 0;
            if (ink && start < 0) start = x;
            if (!ink && start >= 0) runs.push_back({start, x}), start = -1;
        }
        const std::string chars = r.chars;
        while (!runs.empty() && runs.size() < chars.size()) {
            std::size_t wide = 0;
            for (std::size_t i = 1; i < runs.size(); ++i)
                if (runs[i].second - runs[i].first > runs[wide].second - runs[wide].first) wide = i;
            const auto [a0, b0] = runs[wide];
            int cut = (a0 + b0) / 2, least = 1 << 30;
            for (int x = a0 + (b0 - a0) / 4; x < b0 - (b0 - a0) / 4; ++x)
                if (ink_at(x, r.top, r.bottom) < least) least = ink_at(x, r.top, r.bottom), cut = x;
            runs[wide].second = cut;
            runs.insert(runs.begin() + static_cast<long>(wide) + 1, {cut + 1, b0});
        }
        if (runs.size() < chars.size()) {
            std::fprintf(stderr, "[menu] the game's bar letters: %zu letters in a row of %zu\n", runs.size(), chars.size());
            continue;
        }
        for (std::size_t i = 0; i < chars.size(); ++i) table[chars[i]] = {runs[i].first, runs[i].second, r.base - kCap, r.base};
    }
    return table;
}

// accents and small letters as the game's menus write them
std::string game_letters(const std::string &text) {
    std::string out;
    for (std::size_t i = 0; i < text.size(); ++i) {
        const unsigned char c = static_cast<unsigned char>(text[i]);
        if (c == 0xC3 && i + 1 < text.size()) {  // UTF-8 accented Latin letters
            const unsigned char d = static_cast<unsigned char>(text[++i]);
            const char *base = "AAAAAAACEEEEIIIIDNOOOOOxOUUUUYTsaaaaaaaceeeeiiiidnooooo/ouuuuyty";
            const char b = d >= 0x80 && d < 0xC0 ? base[d - 0x80] : '?';
            out += static_cast<char>(std::toupper(static_cast<unsigned char>(b)));
            continue;
        }
        if (c >= 0x80) continue;
        if (c == '<' || c == '>') continue;  // the value's arrows: the line says it with its side arrows
        out += c == '\'' ? ' ' : static_cast<char>(std::toupper(c));
    }
    // two spaces in a row read as one in the game's letters
    std::string tidy;
    for (char ch : out)
        if (!(ch == ' ' && !tidy.empty() && tidy.back() == ' ')) tidy += ch;
    while (!tidy.empty() && tidy.back() == ' ') tidy.pop_back();
    return tidy;
}

std::uint32_t blend(std::uint32_t under, std::uint32_t over) {
    const std::uint32_t a = over >> 24;
    if (a == 0) return under;
    if (a == 255) return over;
    const std::uint32_t ua = under >> 24, oa = a + ua * (255 - a) / 255;
    std::uint32_t out = oa << 24;
    for (int c = 0; c < 24; c += 8) {
        const std::uint32_t o = over >> c & 255, u = under >> c & 255;
        const std::uint32_t v = oa ? (o * a + u * ua * (255 - a) / 255) / oa : 0;
        out |= std::min<std::uint32_t>(255, v) << c;
    }
    return out;
}

// a picture stretched into a box of the output; `tint`: 0 as it is, 1 the game's highlight (orange), 2 dimmed
void put_image(const Image &img, Picture &out, int x, int y, int w, int h, int tint = 0, int alpha = 255) {
    if (img.rgba.empty() || w <= 0 || h <= 0) return;
    for (int j = 0; j < h; ++j) {
        const int oy = y + j;
        if (oy < 0 || oy >= out.height) continue;
        const int sy = j * img.height / h;
        for (int i = 0; i < w; ++i) {
            const int ox = x + i;
            if (ox < 0 || ox >= out.width) continue;
            std::uint32_t p = img.rgba[static_cast<std::size_t>(sy) * img.width + i * img.width / w];
            std::uint32_t a = (p >> 24) * alpha / 255;
            if (!a) continue;
            std::uint32_t r = p & 255, g = p >> 8 & 255, b = p >> 16 & 255;
            if (tint == 1) {  // the same light and shade, in orange
                const std::uint32_t l = (r * 30 + g * 59 + b * 11) / 100;
                r = std::min<std::uint32_t>(255, l * 255 / 160);
                g = std::min<std::uint32_t>(255, l * 150 / 160);
                b = std::min<std::uint32_t>(255, l * 60 / 160);
            } else if (tint == 2) {
                r = r * 55 / 100, g = g * 60 / 100, b = b * 65 / 100;
            }
            std::uint32_t &d = out.rgba[static_cast<std::size_t>(oy) * out.width + ox];
            d = blend(d, r | g << 8 | b << 16 | a << 24);
        }
    }
}

}  // namespace

int bar_text_width(const GameSkin &skin, const std::string &raw, int height) {
    const std::map<char, Glyph> &g = bar_glyphs(skin);
    int w = 0;
    for (char ch : game_letters(raw)) {
        const auto it = g.find(ch);
        w += (it == g.end() ? height * 2 / 3 : (it->second.x1 - it->second.x0) * height / std::max(1, it->second.y1 - it->second.y0)) + height / 6;
    }
    return w;
}

bool draw_bar_text(const GameSkin &skin, const std::string &raw, int height, std::uint32_t color, Picture &out, int x, int y) {
    const std::map<char, Glyph> &g = bar_glyphs(skin);
    if (g.size() < 26) return false;
    const std::vector<std::uint32_t> &px = *skin.bar_letters;
    for (char ch : game_letters(raw)) {
        const auto it = g.find(ch);
        if (it == g.end()) {
            x += height * 2 / 3 + height / 6;
            continue;
        }
        const Glyph &gl = it->second;
        const int sh = gl.y1 - gl.y0, sw = gl.x1 - gl.x0, gw = sw * height / sh;
        for (int j = 0; j < height; ++j) {
            const int oy = y + j;
            if (oy < 0 || oy >= out.height) continue;
            const int sy0 = gl.y0 + j * sh / height, sy1 = std::max(sy0 + 1, gl.y0 + (j + 1) * sh / height);
            for (int i = 0; i < gw; ++i) {
                const int ox = x + i;
                if (ox < 0 || ox >= out.width) continue;
                const int sx0 = gl.x0 + i * sw / std::max(1, gw), sx1 = std::max(sx0 + 1, gl.x0 + (i + 1) * sw / std::max(1, gw));
                // the game multiplies the white letter by the line's colour: the letter's cover and lightness make its alpha
                std::uint32_t cover = 0, n = 0;
                for (int sy = sy0; sy < sy1; ++sy)
                    for (int sx = sx0; sx < sx1; ++sx) {
                        const std::uint32_t p = px[static_cast<std::size_t>(sy) * 256 + sx];
                        cover += (p >> 24) * (((p & 255) * 3 + (p >> 8 & 255) * 6 + (p >> 16 & 255)) / 10) / 255, ++n;
                    }
                // a little bolder than the page: the game's filtering at its size thickens the strokes
                const std::uint32_t a = std::min<std::uint32_t>(255, cover / std::max<std::uint32_t>(1, n) * 8 / 5) * (color >> 24) / 255;
                if (!a) continue;
                std::uint32_t &d = out.rgba[static_cast<std::size_t>(oy) * out.width + ox];
                d = blend(d, (color & 0xFFFFFFu) | std::min<std::uint32_t>(255, a) << 24);
            }
        }
        x += gw + height / 6;
    }
    return true;
}

int thin_text_width(const GameSkin &skin, const std::string &raw, int height, int wide) {
    const std::map<char, Glyph> &g = thin_glyphs(skin);
    int w = 0;
    for (char ch : game_letters(raw)) {
        const auto it = g.find(ch);
        w += it == g.end() ? height * 2 / 5 * wide / 100 : (it->second.x1 - it->second.x0) * height * wide / 100 / std::max(1, it->second.y1 - it->second.y0) + (wide != 100 ? height / 50 : -height / 12);
    }
    return w;
}


// on the bars the game draws only the letter's light core, no outline: thin strokes (the outline made our words look bold); the
// letters are drawn a quarter taller to make up for it
std::uint32_t bar_core(std::uint32_t l) {
    return static_cast<std::uint32_t>(std::clamp((static_cast<int>(l) - 40) * 255 / 60, 0, 255));
}

bool draw_thin_text(const GameSkin &skin, const std::string &raw, int height, std::uint32_t color, Picture &out, int x, int y, int wide) {
    const std::map<char, Glyph> &g = thin_glyphs(skin);
    if (g.size() < 26) return false;
    const std::vector<std::uint32_t> &px = *skin.thin;
    const std::uint32_t cr = color & 255, cg = color >> 8 & 255, cb = color >> 16 & 255;
    for (char ch : game_letters(raw)) {
        const auto it = g.find(ch);
        if (it == g.end()) {
            x += height * 2 / 5 * wide / 100;
            continue;
        }
        const Glyph &gl = it->second;
        const int sh = std::max(1, gl.y1 - gl.y0), sw = gl.x1 - gl.x0;
        const int gw = sw * height * wide / 100 / sh;
        for (int j = 0; j < height; ++j) {
            const int oy = y + j;
            if (oy < 0 || oy >= out.height) continue;
            const int sy0 = gl.y0 + j * sh / height, sy1 = std::max(sy0 + 1, gl.y0 + (j + 1) * sh / height);
            for (int i = 0; i < gw; ++i) {
                const int ox = x + i;
                if (ox < 0 || ox >= out.width) continue;
                const int sx0 = gl.x0 + i * sw / std::max(1, gw), sx1 = std::max(sx0 + 1, gl.x0 + (i + 1) * sw / std::max(1, gw));
                // an area average of the letter's colour and its cover, the colour multiplied by the tint as the game draws it
                std::uint32_t sum[3] = {}, asum = 0, n = 0;
                for (int sy = sy0; sy < sy1 && sy < 256; ++sy)
                    for (int sx = sx0; sx < sx1; ++sx) {
                        const std::uint32_t p = px[static_cast<std::size_t>(sy) * 256 + sx], a = p >> 24;
                        sum[0] += (p & 255) * a, sum[1] += (p >> 8 & 255) * a, sum[2] += (p >> 16 & 255) * a;
                        asum += a, ++n;
                    }
                if (!asum) continue;
                std::uint32_t r = sum[0] / asum, gg = sum[1] / asum, b = sum[2] / asum, a = asum / n * (color >> 24) / 255;
                if (wide != 100) {  // on the bars the game draws the letter in the line's one colour, its outline only half
                    const std::uint32_t l = (r * 3 + gg * 6 + b) / 10;
                    a = a * bar_core(l) / 255;
                    r = cr, gg = cg, b = cb;
                } else
                    r = r * cr / 255, gg = gg * cg / 255, b = b * cb / 255;
                std::uint32_t &d = out.rgba[static_cast<std::size_t>(oy) * out.width + ox];
                d = blend(d, r | gg << 8 | b << 16 | a << 24);
            }
        }
        x += gw + (wide != 100 ? height / 50 : -height / 12);  // the game spaces its bars' letters; elsewhere the outlines overlap a little  // the outlines of two letters overlap a little, as in the game's words
    }
    return true;
}

int game_text_width(const GameSkin &skin, const std::string &raw, int height) {
    const std::map<char, Glyph> &g = glyphs(skin);
    const std::string text = game_letters(raw);
    int w = 0;
    for (char ch : text) {
        const auto it = g.find(ch);
        w += it == g.end() ? height * 2 / 5 : (it->second.x1 - it->second.x0) * height / std::max(1, it->second.y1 - it->second.y0) + std::max(1, height / 8);
    }
    return w;
}

void draw_game_text(const GameSkin &skin, const std::string &raw, int height, std::uint32_t color, Picture &out, int x, int y) {
    const std::map<char, Glyph> &g = glyphs(skin);
    const std::vector<std::uint32_t> &px = *skin.letters;
    const std::string text = game_letters(raw);
    for (char ch : text) {
        const auto it = g.find(ch);
        if (it == g.end()) {
            x += height * 2 / 5;
            continue;
        }
        const Glyph &gl = it->second;
        const int gw = (gl.x1 - gl.x0) * height / std::max(1, gl.y1 - gl.y0), gh = height;
        for (int j = 0; j < gh; ++j) {
            const int oy = y + j;
            if (oy < 0 || oy >= out.height) continue;
            // an area average: the letters are drawn at their size or smaller
            const int sy0 = gl.y0 + j * (gl.y1 - gl.y0) / gh, sy1 = std::max(sy0 + 1, gl.y0 + (j + 1) * (gl.y1 - gl.y0) / gh);
            for (int i = 0; i < gw; ++i) {
                const int ox = x + i;
                if (ox < 0 || ox >= out.width) continue;
                const int sx0 = gl.x0 + i * (gl.x1 - gl.x0) / std::max(1, gw), sx1 = std::max(sx0 + 1, gl.x0 + (i + 1) * (gl.x1 - gl.x0) / std::max(1, gw));
                std::uint32_t asum = 0, n = 0;
                for (int sy = sy0; sy < sy1; ++sy)
                    for (int sx = sx0; sx < sx1; ++sx) asum += px[static_cast<std::size_t>(sy) * 256 + sx] >> 24, ++n;
                const std::uint32_t a = n ? asum / n * (color >> 24) / 255 : 0;
                if (!a) continue;
                std::uint32_t &d = out.rgba[static_cast<std::size_t>(oy) * out.width + ox];
                d = blend(d, (color & 0xFFFFFFu) | a << 24);
            }
        }
        x += gw + std::max(1, height / 8);
    }
}

bool Menu::draw_game(int window_width, int window_height, const Values &values, const GameSkin &skin, Picture &out) {
    game_shown_ = 0;
    in_pause_ = false;
    if (!skin.ready() || page_ == Page::keys) return false;
    // the lines of the page
    std::vector<std::string> lines;
    std::vector<bool> dim;
    std::string title;
    if (page_ == Page::cheats) {
        title = lang::tr("CODES DE TRICHE");
        const auto choice = [](const char *name, const std::string &value) { return std::string(name) + ":  < " + value + " >"; };
        const auto yes = [](bool on) { return std::string(on ? lang::tr("oui") : lang::tr("non")); };
        lines = {choice(lang::tr("Dommages accrus"), yes(values.cheats & 0x1)), choice(lang::tr("Vitesse acceleree"), yes(values.cheats & 0x80)),
                 choice(lang::tr("Energie infinie"), yes(values.cheats & 0x100)), choice(lang::tr("Configuration des touches"), values.config_b ? "B" : "A"),
                 lang::tr("Gagner 900 000 points"), lang::tr("Debloquer tous les bonus"), lang::tr("Debloquer tous les goodies"),
                 lang::tr("Debloquer toutes les specialites"), lang::tr("Retour")};
        dim.assign(lines.size(), false);
    } else if (section_ < 0) {  // the first page: the sections
        title = lang::tr("REGLAGES PC");
        for (const Section &sec : kSections) {
            lines.push_back(lang::tr(sec.title));
            dim.push_back(false);
        }
        lines.push_back(lang::tr("REPRENDRE"));
        dim.push_back(false);
    } else {  // one section: its settings
        title = lang::tr(kSections[section_].title);
        for (int k = 0; k < kSections[section_].count; ++k) {
            const int i = kSections[section_].entries[k];
            lines.push_back(entry_text(i, values, quit_armed_, usable(i), defaults_armed_));
            dim.push_back(!usable(i));
        }
    }
    if (skin.screen && draw_in_pause(window_width, window_height, lines, dim, title, skin, out)) return in_pause_ = true;
    const int n = static_cast<int>(lines.size());
    // the frame: the game's pause panel, about the same place and size (four fifths of the picture's height)
    // the whole window, the game's picture dimmed under the frame (the game's own pause menu stays behind, hidden)
    // the panel at its own proportions (not stretched), about the size of the game's pause panel; a page of six lines fits it
    const int fh = window_height * 78 / 100, fw = std::min(window_width * 90 / 100, fh * skin.frame.width / std::max(1, skin.frame.height));
    Picture page;
    page.width = fw;
    page.height = fh;
    page.rgba.assign(static_cast<std::size_t>(fw) * fh, 0);
    put_image(skin.frame, page, 0, 0, fw, fh);
    // a text as high as asked, or lower when it would not fit the width
    const auto fit = [&](const std::string &t, int h, int width) {
        const int w = game_text_width(skin, t, h);
        return w > width ? std::max(6, h * width / std::max(1, w)) : h;
    };
    const int title_h = fit(title, fh * 55 / 1000, fw * 60 / 100);
    draw_game_text(skin, title, title_h, 0xFFFFFFFFu, page, (fw - game_text_width(skin, title, title_h)) / 2, fh * 35 / 1000);
    // the lines: the game's bars, the highlighted one orange; as many as fit, the page scrolls
    const int top_y = fh * 17 / 100, bottom_y = fh * 84 / 100, line_h = std::max(12, fh * 85 / 1000), gap = line_h / 3;
    const int shown = std::max(1, (bottom_y - top_y) / (line_h + gap));
    game_shown_ = std::min(shown, n);
    if (selected_ < game_top_) game_top_ = selected_;
    if (selected_ >= game_top_ + shown) game_top_ = selected_ - shown + 1;
    game_top_ = std::clamp(game_top_, 0, std::max(0, n - shown));
    const int bar_w = fw * 80 / 100, bar_x = (fw - bar_w) / 2;
    entry_x_ = (window_width - fw) / 2 + bar_x;
    entry_w_ = bar_w;
    entry_h_ = line_h + gap;
    entry_y_ = (window_height - fh) / 2 + top_y;
    for (int k = 0; k < shown && game_top_ + k < n; ++k) {
        const int i = game_top_ + k, y = top_y + k * (line_h + gap);
        const bool lit = i == selected_;
        put_image(skin.bar, page, bar_x, y, bar_w, line_h, lit ? 1 : dim[i] ? 2 : 0);
        const int text_h = fit(lines[i], line_h * 58 / 100, bar_w * 88 / 100);
        const std::uint32_t ink = dim[i] ? 0xFFA8A8A8u : 0xFFFFFFFFu;  // white letters on the bars, grey for an entry that cannot be used
        draw_game_text(skin, lines[i], text_h, ink, page, bar_x + (bar_w - game_text_width(skin, lines[i], text_h)) / 2, y + (line_h - text_h) / 2);
    }
    // more above or below: the page's scroll as small bars on the right, like the game's own lists
    if (n > shown) {
        const int track_x = bar_x + bar_w + fw / 60, track_w = std::max(3, fw / 90), track_h = bottom_y - top_y;
        for (int y = 0; y < track_h; ++y)
            for (int x = 0; x < track_w; ++x) page.rgba[static_cast<std::size_t>(top_y + y) * fw + track_x + x] = 0x60FFE0A0u;
        const int thumb_h = track_h * shown / n, thumb_y = top_y + track_h * game_top_ / n;
        for (int y = 0; y < thumb_h; ++y)
            for (int x = 0; x < track_w; ++x) page.rgba[static_cast<std::size_t>(thumb_y + y) * fw + track_x + x] = 0xFFFFE070u;
    }
    // the footer, as the game's: Back on the left, Select on the right, with the controller's pictures
    const int foot_h = fh * 32 / 1000, foot_y = fh * 905 / 1000, icon = foot_h * 16 / 10;
    int x = fw * 6 / 100;
    if (!skin.back.rgba.empty()) put_image(skin.back, page, x, foot_y + (foot_h - icon) / 2, icon, icon), x += icon + foot_h / 2;
    draw_game_text(skin, lang::tr("Retour"), foot_h, 0xFFFFFFFFu, page, x, foot_y);
    const std::string pick = lang::tr("Choisir");
    int rx = fw - fw * 6 / 100 - (skin.ok.rgba.empty() ? 0 : icon + foot_h / 2);
    draw_game_text(skin, pick, foot_h, 0xFFFFFFFFu, page, rx - game_text_width(skin, pick, foot_h), foot_y);
    if (!skin.ok.rgba.empty()) put_image(skin.ok, page, rx + foot_h / 2, foot_y + (foot_h - icon) / 2, icon, icon);
    out.width = window_width;
    out.height = window_height;
    out.x = out.y = 0;
    out.rgba.assign(static_cast<std::size_t>(window_width) * window_height, 0xF8100804u);  // almost opaque: the game's own pause menu does not show through
    const int px0 = (window_width - fw) / 2, py0 = (window_height - fh) / 2;
    for (int y = 0; y < fh; ++y)
        for (int x = 0; x < fw; ++x) {
            std::uint32_t &d = out.rgba[static_cast<std::size_t>(py0 + y) * window_width + px0 + x];
            d = blend(d, page.rgba[static_cast<std::size_t>(y) * fw + x]);
        }
    return true;
}

bool Menu::draw_banner(int window_width, int window_height, const std::string &text, const GameSkin &skin, Picture &out) {
    if (!skin.ready() || text.empty()) return false;
    const int bar_h = std::max(14, window_height * 6 / 100), text_h = bar_h * 56 / 100;
    const int text_w = game_text_width(skin, text, text_h);
    const int bar_w = std::min(window_width * 90 / 100, std::max(window_width * 30 / 100, text_w + bar_h * 2));
    out.width = bar_w;
    out.height = bar_h;
    out.x = (window_width - bar_w) / 2;
    out.y = window_height * 4 / 100;
    out.rgba.assign(static_cast<std::size_t>(bar_w) * bar_h, 0);
    put_image(skin.bar, out, 0, 0, bar_w, bar_h, 1);  // the game's highlighted bar (orange), as a setting being changed
    const int h = text_w > bar_w * 92 / 100 ? std::max(6, text_h * bar_w * 92 / 100 / std::max(1, text_w)) : text_h;
    draw_game_text(skin, text, h, 0xFFFFFFFFu, out, (bar_w - game_text_width(skin, text, h)) / 2, (bar_h - h) / 2);
    return true;
}

namespace {

int luma(std::uint32_t c) { return ((c & 255) * 3 + (c >> 8 & 255) * 6 + (c >> 16 & 255)) / 10; }
int chroma(std::uint32_t c) {
    const int r = c & 255, g = c >> 8 & 255, b = c >> 16 & 255;
    return std::max({r, g, b}) - std::min({r, g, b});
}

struct Box {
    int x0 = 1 << 30, y0 = 1 << 30, x1 = -1, y1 = -1;
    bool empty() const { return x1 < x0; }
    void add(int x, int y) { x0 = std::min(x0, x), y0 = std::min(y0, y), x1 = std::max(x1, x), y1 = std::max(y1, y); }
};

// the letters in an area of the picture: the pixels that `ink` says are letters, as one box
template <class Ink> Box letters_in(const std::vector<std::uint32_t> &px, int w, int x0, int y0, int x1, int y1, Ink ink) {
    Box b;
    for (int y = y0; y < y1; ++y)
        for (int x = x0; x < x1; ++x)
            if (ink(px[static_cast<std::size_t>(y) * w + x])) b.add(x, y);
    return b;
}

// a box's letters away: each line of it takes the colour the line has just left of the box (the bars and the title's plate
// change from top to bottom, not from left to right)
void wipe(std::vector<std::uint32_t> &px, int w, const Box &b, int margin) {
    const int x0 = std::max(1, b.x0 - margin), x1 = std::min(w - 1, b.x1 + margin);
    for (int y = b.y0 - margin; y <= b.y1 + margin; ++y) {
        if (y < 0 || y >= static_cast<int>(px.size() / w)) continue;
        const std::uint32_t from = px[static_cast<std::size_t>(y) * w + x0 - 1];
        for (int x = x0; x <= x1; ++x) px[static_cast<std::size_t>(y) * w + x] = from;
    }
}

}  // namespace

// Our page drawn in the game's own pause menu: its picture, its five bars (orange for the highlighted one), its title plate and its
// footer; only the words are ours, in the game's letters, at the size and colour of the game's own words.
bool Menu::draw_in_pause(int window_width, int window_height, const std::vector<std::string> &lines, const std::vector<bool> &dim,
                         const std::string &title, const GameSkin &skin, Picture &out) {
    const int sw = skin.screen_w, sh = skin.screen_h;
    if (sw < 64 || sh < 64 || static_cast<int>(skin.screen->size()) < sw * sh) return false;
    const std::vector<std::uint32_t> &shot = *skin.screen;
    // where the game's bars are, measured on its pictures: the pause menu's five, or its Options' four (higher up, closer)
    struct Layout {
        double top, step, bar_h, bar_x0, bar_x1, word_x0, word_x1, head_x0, head_y0, head_x1, head_y1;
        int bars;
    };
    const Layout L = skin.options ? Layout{0.178, 0.080, 0.057, 0.233, 0.767, 0.30, 0.70, 0.30, 0.07, 0.70, 0.17, 4}
                                  : Layout{0.288, 0.108, 0.052, 0.205, 0.795, 0.29, 0.71, 0.34, 0.14, 0.66, 0.22, 5};
    const auto bar_y = [&](int line) { return static_cast<int>((L.top + L.step * (line + 0.5)) * sh); };
    // the words sit in the middle of the bars: look there only, away from the bars' dark edges
    const int half = static_cast<int>(0.019 * sh), bx0 = static_cast<int>(L.word_x0 * sw), bx1 = static_cast<int>(L.word_x1 * sw);
    const int lit_line = std::clamp(skin.screen_selected, 0, L.bars - 1), plain_line = lit_line == 0 ? 1 : 0;
    // the game's words on its bars are dark, its title is white
    const auto dark = [](std::uint32_t c) { return luma(c) < 70; };
    const auto white = [](std::uint32_t c) { return luma(c) > 190 && chroma(c) < 50; };
    std::vector<std::uint32_t> clean = shot;
    Box word;  // the words on the bars: their height and colour are the ones ours take
    std::uint64_t ink_sum[3] = {}, ink_count = 0;
    for (int line = 0; line < L.bars; ++line) {
        const int cy = bar_y(line);
        const Box b = letters_in(shot, sw, bx0, std::max(0, cy - half), bx1, std::min(sh, cy + half), dark);
        if (b.empty()) continue;
        if (word.empty() || b.y1 - b.y0 > word.y1 - word.y0) word = b;  // the highest box: the whole capitals, with their outline
        for (int y = b.y0; y <= b.y1; ++y)
            for (int x = b.x0; x <= b.x1; ++x)
                if (const std::uint32_t c = shot[static_cast<std::size_t>(y) * sw + x]; dark(c) && luma(c) < 45) {
                    for (int k = 0; k < 3; ++k) ink_sum[k] += c >> (8 * k) & 255;
                    ++ink_count;
                }
        wipe(clean, sw, b, std::max(2, sh / 200));
    }
    if (word.empty()) {  // not the game's pause menu (another screen was shown)
        std::fprintf(stderr, "[menu] pause picture %d x %d: the game's words not found\n", sw, sh);
        return false;
    }
    const std::uint32_t ink = ink_count ? 0xFF000000u | static_cast<std::uint32_t>(ink_sum[0] / ink_count) |
                                              static_cast<std::uint32_t>(ink_sum[1] / ink_count) << 8 | static_cast<std::uint32_t>(ink_sum[2] / ink_count) << 16
                                        : 0xFF301808u;
    const Box head = letters_in(shot, sw, static_cast<int>(L.head_x0 * sw), static_cast<int>(L.head_y0 * sh), static_cast<int>(L.head_x1 * sw), static_cast<int>(L.head_y1 * sh), white);
    if (!head.empty()) wipe(clean, sw, head, std::max(2, sh / 200));
    if (skin.options) {
        // the language (or sound) box under the Options' bars: the panel's own background there, from the rows just above and below
        const int x0 = static_cast<int>(0.28 * sw), x1 = static_cast<int>(0.72 * sw), y0 = static_cast<int>(0.505 * sh), y1 = static_cast<int>(0.825 * sh);
        for (int x = x0; x < x1; ++x) {
            const std::uint32_t a = shot[static_cast<std::size_t>(y0) * sw + x], b = shot[static_cast<std::size_t>(y1) * sw + x];
            for (int y = y0 + 1; y < y1; ++y) {
                const int t = (y - y0) * 256 / std::max(1, y1 - y0);
                std::uint32_t v = 0xFF000000u;
                for (int k = 0; k < 24; k += 8) v |= static_cast<std::uint32_t>(((a >> k & 255) * (256 - t) + (b >> k & 255) * t) >> 8) << k;
                clean[static_cast<std::size_t>(y) * sw + x] = v;
            }
        }
    }
    // the bars: the highlighted line's bar and a plain one, cut from the cleaned picture, put on the five lines
    Picture page;
    page.width = sw;
    page.height = sh;
    page.rgba = clean;
    const int bar_x0 = static_cast<int>(L.bar_x0 * sw), bar_x1 = static_cast<int>(L.bar_x1 * sw), bar_h = static_cast<int>(L.bar_h * sh);
    const int n = static_cast<int>(lines.size()), shown = std::min(5, n);
    if (selected_ < game_top_) game_top_ = selected_;
    if (selected_ >= game_top_ + shown) game_top_ = selected_ - shown + 1;
    game_top_ = std::clamp(game_top_, 0, std::max(0, n - shown));
    game_shown_ = shown;
    for (int k = 0; k < 5; ++k) {
        const int i = game_top_ + k;
        const int from = i == selected_ ? lit_line : plain_line;
        const int fy = bar_y(from) - bar_h / 2, ty = bar_y(k) - bar_h / 2;
        for (int y = 0; y < bar_h; ++y)
            for (int x = bar_x0; x < bar_x1; ++x)
                if (fy + y >= 0 && fy + y < sh && ty + y >= 0 && ty + y < sh) {
                    // only the bar itself (its bright cyan or orange), so that the panel around it stays as it is on that line
                    const std::uint32_t c = clean[static_cast<std::size_t>(fy + y) * sw + x];
                    if (chroma(c) > 80 && luma(c) > 70) page.rgba[static_cast<std::size_t>(ty + y) * sw + x] = c;
                }
    }
    constexpr int kBarWide = 148;  // the game draws its bars' words wider than the letters' page has them
    const auto fit = [&](const std::string &t, int h, int width) {
        const int w = skin.thin ? thin_text_width(skin, t, h, kBarWide) : game_text_width(skin, t, h);
        return w > width ? std::max(6, h * width / std::max(1, w)) : h;
    };
    const auto fit_title = [&](const std::string &t, int h, int width) {
        const int w = game_text_width(skin, t, h);
        return w > width ? std::max(6, h * width / std::max(1, w)) : h;
    };
    std::fprintf(stderr, "[menu] pause picture %d x %d, the game's words %d px high\n", sw, sh, word.y1 - word.y0 + 1);
    const int word_h = std::clamp(word.y1 - word.y0 + 1, 6, static_cast<int>(0.034 * sh)), max_w = static_cast<int>(0.44 * sw);
    for (int k = 0; k < shown; ++k) {
        const int i = game_top_ + k;
        const std::string &word_k = lines[i];
        const int th = fit(word_k, word_h * 5 / 4, max_w);
        const std::uint32_t c = dim[i] ? 0xFF8C5A30u : ink;  // an entry that cannot be used: a lighter blue
        if (!skin.thin || !draw_thin_text(skin, word_k, th, c, page, (sw - thin_text_width(skin, word_k, th, kBarWide)) / 2, bar_y(k) - th / 2, kBarWide))
            draw_game_text(skin, word_k, th, c, page, (sw - game_text_width(skin, word_k, th)) / 2, bar_y(k) - th / 2);
    }
    // more lines than the five bars: where they are in the list, a scroll bar on the right of the bars
    if (n > shown) {
        const int top = bar_y(0) - bar_h / 2, bottom = bar_y(shown - 1) + bar_h / 2, track_h = std::max(1, bottom - top);
        const int track_w = std::max(3, sw / 110), track_x = std::min(sw - track_w - 1, bar_x1 + sw / 70);
        const int thumb_h = std::max(track_w * 2, track_h * shown / n), thumb_y = top + (track_h - thumb_h) * game_top_ / std::max(1, n - shown);
        for (int y = 0; y < track_h; ++y)
            for (int x = 0; x < track_w; ++x)
                if (top + y >= 0 && top + y < sh) {
                    std::uint32_t &d = page.rgba[static_cast<std::size_t>(top + y) * sw + track_x + x];
                    d = (y >= thumb_y - top && y < thumb_y - top + thumb_h) ? 0xFFFFE070u : mix(d, 0xFF603820u, 140, 255);
                }
    }
    if (!head.empty()) {
        const int th = fit_title(title, std::min(head.y1 - head.y0 + 1, static_cast<int>(0.038 * sh)), static_cast<int>(0.44 * sw));
        draw_game_text(skin, title, th, 0xFFFFFFFFu, page, (sw - game_text_width(skin, title, th)) / 2, (head.y0 + head.y1) / 2 - th / 2);
    }
    // the window: the picture where the game's own is (centred, at the window's 4:3 or 16:9), smooth scaling
    const double aspect = skin.wide ? 16.0 / 9.0 : 4.0 / 3.0;
    int pw = window_width, ph = static_cast<int>(window_width / aspect);
    if (ph > window_height) ph = window_height, pw = static_cast<int>(window_height * aspect);
    const int ox = (window_width - pw) / 2, oy = (window_height - ph) / 2;
    out.width = window_width;
    out.height = window_height;
    out.x = out.y = 0;
    out.rgba.assign(static_cast<std::size_t>(window_width) * window_height, 0);
    for (int y = 0; y < ph; ++y) {
        const double sy = (y + 0.5) * sh / ph - 0.5;
        const int y0 = std::clamp(static_cast<int>(sy), 0, sh - 1), y1 = std::min(sh - 1, y0 + 1);
        const int fy = static_cast<int>((sy - y0) * 256);
        for (int x = 0; x < pw; ++x) {
            const double sx = (x + 0.5) * sw / pw - 0.5;
            const int x0 = std::clamp(static_cast<int>(sx), 0, sw - 1), x1 = std::min(sw - 1, x0 + 1);
            const int fx = static_cast<int>((sx - x0) * 256);
            const std::uint32_t a = page.rgba[static_cast<std::size_t>(y0) * sw + x0], b = page.rgba[static_cast<std::size_t>(y0) * sw + x1];
            const std::uint32_t c = page.rgba[static_cast<std::size_t>(y1) * sw + x0], d = page.rgba[static_cast<std::size_t>(y1) * sw + x1];
            std::uint32_t v = 0xFF000000u;
            for (int k = 0; k < 24; k += 8) {
                const int top = ((a >> k & 255) * (256 - fx) + (b >> k & 255) * fx) >> 8, bottom = ((c >> k & 255) * (256 - fx) + (d >> k & 255) * fx) >> 8;
                v |= static_cast<std::uint32_t>((top * (256 - fy) + bottom * fy) >> 8) << k;
            }
            out.rgba[static_cast<std::size_t>(oy + y) * window_width + ox + x] = v;
        }
    }
    // for the mouse: where the five bars are in the window
    entry_x_ = ox + bar_x0 * pw / sw;
    entry_w_ = (bar_x1 - bar_x0) * pw / sw;
    entry_h_ = static_cast<int>(L.step * ph);
    entry_y_ = oy + static_cast<int>(L.top * ph);
    return true;
}

}  // namespace quickmenu
