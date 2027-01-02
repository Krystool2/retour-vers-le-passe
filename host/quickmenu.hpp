#pragma once

// The quick menu (F1, or Select then Start / Guide on a controller): a panel drawn over the game picture in the window, while the game
// waits. This file only knows the entries, the highlight and how the panel looks; host/window.cpp opens it, holds the game, feeds it the
// keys and does what an entry asks for. The panel is a picture made here on the CPU (a built-in 5 x 8 pixel font, our own), which the
// window lays over the game's picture: the WebGPU present pass (runtime/src/gs/gpu/overlay.hpp) or the SDL renderer. The game itself,
// its saved pictures and its save states never see it.

#include <cstdint>
#include <string>
#include <vector>

namespace quickmenu {

enum class Command {
    none, resume, save, load, look, renderer, scale, sharp_2d, overscan, widescreen, fullscreen, keys, quit,
    stick_camera, invert_y, camera_speed, free_camera, view, heroes, vsync, films16, pad, skip_films, mouse_camera,  // Code Lyoko (ps2/lyoko.hpp)
    change_keys,   // the main menu's entry that opens the keys page (the menu switches page by itself)
    key_edit,      // keys page: the highlighted line waits for a key (capturing() is true from now on)
    key_defaults,  // keys page: put back the default keys (asked once, like Quit)
    cheats,        // the main menu's entry that opens the cheats page
    cheat,         // cheats page: the highlighted row (cheat_row()) is switched or given
    volume,        // Son: the volume of what goes to the speaker (ps2::lyoko::Settings::volume)
    defaults       // a section's last line but one: its settings back to how they come (asked once; section() says which)
};

// What the entries show; the window fills it in before each drawing.
struct Values {
    int mouse_stick = 0;     // keys.ini: 0 off, 1 the left stick, 2 the right one (the camera)
    bool keyboard = false;   // the player is on the keyboard (the mouse entry is for them alone)
    std::string ok_word = "Entree / Croix", back_word = "Echap / Rond";  // the buttons as the player's controller names them
    std::string look;       // "Sharp + smooth edges"
    std::string renderer;   // "classic", "new (PCSX2)": who draws
    int scale_now = 1;      // the inner resolution the game runs at
    int scale_next = 1;     // the one written in keys.ini for the next start
    bool scale_locked = false;  // PS2_SCALE is set: keys.ini does not count
    int sharp_now = 1, sharp_next = 1;  // the 2D art filter (0 soft, 1 sharp, 2 sharpest): this run's, and keys.ini's for the next start
    bool sharp_locked = false;  // PS2_SHARP_2D is set
    int overscan = 0;           // overscan crop preset (0 off, 1 3%, 2 5%, 3 7%, 4 10%)
    bool widescreen = false;    // 16:9 picture (and the game's widescreen patch words, when the run has them)
    bool widescreen_built = false;  // the 16:9 picture is built into the game (its patch): the row cannot switch it
    bool fullscreen = false;
    // the keys page: one row per button (label and its keys, in the order of keys.ini) and a message line (what the last change did)
    struct KeyRow {
        std::string label, keys;
    };
    std::vector<KeyRow> key_rows;
    std::string key_note;
    // the cheats page
    int cheats = 0;          // the lasting codes that are on (ps2::lyoko::Settings::cheats)
    bool config_b = false;   // the game's button layout B
    bool cheat_waiting = false;
    std::string cheat_note;
};

// The panel: straight (not premultiplied) RGBA, one std::uint32_t per pixel with red in the low byte, placed at x, y in window pixels.
struct Picture {
    std::vector<std::uint32_t> rgba;
    int width = 0, height = 0, x = 0, y = 0;
};

// A small prompt: `icon` (`icon_size` square, RGBA; empty: the button's name `name` in a ring), the hold's `progress` (0 to 1) as a light
// arc around it, then `text`; `s` the size of a font pixel.
void draw_prompt(const std::string &text, const std::vector<std::uint32_t> &icon, int icon_size, const std::string &name, double progress, int s,
                 Picture &out);
// a name in a dark rounded box (the Holomap: the territory under the pointer, as on Wii), letters s pixels a dot
void draw_label(const std::string &text, int s, Picture &out);

// The game's own look, its pictures read at run time from the player's disc and the chip's memory (none of them is kept in this code):
// the menus' frame, a menu line, the menu letters (a 256 x 256 page), the controller's OK and Back pictures. Straight alpha, red low.
struct Image {
    int width = 0, height = 0;
    std::vector<std::uint32_t> rgba;
};
struct GameSkin {
    Image frame, bar, ok, back;
    const std::vector<std::uint32_t> *letters = nullptr;
    int letters_size = 0;
    const std::vector<std::uint32_t> *thin = nullptr;  // the thin letters of the game's footers (white, outlined)
    const std::vector<std::uint32_t> *bar_letters = nullptr;  // the wide letters of the game's menu bars (white, tinted by the game)
    bool ready() const { return letters && letters_size == 256 && !frame.rgba.empty() && !bar.rgba.empty(); }
    // the game's own pause menu, as it was on the screen when ours opened (its picture, without the window's layers): ours is drawn
    // in it, on its bars, so that it is the same menu; selected: the game's highlighted line in that picture
    const std::vector<std::uint32_t> *screen = nullptr;
    int screen_w = 0, screen_h = 0, screen_selected = 0;
    bool wide = false;  // the window shows the game's picture at 16:9 (else 4:3)
    bool options = false;  // that picture is the game's Options (four bars higher up, its language box under them), not its pause menu
};
// One line of the game's letters (capitals, no accents, as the game writes its menus), `height` window pixels high, in `color`
void draw_game_text(const GameSkin &skin, const std::string &text, int height, std::uint32_t color, Picture &out, int x, int y);
int game_text_width(const GameSkin &skin, const std::string &text, int height);
// The same with the thin letters of the game's menu lines and footers; `color` tints them as the game does (white: as they are).
// False when the game has not drawn them yet.
// `wide`: the letters' width in percent (the game widens them on its menu bars)
bool draw_thin_text(const GameSkin &skin, const std::string &text, int height, std::uint32_t color, Picture &out, int x, int y, int wide = 100);
int thin_text_width(const GameSkin &skin, const std::string &text, int height, int wide = 100);
// The wide letters of the game's menu bars, in `color`; false when the game has not drawn them yet
bool draw_bar_text(const GameSkin &skin, const std::string &text, int height, std::uint32_t color, Picture &out, int x, int y);
int bar_text_width(const GameSkin &skin, const std::string &text, int height);

class Menu {
public:
    bool is_open() const { return open_; }
    void open();
    void close() { open_ = false; }
    void move(int delta);                      // up (-1) and down (+1), round at the ends
    Command choose();                          // Enter, Cross, a click: what the highlighted entry does (Quit asks once: the first time it only arms itself)
    Command side() const;                      // left and right: the entries that go through values (look, resolution), else none
    bool quit_armed() const { return quit_armed_; }
    bool select_at(int x, int y);
    // --- the keys page (Change keys): the same panel, one line per button ---
    bool on_keys_page() const { return page_ == Page::keys; }
    bool on_cheats_page() const { return page_ == Page::cheats; }
    int cheat_row() const { return selected_; }
    bool drawn_in_pause() const { return in_pause_; }
    int section() const { return section_; }  // the game look's section shown (0 picture, 1 controls, 2 sound, 3 game), -1 the first page
    // the renderer that draws does not know the picture look, the 2D filter and the overscan crop (PCSX2's): they are dim and passed over
    void set_picture_entries(bool usable) { picture_entries_ = usable; }
    void set_renderer_entry(bool usable) { renderer_entry_ = usable; }  // the program has two renderers; else the entry is dim
    void set_key_rows(int count) { key_rows_ = count; }  // how many lines the page has (the window knows)
    bool capturing() const { return capturing_; }        // a line waits for the next key or mouse button
    int key_row() const { return selected_; }            // the highlighted line (a button of the controller, in the order of keys.ini)
    void stop_capture() { capturing_ = false; }
    bool back();                                         // from the keys page to the main page; false when already there              // the mouse: highlight the entry under the pointer (window pixels); false when none is
    void draw(int window_width, int window_height, const Values &values, Picture &out);
    // the same page in the game's own look ("Options avancees"); false: this page has no such look (the keys page), draw() then
    bool draw_game(int window_width, int window_height, const Values &values, const GameSkin &skin, Picture &out);
    // A small panel with one line of text at the top of the window (for a few seconds after the menu is closed: "Saved", "Loaded")
    static void draw_note(int window_width, int window_height, const std::string &text, Picture &out);
    // a setting changed with its key during the game (F6, F7): a bar of the game's at the top of the picture, its letters on it,
    // for a moment; false when the game's pictures are not there yet (the window then shows draw_note)
    static bool draw_banner(int window_width, int window_height, const std::string &text, const GameSkin &skin, Picture &out);

private:
    bool open_ = false;
    int selected_ = 0;
    bool picture_entries_ = true, renderer_entry_ = false;
    bool usable(int entry) const;
    bool quit_armed_ = false;  // Quit was chosen once; the next Enter ends the game, anything else takes it back
    enum class Page { main, keys, cheats } page_ = Page::main;
    int main_selected_ = 0;    // the main page's highlight while the keys page is shown
    int key_rows_ = 0, top_ = 0;  // keys page: number of lines, first line shown
    int keys_shown_ = 0;       // lines the last drawing showed
    bool capturing_ = false;
    bool defaults_armed_ = false;  // "Put back the default keys" was chosen once
    void fit();                // scrolls the keys page so that the highlighted line is shown
    int count() const;         // lines that can be highlighted on the current page
    void draw_keys(int window_width, int window_height, const Values &values, Picture &out);
    void draw_cheats(int window_width, int window_height, const Values &values, Picture &out);
    int rows_y_ = 0, footer_y_ = 0;
    // where the last drawing put the entries, for the mouse
    int entry_x_ = 0, entry_y_ = 0, entry_w_ = 0, entry_h_ = 0;
    int game_top_ = 0;  // the game look: the first line shown (it scrolls)
    int game_shown_ = 0;  // the game look: lines the last drawing showed (0: the last drawing was our own look)
    bool in_pause_ = false;  // the last drawing was over the game's own pause picture (draw_in_pause)
    // The game look cuts the settings into short pages, as the game's own menus: a first page of sections, each with five lines at most.
    // section_ -1: the first page (selected_ is a section); otherwise selected_ is a line of that section.
    bool game_look_ = false;
    int section_ = -1;
    int entry_of(int line) const;  // the entry (kCommands) of a line of the current section
    bool draw_in_pause(int window_width, int window_height, const std::vector<std::string> &lines, const std::vector<bool> &dim,
                       const std::string &title, const GameSkin &skin, Picture &out);

public:
    void set_game_look(bool on);   // the window says whether the game look can be drawn (its pictures are there)

};

}  // namespace quickmenu
