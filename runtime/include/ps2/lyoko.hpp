#pragma once
#include <array>
// Code Lyoko: Plongez vers l'infini (SLES-55172). What this build adds to the game: the right stick turns the camera, a free camera, a real
// 16:9 view, the view distance, and the characters on the D-pad. The settings live in lyoko.ini beside keys.ini.
#include <atomic>
#include <mutex>
#include <vector>
#include <string>
#include <cstdint>
#include <string>

namespace ps2 {
struct Cpu;
}
namespace ps2::lyoko {

struct Settings {
    std::atomic<int> stick_camera{1};  // the right stick turns the camera round the character
    std::atomic<int> invert_y{0};
    std::atomic<int> speed{5};         // 1 to 10
    std::atomic<int> dpad_heroes{1};   // the D-pad picks the character (R1 + direction of the original)
    std::atomic<int> view{0};          // 0 original, 1 x1.5, 2 x2, 3 x4
    std::atomic<int> vsync{0};         // the window waits for the screen's refresh
    std::atomic<int> free_camera{0};   // the free camera is on now (not kept)
    std::atomic<int> free_camera_key{0};  // L3 + R3 turns the free camera on and off: only when the menu allows it
    std::atomic<int> films16{1};       // the films in 16:9: 0 4:3 with black sides, 1 cut to 16:9, 2 widened
    std::atomic<int> pad{0};           // the controller the buttons and their icons follow: 0 automatic, 1 keyboard, 2 Xbox, 3 PlayStation, 4 Nintendo, 5 Steam Deck
    std::atomic<int> skip_hold{0};     // a film is skipped by a press of circle, as on the console (1: held 3 s, with a "Passer" prompt; no longer offered)
    std::atomic<int> volume{10};       // the sound, 0 (silent) to 10 (as the game plays it), applied to what goes to the speaker
    std::atomic<int> cheats{0};        // the game's codes that last: 1 more damage, 0x80 faster, 0x100 endless energy (its bits at 0x62D408)
};
extern Settings g_settings;

void load(const std::string &path);
void save();
bool known(std::uint32_t pc);  // an address of corrections/probes.txt that hook() handles
void hook(Cpu &c, std::uint32_t pc);  // the probes at kCameraStart and kCameraDone
// The pad on its way to the game: buttons as set_pad_buttons takes them, axes right x, right y, left x, left y.
void pad(std::uint16_t &buttons, std::uint8_t (&axes)[4]);
bool in_level();
std::uint32_t place();  // 1 the school, 4 Jeremy's computer, 7 the factory, others: Lyoko (0x5F0C60)
// The quick menu's cheat page: rows 0-2 switch the lasting codes, 3 the button layout (A or B), 4-7 give once: 900 000 points, all the
// bonuses, all the goodies, all the specialities (done by the game's own routine, the next time it runs: in a level, the factory, Jeremy's OS).
void cheat(int row);
// What the player touched last (1 keyboard, 2 Xbox, 3 PlayStation, 4 Nintendo, 5 Steam Deck; the window writes it), and the style the buttons'
// icons and names follow now: the setting, or with "automatic" that.
inline std::atomic<int> g_pad_used{1};
inline std::atomic<bool> g_enemy_locked{false};
inline std::atomic<float> g_lock_box[4] = {};  // where the game drew its marker on the locked target (x0, y0, x1, y1, 0..1 across its picture)
inline std::atomic<bool> g_hide_lock_marker{false};  // the mouse game: the pointer shows the lock, the game's marker on the target is not drawn
// the game's menu letters (its own page, from the chip's memory once the game has drawn its pause menu: gs/pcsx2/wire.cpp), RGBA
// the supercomputer's map: the middles of the territories' spheres the game drew last (0..1 across its picture), from the renderer
inline std::mutex g_spheres_lock;
inline std::vector<std::pair<float, float>> g_spheres;
inline std::vector<std::array<float, 4>> g_boxes;
inline std::atomic<int> g_drawn_frames{0};
inline std::atomic<int> g_frame_draws{0};  // how many draws the last frame had  // and with something drawn
inline std::atomic<int> g_undrawn_frames{0};  // the game's frames in a row with nothing drawn (set at each vsync)  // the same with their width and height
inline std::mutex g_letters_lock;
inline std::vector<std::uint32_t> g_letters;
inline int g_letters_size = 0;
inline std::vector<std::uint32_t> g_thin_letters;  // the thin letters of the menus' lines and footers (same lock)
inline int g_thin_letters_size = 0;
inline std::vector<std::uint32_t> g_bar_letters;  // the wide letters of the menu bars (same lock)
inline int g_bar_letters_size = 0;
// the pause menu is open on its first page (the game's own flags, near its highlight at 0x57EC94)
// The school, the factory and Jeremy's computer: the places to go, as the game keeps them (its picture's width and height are 1; a
// place outside the picture has a box outside 0..1), which one is chosen, and the view's turn (radians). False: not in such a place.
struct PlaceSpot {
    float x0, y0, x1, y1;
};
bool place_spots(std::vector<PlaceSpot> &spots, int &chosen, float &turn);  // false: no such list now
// The mouse moves the game's own pointer, as the Wii's remote does (x, y 0..1 across the picture): the game itself turns its view
// when it nears an edge, picks what is under it, and draws its eye there. on false gives the pointer back to the game.
void place_pointer(bool on, float x, float y);
bool place_pointer_on();
bool place_menu_open();
int place_menu_selection();  // the bar picked in it (its save and load page)  // the school's or the factory's own menu (save and load, options): the game shows no eye of its own then
// The mouse's aim in a level: while on, the hero the player moves turns on the spot to face the point of the picture at x (from -0.5,
// its left edge, to 0.5), seen across a picture of that aspect; off leaves him to the game.
void hero_aim(bool on, float x, float aspect);
// While the mouse aims, the game locks only a point of a target that is under the pointer, at (x, y) in its picture (0 to 1 across
// and down); aim_on_target says whether it has one. While the shot is held, what it has locked stays.
void aim_point(float x, float y, bool holding);
bool aim_on_target();
// Who the hero is, from the kind of character the game made him: 0 not known (or Ulrich), 1 Odd, 2 Aelita, 3 Yumi.
int hero_kind();
// While the mouse aims Odd holds his shooting pose (the shot button held): he shoots only while `held` (the left button) or once
// after `pressed` (it was just pressed).
void aim_fire(bool held, bool pressed);
// Whether the hero rides a vehicle (the Navskid): the mouse does not aim there.
bool in_vehicle();
// In the digital sea (the Navskid).
bool in_sea();
void sea_sight(bool on, float x, float y);
bool loading_still(std::string &name);  // the game loads with no picture behind its kankrelat: the next level's picture to show (DATA/LOADING/<name>.BKG)  // the Navskid's sight where the mouse pointer is (0 to 1 across and down)
bool pause_menu_open();
std::string pause_debug();  // the words pause_menu_open reads, for traces
int pause_selection();             // the highlighted line of the pause menu, 0 to 4
bool options_open();               // the pause menu's Options are up
bool help_open();
int evolution_box();  // the Evolutions' yes or no: -1 none, 0 yes, 1 no
int yes_no_box();                  // a yes or no box is up: -1 no; 0 yes is picked, 1 no                  // a help box (a tutorial) is up in a level
void evolutions_from(int hero);  // the next step (R1) goes straight to that hero
int evolutions_hero();             // the Evolutions: the hero shown (0 Odd, 1 Yumi, 2 Ulrich, 3 Aelita)
int evolutions_column();           // the picked box: column 0 to 3
int evolutions_row();              // and row 0 to 1
int options_selection();           // their highlighted line, 0 to 3
void set_options_selection(int line);
void set_pause_selection(int line);
int computer_icons(float xy[][2], int most);  // Jeremy's computer: its icons' frames (top left), the one framed
int computer_choice();
int holomap_spots(float xy[][2], int most, int &chosen, float (*world)[3] = nullptr);  // the map's territories on the picture (from 1), the one picked
void holomap_far(bool on);
bool holomap_sheet();
bool holomap_title_hidden();  // the map itself with the mouse: the game's title at the top not drawn (the name under the pointer instead)  // a territory gone into (its levels shown)
int holomap_level();   // there, the level picked (from 0, left to right)
std::string holomap_name(int territory, int language);  // its name, as the game writes it (language: PS2_LANGUAGE's number)
void holomap_choose(int i);
void holomap_spin(float rate, bool still);  // the map turned (radians a second: the stick, the pointer at a side); still: not going round by itself
void holomap_rise(float rate);  // the pointer at the top (up, > 0) or the bottom of the map: the camera rises or goes down
void set_computer_choice(int i);  // the game shows its lock marker (gs/pcsx2/wire.cpp watches its draws)
inline int pad_style() {
    const int chosen = g_settings.pad.load();
    return chosen >= 1 && chosen <= 5 ? chosen : g_pad_used.load();
}
// the keys that work cross, circle, square and triangle on the keyboard, short ("ESP|E|CG|CD"), for the icons
inline std::mutex g_pad_keys_lock;
inline std::string g_pad_keys;
inline std::string g_pad_key_files;  // the keyboard keys of cross, circle, square, triangle as the pack names them (launcher/boutons/clavier), "|" between
bool config_b();
bool cheat_waiting();  // a code given once has not been done yet

}  // namespace ps2::lyoko
