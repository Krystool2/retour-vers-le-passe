#include "window.hpp"
#include "big_stack_thread.hpp"
#include "stick_map.hpp"

#include "ps2/system.hpp"

#ifdef _WIN32
#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <psapi.h>
#include <shellapi.h>
#endif
#include <SDL.h>
#include <SDL_syswm.h>
#ifdef __APPLE__
#include <SDL_metal.h>
#include <mach/mach.h>
#endif
#ifndef _WIN32
#include <sys/resource.h>
#include <unistd.h>
#endif
#ifdef __linux__
#include <csignal>
#include <signal.h>
#include <sys/types.h>
#include <cerrno>
#include <cstring>
#include <sys/prctl.h>
#include <sys/syscall.h>
#ifdef __GLIBC__
#include <execinfo.h>
#endif
#endif

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <functional>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <thread>
#include <vector>

#include "keymap.hpp"
#include "quickmenu.hpp"
#include "lang.hpp"
#include "ps2/lyoko_cursor.hpp"
#include "ps2/lyoko.hpp"
#include "ps2/crash.hpp"
#include "ps2/hitch.hpp"
#include "ps2/os.hpp"
#include "ps2/video.hpp"
#include "stretch.hpp"
#include "../runtime/src/gs/backend.hpp"
namespace ps2::gs {
bool backend_automatic();  // gs.cpp: PCSX2's renderer was chosen at the start because the classic one has no real graphics chip here
}
#ifdef PS2_GPU
#include "../runtime/src/gs/gpu/overlay.hpp"
#include "ps2/film.hpp"
#include "ps2/disc.hpp"
#include "ps2/lyoko_cursor.hpp"
#include "ps2/pad_icons.hpp"  // the quick menu's panel in the WebGPU present pass
#include "ps2/debug_flags.hpp"
#endif

namespace {

enum Button : std::uint16_t {
    kSelect = 1u << 0, kL3 = 1u << 1, kR3 = 1u << 2, kStart = 1u << 3,
    kUp = 1u << 4, kRight = 1u << 5, kDown = 1u << 6, kLeft = 1u << 7,
    kL2 = 1u << 8, kR2 = 1u << 9, kL1 = 1u << 10, kR1 = 1u << 11,
    kTriangle = 1u << 12, kCircle = 1u << 13, kCross = 1u << 14, kSquare = 1u << 15,
};

struct PadBinding {
    SDL_GameControllerButton button;
    std::uint16_t mask;
};

constexpr PadBinding kPadButtons[] = {
    {SDL_CONTROLLER_BUTTON_A, kCross},          {SDL_CONTROLLER_BUTTON_B, kCircle},
    {SDL_CONTROLLER_BUTTON_X, kSquare},         {SDL_CONTROLLER_BUTTON_Y, kTriangle},
    {SDL_CONTROLLER_BUTTON_LEFTSHOULDER, kL1},  {SDL_CONTROLLER_BUTTON_RIGHTSHOULDER, kR1},
    {SDL_CONTROLLER_BUTTON_LEFTSTICK, kL3},     {SDL_CONTROLLER_BUTTON_RIGHTSTICK, kR3},
    {SDL_CONTROLLER_BUTTON_BACK, kSelect},      {SDL_CONTROLLER_BUTTON_START, kStart},
    {SDL_CONTROLLER_BUTTON_DPAD_UP, kUp},       {SDL_CONTROLLER_BUTTON_DPAD_DOWN, kDown},
    {SDL_CONTROLLER_BUTTON_DPAD_LEFT, kLeft},   {SDL_CONTROLLER_BUTTON_DPAD_RIGHT, kRight},
};

SDL_Window *g_window = nullptr;
#ifdef __APPLE__
SDL_MetalView g_metal_view = nullptr;
#endif
SDL_Renderer *g_renderer = nullptr;
SDL_Texture *g_texture = nullptr;
SDL_AudioDeviceID g_audio = 0;
ps2sound::SoundPipe *g_pipe = nullptr;  // the game's sound: pushed by the emulation thread, played (and stretched) by the device thread, host/stretch.hpp
// the keyboard drives the first controller port along with the first game controller, a second one is player 2; with
// PS2_MULTITAP=1 the first four controllers fill the first port's four multitap slots
SDL_GameController *g_pads[4] = {};
// PS2_PAD_LOG=1 prints every change of what the controller ports send to the game, and every rumble request
bool g_pad_log = false;
std::uint32_t g_tex_w = 0, g_tex_h = 0;
std::uint64_t g_last = 0;
std::vector<std::uint32_t> g_pixels;
bool g_gpu_present = false;
std::atomic<bool> g_open_advanced{false};
// F1 (or Select + Start) in a level: the game's pause menu is opened first (a press of Start), and ours then in it, in its look
std::atomic<std::uint64_t> g_pause_first_until{0};  // the game frame until which we wait for it (0: not waiting, 1: opening ours directly)
// the game's pause menu as it was on the screen when ours opened from it: ours is drawn in it (quickmenu GameSkin::screen)
std::vector<std::uint32_t> g_pause_screen;
std::uint32_t g_pause_screen_w = 0, g_pause_screen_h = 0;
int g_pause_screen_selected = 0;
bool g_pause_screen_asked = false;
int g_pause_screen_tries = 0;  // pictures of the game's pause menu taken again when its words were not found on one (a frame too early)
bool g_pause_screen_options = false;  // that picture is the game's Options
std::atomic<int> g_pause_mouse_x{-1}, g_pause_mouse_y{-1};  // the pointer in the game's pause menu (window pixels), for the eye  // Triangle in the game's pause menu: our settings open (on the window's thread)
// the mouse game in a level, right button held: the pointer is free, the aim's sight is drawn where it is (drawn pixels), and the
// hero turns toward it (as on Wii, where he faces the remote's point when he shoots)
std::atomic<bool> g_free_aim{false};
std::atomic<int> g_aim_x{-1}, g_aim_y{-1};
std::atomic<bool> g_aim_on_target{false};  // the sight is on the target the game has locked: red
// where the pointer is in the game's picture (0..1 across and down), as mouse_cursor last found it
double g_pointer_fx = -1, g_pointer_fy = -1;
int g_options_want = -1;  // the Options' bar under the pointer, to go to
int g_yes_no_want = -1;   // a yes or no box: the answer under the pointer (0 yes, 1 no)
// the pause menu's Options: the bar under that point (0 languages ... 3 sounds), -1 for none (measured on the game's picture)
int options_line(double fx, double fy) {
    if (fx < 0.234 || fx > 0.768) return -1;
    const int line = static_cast<int>(std::floor((fy - 0.176) / 0.0787));
    return line >= 0 && line < 4 ? line : -1;
}
bool g_menu_left = false;  // the left button in the menus, at the last look (a click is its press)
bool g_aim_left = false;                   // the left button, while the mouse aims, at the last look
std::atomic<bool> g_lock_held{false};  // L1 held: the game aims, locking onto the nearest target (the mouse pointer turns red)
std::atomic<Uint32> g_skip_until{0};  // until when the films' "Passer" shows (SDL ticks)
std::atomic<int> g_skip_progress{0};  // how far circle has been held, 0 to 1000

// Where the window thread is in its own loop ("asking the system for events", "drawing") and since when. Always on: two stores per
// step. The Linux watchdog prints it when no frame comes, so a window thread that is stuck in one call names the call (docs/linux.md,
// "The window freeze").
std::atomic<const char *> g_window_stage{nullptr};
std::atomic<std::int64_t> g_window_stage_since_ns{0};
void window_stage(const char *name) {
    g_window_stage_since_ns.store(ps2::hitch::now_ns(), std::memory_order_relaxed);
    g_window_stage.store(name, std::memory_order_release);
}

// --- keyboard and mouse (host/keymap.cpp, docs/keys.md) ---
//
// Which key works which button comes from keys.ini (written with the defaults on the first start, read again when the window
// gets the focus back after the file changed). The arrow keys are the D-pad only: they used to push the left stick as well, and
// a menu that reads both moved two entries for one press.
keymap::Config g_keys = keymap::defaults();
std::string g_keys_path;
std::filesystem::file_time_type g_keys_time{};
int g_mouse_sum_x = 0, g_mouse_sum_y = 0;  // mouse counts since the last sample (only while the mouse pushes a stick)
Uint32 g_mouse_sample = 0;
double g_mouse_vx = 0.0, g_mouse_vy = 0.0;  // counts per millisecond, smoothed
Uint32 g_wheel_up_until = 0, g_wheel_down_until = 0;
int g_last_dx = 0, g_last_dy = -1;  // the last direction the walk keys gave, for a roll without one

// The picture look (F2): how the picture is enlarged and smoothed for the window (display only, the game and the saved pictures do not
// change). The choice sits in keys.ini ('look = ...'); PS2_LOOK=0..5 or a look word overrides it for a run and is not written.
int g_look = keymap::kDefaultLook;
bool g_look_forced = false;
constexpr int kOverscanCount = 5;  // 0=off, 1=3%, 2=5%, 3=7%, 4=10%
int g_overscan = 0;

void apply_video_options() {
    ps2::set_video_options(static_cast<std::uint32_t>(g_look) | (static_cast<std::uint32_t>(g_overscan) << 8));
}

// The title shows the speed; for a few seconds after F5, F8 or F9 a message is put in front of it.
std::string g_speed_title = "ps2-native-recomp";
std::string g_game_title;  // optional PS2_WINDOW_TITLE, supplied by the launcher
std::string g_notice_text;
const char *const kStartNotice = "F1 = menu";  // the title for the first 30 s
Uint32 g_notice_until = 0;
// A short tone mixed into the game's sound says that a key worked, which the title cannot do in full screen. 0 none, else the kind of
// the message (1 saved, 2 loaded, 3 report written, 4 trouble). PS2_NO_BEEP=1 turns it off.
std::atomic<int> g_beep_request{0};
bool g_beep_on = true;

// The quick menu (F1, the extra menu key of keys.ini (none by default), hold Select then press Start or the Guide button on a controller;
// host/quickmenu.cpp). While it is open the
// emulation thread waits at the end of its frame (on_vblank), so the game stands still and makes no sound, and the window thread keeps
// drawing the last picture with the panel over it. The game's controller ports get nothing while it is open, and after it a port gets
// nothing until its buttons are all let go (the Enter or Cross that chose "Resume" must not reach the game).
quickmenu::Menu g_menu;
std::atomic<bool> g_menu_hold{false};
std::string g_key_note;  // the keys page's message line: what the last change did
std::string g_cheat_note;  // the cheats page's
bool g_menu_redraw = false;  // show the picture again: the panel changed while the game sends none
quickmenu::Picture g_menu_picture;
SDL_Texture *g_menu_texture = nullptr;  // the panel for the SDL renderer (PS2_SDL_RENDERER=1)
int g_menu_texture_w = 0, g_menu_texture_h = 0;
Uint32 g_menu_opened_ticks = 0;
bool g_block_input[4] = {};
int g_stick_step[4] = {};  // the left stick moving the highlight: -1 up, 1 down, 0 near the middle
// The inner resolution (PS2_SCALE): the one of this run, and the one keys.ini holds for the next start (the menu changes that one).
int g_scale_now = 1, g_scale_next = 1;
bool g_renderer_locked = false, g_other_renderer = false;  // PS2_GS was set before the start; PCSX2's renderer drew when the scale was last looked at
bool g_scale_locked = false;  // PS2_SCALE was set before the start: keys.ini does not count
// The filter of upscaled 2D art (PS2_SHARP_2D: 0 soft, 1 sharp, 2 sharpest), the same way: this run's and keys.ini's for the next start.
int g_sharp_now = 1, g_sharp_next = 1;
bool g_sharp_locked = false;
// A short note drawn over the picture for a moment after the menu is closed ("Saved", "Loaded"): the menu asked for a quick save or load
bool g_note_wanted = false;  // a save or load was asked by the menu: the next message about it is shown over the picture
std::string g_note_text;  // not empty while the note is up
Uint32 g_note_until = 0;
bool g_note_banner = false;  // the note is a setting changed with its key (F6, F7): the game's bar at the top (quickmenu::Menu::draw_banner)
bool g_overlay_on = false;  // g_menu_picture is laid over the game's picture (the menu, or the note)
std::uint64_t g_script_extra = 0;  // the pad script's clock goes on while the menu is open (the game's frames stand still)

void refresh_title() {
    std::string title = g_speed_title;
    if (!g_notice_text.empty()) title = g_notice_text + "   |   " + title;
    if (!g_game_title.empty()) title = g_game_title + "   |   " + title;
    SDL_SetWindowTitle(g_window, title.c_str());
}

bool create_renderer() {
    g_renderer = SDL_CreateRenderer(g_window, -1, SDL_RENDERER_ACCELERATED);
    if (!g_renderer) g_renderer = SDL_CreateRenderer(g_window, -1, SDL_RENDERER_SOFTWARE);
    if (!g_renderer) {
        std::fprintf(stderr, "SDL: %s\n", SDL_GetError());
        return false;
    }
    return true;
}

#ifdef __APPLE__
void destroy_metal_view() {
    if (!g_metal_view) return;
    SDL_Metal_DestroyView(g_metal_view);
    g_metal_view = nullptr;
}
#endif

bool attach_gpu() {
    if (std::getenv("PS2_SDL_RENDERER")) return false;
    SDL_SysWMinfo info;
    SDL_VERSION(&info.version);
    if (!SDL_GetWindowWMInfo(g_window, &info)) return false;
    ps2::WindowTarget target;
    int w = 0, h = 0;
    SDL_GetWindowSizeInPixels(g_window, &w, &h);
    target.width = static_cast<std::uint32_t>(w);
    target.height = static_cast<std::uint32_t>(h);
    switch (info.subsystem) {
#if defined(__APPLE__) && defined(SDL_VIDEO_DRIVER_COCOA)
    case SDL_SYSWM_COCOA:
        g_metal_view = SDL_Metal_CreateView(g_window);
        if (!g_metal_view) return false;
        target.kind = ps2::WindowTarget::Metal;
        target.surface = SDL_Metal_GetLayer(g_metal_view);
        break;
#endif
#if defined(SDL_VIDEO_DRIVER_X11)
    case SDL_SYSWM_X11:
        target.kind = ps2::WindowTarget::X11;
        target.display = info.info.x11.display;
        target.window = static_cast<std::uint64_t>(info.info.x11.window);
        break;
#endif
#if defined(SDL_VIDEO_DRIVER_WAYLAND)
    case SDL_SYSWM_WAYLAND:
        target.kind = ps2::WindowTarget::Wayland;
        target.display = info.info.wl.display;
        target.surface = info.info.wl.surface;
        break;
#endif
#if defined(SDL_VIDEO_DRIVER_WINDOWS)
    case SDL_SYSWM_WINDOWS:
        target.kind = ps2::WindowTarget::Win32;
        target.display = info.info.win.hinstance;
        target.surface = info.info.win.window;
        break;
#endif
    default: return false;
    }
    const bool attached = ps2::attach_window(target);
#ifdef __APPLE__
    if (!attached) destroy_metal_view();
#endif
    return attached;
}

// A controller's stick, stretched from the pad's round gate to the console's square one (host/stick_map.hpp). An axis the keyboard
// or the mouse already pushed (not 0x80) is left alone; the keyboard's own diagonal is shorter on purpose (push_stick).
void stick(SDL_GameController *pad, SDL_GameControllerAxis ax, SDL_GameControllerAxis ay, std::uint8_t &x, std::uint8_t &y) {
    std::uint8_t px, py;
    stick_map::to_bytes(SDL_GameControllerGetAxis(pad, ax), SDL_GameControllerGetAxis(pad, ay), px, py);
    if (x == 0x80) x = px;
    if (y == 0x80) y = py;
}

void rumble(int port) {
    static double last_strong[4] = {};
    static bool last_weak[4] = {};
    static Uint32 sent[4] = {};
    SDL_GameController *pad = g_pads[port];
    if (!pad) return;
    const std::uint16_t motors = ps2::pad_rumble(port);
    const double strong = (motors >> 8) < 16 ? 0.0 : std::sqrt((motors >> 8) / 255.0);
    const bool weak = motors & 1u;
    const Uint32 now = SDL_GetTicks();
    if (std::fabs(strong - last_strong[port]) <= 0.08 && weak == last_weak[port] && (!(strong > 0.0 || weak) || now - sent[port] < 100)) return;
    if (g_pad_log && (strong != last_strong[port] || weak != last_weak[port]))
        std::fprintf(stderr, "[pad] frame %llu port %d rumble: large motor %u, small motor %s\n", static_cast<unsigned long long>(ps2::frames_run()), port + 1,
                     motors >> 8, weak ? "on" : "off");
    last_strong[port] = strong;
    last_weak[port] = weak;
    sent[port] = now;
    SDL_GameControllerRumble(pad, static_cast<Uint16>(strong * 65535.0), weak ? 0xFFFF : 0, strong > 0.0 || weak ? 200 : 0);
}

const char *pad_kind(SDL_GameController *pad) {
    switch (SDL_GameControllerGetType(pad)) {
    case SDL_CONTROLLER_TYPE_XBOX360: return "Xbox 360";
    case SDL_CONTROLLER_TYPE_XBOXONE: return "Xbox One/Series";
    case SDL_CONTROLLER_TYPE_PS3: return "DualShock 3";
    case SDL_CONTROLLER_TYPE_PS4: return "DualShock 4";
    case SDL_CONTROLLER_TYPE_PS5: return "DualSense";
    case SDL_CONTROLLER_TYPE_NINTENDO_SWITCH_PRO: return "Switch Pro";
    case SDL_CONTROLLER_TYPE_VIRTUAL: return "virtual";
    default: return "generic";
    }
}

// The controller the buttons' names and icons follow (lyoko::pad_style: the game's "Manette" setting, or with "automatique" what the
// player touched last). The launcher's PS2_PAD_STYLE is the setting's first value, when lyoko.ini has none yet.
int style_of(SDL_GameController *pad) {
    if (const char *name = SDL_GameControllerName(pad); name && std::string(name).find("Steam Deck") != std::string::npos) return 5;
    switch (SDL_GameControllerGetType(pad)) {
    case SDL_CONTROLLER_TYPE_PS3: case SDL_CONTROLLER_TYPE_PS4: case SDL_CONTROLLER_TYPE_PS5: return 3;
    case SDL_CONTROLLER_TYPE_NINTENDO_SWITCH_PRO: return 4;
#if SDL_VERSION_ATLEAST(2, 24, 0)
    case SDL_CONTROLLER_TYPE_NINTENDO_SWITCH_JOYCON_LEFT: case SDL_CONTROLLER_TYPE_NINTENDO_SWITCH_JOYCON_RIGHT:
    case SDL_CONTROLLER_TYPE_NINTENDO_SWITCH_JOYCON_PAIR: return 4;
#endif
    default: return 2;
    }
}
// Nintendo's A jumps, as on that console: its A and B (the right and bottom buttons) do the game's cross and circle, the other way
// round from their places; X and Y stay where they are (triangle and square).
bool nintendo_buttons(SDL_GameController *pad) {
    const int chosen = ps2::lyoko::g_settings.pad.load();
    return chosen == 4 || (chosen == 0 && style_of(pad) == 4);
}
// the key shown for one of the controller's buttons: the one set for it in the settings (keys.ini, the advanced options), each player's
// own; with the mouse game a mouse button set for it comes first
int shown_input(int action) {
    int first = -1;
    for (int input : g_keys.inputs[action]) {
        if (first < 0) first = input;
        if (g_keys.mouse_stick == 2 && input >= keymap::kMouseLeft && input <= keymap::kMouseX2) return input;
    }
    return first;
}
std::string shown_key(int action) { const int input = shown_input(action); return input < 0 ? "none" : keymap::layout_name(input); }

void pad_words(std::string &ok, std::string &back) {
    switch (ps2::lyoko::pad_style()) {
    case 2: case 5: ok = "A", back = "B"; break;
    case 3: ok = lang::tr("Croix"), back = lang::tr("Rond"); break;
    case 4: ok = "A", back = "B"; break;
    default: {  // the keyboard: the keys set for Cross and Circle
        const auto key = [](int action, const char *usual) -> std::string {
            const int input = shown_input(action);
            return input < 0 ? lang::tr(usual) : keymap::shown_name(input);
        };
        const bool mouse = g_keys.mouse_stick == 2;  // the mouse game: the inputs set for its OK and back
        ok = key(mouse ? keymap::MouseOk : keymap::Cross, "Entree"), back = key(mouse ? keymap::MouseBack : keymap::Circle, "Echap");
    }
    }
}
// the keys of cross, circle, square and triangle, short, for the game's icons
// the pack's file for a key (launcher/boutons/clavier), "" when it has none
std::string key_file(const std::string &k) {
    // every key a keyboard can name has a picture: those of the pack (launcher/boutons/clavier), else a blank key
    std::string low;
    for (char ch : k) low += static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    if (low.rfind("keypad ", 0) == 0) low = low.substr(7);  // the keypad's keys: as the main ones
    if (low.size() == 1 && std::isalnum(static_cast<unsigned char>(low[0]))) return low;
    if (low.find("mouse") != std::string::npos) {
        if (low.find("left") != std::string::npos) return "left_mouse_button";
        if (low.find("right") != std::string::npos) return "right_mouse_button";
        if (low.find("middle") != std::string::npos) return "middle_mouse_button";
        return "mouse";  // the side buttons
    }
    static const std::map<std::string, std::string> kFiles = {
        {"space", "space"}, {"return", "return"}, {"enter", "return"}, {"escape", "escape"}, {"esc", "escape"}, {"tab", "tab"},
        {"backspace", "backspace"}, {"delete", "delete"}, {"capslock", "caps_lock"}, {"insert", "insert"}, {"home", "home"},
        {"end", "end"}, {"pageup", "page_up"}, {"pagedown", "page_down"}, {"printscreen", "print"}, {"pause", "pause"},
        {"numlock", "num"}, {"numlockclear", "num"}, {"up", "arrow_up"}, {"down", "arrow_down"}, {"left", "arrow_left"},
        {"right", "arrow_right"}, {"wheel up", "scroll_up"}, {"wheel down", "scroll_down"}, {"-", "minus"}, {"=", "equals"},
        {"[", "bracket_left"}, {"]", "bracket_right"}, {"\\", "backslash"}, {";", "semicolon"}, {"'", "apostrophe"}, {"`", "grave"},
        {",", "comma"}, {".", "period"}, {"/", "forward_slash"}, {"*", "asterisk"}, {"+", "plus"}};
    if (const auto it = kFiles.find(low); it != kFiles.end()) return it->second;
    if (low.size() >= 2 && low[0] == 'f' && std::isdigit(static_cast<unsigned char>(low[1])) && std::atoi(low.c_str() + 1) <= 12) return low;
    if (low.find("shift") != std::string::npos) return "shift";
    if (low.find("ctrl") != std::string::npos) return "control";
    if (low.find("alt") != std::string::npos || low.find("option") != std::string::npos) return "alt";
    if (low.find("gui") != std::string::npos || low.find("command") != std::string::npos || low.find("windows") != std::string::npos) return "super";
    return low.empty() || low == "none" ? "" : "key";
}

// the keys of cross, circle, square, triangle, L1 and R1, for the game's icons; in the mouse game the mouse's own: in the menus the
// left button picks (cross) and the right one goes back (circle), in a level the left button shoots (square) and the right one aims (L1)
void note_pad_keys(bool menus = false) {
    std::string keys, files;
    const bool mouse = g_keys.mouse_stick == 2;
    for (int action = 12; action < 18; ++action) {  // cross, circle, square, triangle, L1, R1 (keymap.cpp's order)
        std::string k = shown_key(action);  // the key set for it
        // the mouse game: the inputs set for "OK / shoot" and "back / aim" show where they act (OK and back in the menus, shoot
        // (square) in a level)
        if (mouse && menus && action == 12) k = shown_key(keymap::MouseOk);
        if (mouse && menus && action == 13) k = shown_key(keymap::MouseBack);
        if (mouse && !menus && action == 14) k = shown_key(keymap::MouseOk);
        // (L1 keeps its own key: the right button only aims, and the powers that ask for L1, Yumi's balance, need that key)
        files += (action > 12 ? "|" : "") + key_file(k);
        if (k == "Space") k = "ESP";
        else if (k.find("Mouse") != std::string::npos) k = k.rfind("Left", 0) == 0 ? "CG" : k.rfind("Right", 0) == 0 ? "CD" : "CM";
        else if (k.find("Shift") != std::string::npos) k = "MAJ";
        else if (k == "Return" || k == "Enter") k = "ENT";
        else if (k == "Escape") k = "ECH";
        else if (k == "none") k = "";
        keys += (action > 12 ? "|" : "") + k.substr(0, 3);
    }
    std::lock_guard lock(ps2::lyoko::g_pad_keys_lock);
    ps2::lyoko::g_pad_keys = keys;
    ps2::lyoko::g_pad_key_files = files;
}

const char *or_unknown(const char *name) { return name ? name : "a controller"; }

// a new controller takes the first free port, the second one plugs in player 2; with a multitap there are four
void open_pad(int device) {
    // The pad test (host/pad_test.cpp) plugs virtual controllers in and expects them in the first ports: with PS2_PAD_NO_HARDWARE=1
    // a real controller that is plugged in stays out, so it cannot take a port from the test's own pads.
    static const bool no_hardware = [] {
        const std::string value = ps2::os::env("PS2_PAD_NO_HARDWARE");
        return !value.empty() && value != "0";
    }();
    if (no_hardware && !SDL_JoystickIsVirtual(device)) return;
    const SDL_JoystickID id = SDL_JoystickGetDeviceInstanceID(device);
    for (SDL_GameController *pad : g_pads)
        if (pad && SDL_JoystickInstanceID(SDL_GameControllerGetJoystick(pad)) == id) return;
    for (int port = 0; port < ps2::pad_count(); ++port)
        if (!g_pads[port]) {
            g_pads[port] = SDL_GameControllerOpen(device);
            if (g_pads[port]) std::fprintf(stderr, "[pad] %s (%s) in port %d\n", or_unknown(SDL_GameControllerName(g_pads[port])), pad_kind(g_pads[port]), port + 1);
            else std::fprintf(stderr, "[pad] cannot open controller %d: %s\n", device, SDL_GetError());
            return;
        }
    std::fprintf(stderr, "[pad] %s is not used: %s have a controller\n", or_unknown(SDL_GameControllerNameForIndex(device)),
                 ps2::pad_count() == 4 ? "the four ports" : "both ports");
}

void close_pad(SDL_JoystickID id) {
    for (int port = 0; port < ps2::pad_count(); ++port) {
        SDL_GameController *&pad = g_pads[port];
        if (!pad || SDL_JoystickInstanceID(SDL_GameControllerGetJoystick(pad)) != id) continue;
        std::fprintf(stderr, "[pad] %s unplugged from port %d\n", or_unknown(SDL_GameControllerName(pad)), port + 1);
        SDL_GameControllerClose(pad);
        pad = nullptr;
    }
}

// --- PS2_PAD_SCRIPT: virtual controllers, to test without hardware ---
//
// PS2_PAD_SCRIPT=<file> plugs in virtual game controllers (SDL's virtual joysticks, which go through the same game controller
// code as a real pad) and plays a sequence on them, one step per line, at a video frame of the game:
//   <frame> plug <n>                          plugs in virtual controller n (0 to 3)
//   <frame> unplug <n>                        pulls it out again
//   <frame> button <n> <name> <frames>        holds a button: a b x y back guide start leftstick rightstick leftshoulder
//                                             rightshoulder dpup dpdown dpleft dpright
//   <frame> axis <n> <name> <value> <frames>  holds a stick or a trigger: leftx lefty rightx righty from -32768 to 32767 (0 is
//                                             the middle, negative is left or up), lefttrigger righttrigger from 0 to 32767
// Lines starting with # are comments. Controller input then counts while the window is in the background too, so a test
// does not depend on which window has the focus.
struct Step {
    enum Kind { kPlug, kUnplug, kButton, kAxis };
    std::uint64_t frame = 0, frames = 0;
    Kind kind = kPlug;
    int pad = 0, control = 0, value = 0;
};

struct Hold {
    std::uint64_t until = 0;
    int pad = 0, control = 0;
    bool axis = false;
};

struct VirtualPad {
    SDL_Joystick *joystick = nullptr;
    Uint16 low = 0, high = 0;
};

std::vector<Step> g_script;
std::size_t g_next_step = 0;
std::vector<Hold> g_holds;
VirtualPad g_virtual[4];

int SDLCALL virtual_rumble(void *user, Uint16 low, Uint16 high) {
    const int n = static_cast<int>(reinterpret_cast<std::intptr_t>(user));
    VirtualPad &v = g_virtual[n];
    if (low != v.low || high != v.high)
        std::fprintf(stderr, "[pad] frame %llu virtual controller %d rumbles: low %u high %u\n", static_cast<unsigned long long>(ps2::frames_run()), n, low, high);
    v.low = low;
    v.high = high;
    return 0;
}

Sint16 raw_axis(int control, int value) {
    // the game controller layer maps a trigger's whole joystick range onto 0..32767, so a trigger at rest is the joystick minimum
    if (control == SDL_CONTROLLER_AXIS_TRIGGERLEFT || control == SDL_CONTROLLER_AXIS_TRIGGERRIGHT)
        return static_cast<Sint16>(std::clamp(value * 2 - 32768, -32768, 32767));
    return static_cast<Sint16>(std::clamp(value, -32768, 32767));
}

void load_pad_script(const std::string &path) {
    std::FILE *f = ps2::os::open(path, "r");
    if (!f) {
        std::fprintf(stderr, "[pad] cannot read %s\n", path.c_str());
        return;
    }
    char line[256];
    int number = 0;
    while (std::fgets(line, sizeof line, f)) {
        ++number;
        char what[32] = {}, name[32] = {};
        unsigned long long frame = 0, frames = 0;
        int pad = 0, value = 0;
        if (line[0] == '#') continue;
        const int fields = std::sscanf(line, "%llu %31s %d %31s", &frame, what, &pad, name);
        if (fields <= 0) continue;
        Step step;
        step.frame = frame;
        step.pad = pad;
        const std::string w = what;
        bool ok = fields >= 3 && pad >= 0 && pad < 4;
        if (ok && (w == "plug" || w == "unplug")) step.kind = w == "plug" ? Step::kPlug : Step::kUnplug;
        else if (ok && w == "button" && std::sscanf(line, "%*u %*s %*d %*s %llu", &frames) == 1) {
            step.kind = Step::kButton;
            step.control = SDL_GameControllerGetButtonFromString(name);
            ok = step.control != SDL_CONTROLLER_BUTTON_INVALID;
        } else if (ok && w == "axis" && std::sscanf(line, "%*u %*s %*d %*s %d %llu", &value, &frames) == 2) {
            step.kind = Step::kAxis;
            step.control = SDL_GameControllerGetAxisFromString(name);
            step.value = value;
            ok = step.control != SDL_CONTROLLER_AXIS_INVALID;
        } else ok = false;
        if (!ok) {
            std::fprintf(stderr, "[pad] %s line %d is not a step: %s", path.c_str(), number, line);
            continue;
        }
        step.frames = frames;
        g_script.push_back(step);
    }
    std::fclose(f);
    std::stable_sort(g_script.begin(), g_script.end(), [](const Step &a, const Step &b) { return a.frame < b.frame; });
    std::fprintf(stderr, "[pad] playing %zu steps from %s on virtual controllers\n", g_script.size(), path.c_str());
}

void plug_virtual(int n, bool on) {
    VirtualPad &v = g_virtual[n];
    if (on == (v.joystick != nullptr)) return;
    if (!on) {
        const SDL_JoystickID id = SDL_JoystickInstanceID(v.joystick);
        SDL_JoystickClose(v.joystick);
        v.joystick = nullptr;
        for (int i = 0; i < SDL_NumJoysticks(); ++i)
            if (SDL_JoystickGetDeviceInstanceID(i) == id) {
                SDL_JoystickDetachVirtual(i);
                break;
            }
        return;
    }
    static const char *const kNames[4] = {"ps2run virtual controller 0", "ps2run virtual controller 1", "ps2run virtual controller 2",
                                          "ps2run virtual controller 3"};
    SDL_VirtualJoystickDesc desc;
    SDL_zero(desc);
    desc.version = SDL_VIRTUAL_JOYSTICK_DESC_VERSION;
    desc.type = SDL_JOYSTICK_TYPE_GAMECONTROLLER;
    desc.naxes = SDL_CONTROLLER_AXIS_MAX;
    desc.nbuttons = SDL_CONTROLLER_BUTTON_DPAD_RIGHT + 1;
    desc.name = kNames[n];
    desc.userdata = reinterpret_cast<void *>(static_cast<std::intptr_t>(n));
    desc.Rumble = virtual_rumble;
    const int device = SDL_JoystickAttachVirtualEx(&desc);
    v.joystick = device >= 0 ? SDL_JoystickOpen(device) : nullptr;
    if (!v.joystick) {
        std::fprintf(stderr, "[pad] cannot attach virtual controller %d: %s\n", n, SDL_GetError());
        return;
    }
    SDL_JoystickSetVirtualAxis(v.joystick, SDL_CONTROLLER_AXIS_TRIGGERLEFT, SDL_JOYSTICK_AXIS_MIN);
    SDL_JoystickSetVirtualAxis(v.joystick, SDL_CONTROLLER_AXIS_TRIGGERRIGHT, SDL_JOYSTICK_AXIS_MIN);
}

// runs before SDL reads its events, which apply the values set here (and bring the plug and unplug events)
void play_pad_script() {
    static Uint32 last_ticks = SDL_GetTicks(), menu_ms = 0;
    const Uint32 ticks = SDL_GetTicks();
    if (g_menu.is_open()) {
        menu_ms += ticks - last_ticks;
        g_script_extra += menu_ms / 17;  // about one frame of the script per 1/60 s while the game waits
        menu_ms %= 17;
    }
    last_ticks = ticks;
    const std::uint64_t now = ps2::frames_run() + g_script_extra;
    for (auto h = g_holds.begin(); h != g_holds.end();) {
        if (now < h->until) {
            ++h;
            continue;
        }
        if (SDL_Joystick *j = g_virtual[h->pad].joystick) {
            if (h->axis) SDL_JoystickSetVirtualAxis(j, h->control, raw_axis(h->control, 0));
            else SDL_JoystickSetVirtualButton(j, h->control, SDL_RELEASED);
        }
        h = g_holds.erase(h);
    }
    for (; g_next_step < g_script.size() && g_script[g_next_step].frame <= now; ++g_next_step) {
        const Step &s = g_script[g_next_step];
        if (s.kind == Step::kPlug || s.kind == Step::kUnplug) {
            plug_virtual(s.pad, s.kind == Step::kPlug);
            continue;
        }
        SDL_Joystick *j = g_virtual[s.pad].joystick;
        if (!j) {
            std::fprintf(stderr, "[pad] frame %llu: virtual controller %d is not plugged in\n", static_cast<unsigned long long>(now), s.pad);
            continue;
        }
        if (s.kind == Step::kAxis) SDL_JoystickSetVirtualAxis(j, s.control, raw_axis(s.control, s.value));
        else SDL_JoystickSetVirtualButton(j, s.control, SDL_PRESSED);
        g_holds.push_back(Hold{now + s.frames, s.pad, s.control, s.kind == Step::kAxis});
    }
}

// --- the key file and the key card ---

void apply_mouse_mode() {
    // a mouse that pushes a stick needs the pointer locked in the window, else it runs into the window's edge
    // at the school, the factory and Jeremy's computer the mouse is a pointer (the eye follows it, mouse_cursor): the pointer is free there
    const std::uint32_t where = ps2::lyoko::place();
    const bool pointer = (where == 1 || where == 4 || where == 6 || where == 7 || where == 8 || ps2::lyoko::pause_menu_open() || ps2::lyoko::in_sea()) && g_keys.mouse_stick == 2;
    const bool want = g_window && g_keys.mouse_stick != 0 && !pointer && !g_free_aim.load() && !g_menu.is_open() && (SDL_GetWindowFlags(g_window) & SDL_WINDOW_INPUT_FOCUS);
    if ((SDL_GetRelativeMouseMode() == SDL_TRUE) != want) SDL_SetRelativeMouseMode(want ? SDL_TRUE : SDL_FALSE);
    g_mouse_sum_x = g_mouse_sum_y = 0;
    g_mouse_vx = g_mouse_vy = 0.0;
}

void remember_keys_time() {
    std::error_code error;
    const auto t = std::filesystem::last_write_time(ps2::os::path(g_keys_path), error);
    if (!error) g_keys_time = t;
}

// Reads keys.ini; writes it with the defaults when it is missing. A line that cannot be read is logged and ignored.
void load_keys() {
    std::string text;
    bool have = false;
    if (std::FILE *f = ps2::os::open(g_keys_path, "rb")) {
        char buffer[4096];
        std::size_t n;
        while ((n = std::fread(buffer, 1, sizeof buffer, f)) > 0) text.append(buffer, n);
        std::fclose(f);
        have = true;
    } else if (std::FILE *out = ps2::os::open(g_keys_path, "w")) {
        const std::string defaults = keymap::default_file_text();
        std::fwrite(defaults.data(), 1, defaults.size(), out);
        std::fclose(out);
        std::fprintf(stderr, "[keys] wrote %s with the default keys\n", g_keys_path.c_str());
    } else {
        std::fprintf(stderr, "[keys] cannot write %s: the default keys are used and cannot be changed\n", g_keys_path.c_str());
    }
    keymap::Config config = keymap::defaults();
    std::vector<std::string> problems;
    if (have) keymap::parse(text, config, problems);
    // The app may write its choice of the renderer before the game's first start: then the file becomes the full one with that choice.
    if (have && text.starts_with(keymap::kAppMark)) {
        if (std::FILE *out = ps2::os::open(g_keys_path, "w")) {
            const std::string full = keymap::with_renderer(keymap::default_file_text(), config.renderer == 1);
            std::fwrite(full.data(), 1, full.size(), out);
            std::fclose(out);
        }
    }
    for (const std::string &p : problems) std::fprintf(stderr, "[keys] %s, %s\n", g_keys_path.c_str(), p.c_str());
    // the mouse plays by default now (the pointer in the menus, the camera in the levels): a file written before, still with the
    // mouse off, takes it once; a player who turns it off afterwards keeps it off (the file then has the mark)
    if (have && config.mouse_stick == 0 && text.find("mouse_v2") == std::string::npos) {
        config.mouse_stick = 2;
        text = keymap::with_mouse_stick(text, 2) + "\n# mouse_v2 (the mouse plays by default since January 2027)\n";
        if (std::FILE *out = ps2::os::open(g_keys_path, "w")) {
            std::fwrite(text.data(), 1, text.size(), out);
            std::fclose(out);
        }
        std::fprintf(stderr, "[keys] the mouse now plays (mouse_stick = right)\n");
    }
    // keys only (the mouse is left out of the game): a file that still has a mouse button for Square, Triangle or R1 as the app first set
    // them (the left button for Square, the right one for Triangle or R1) takes the keys instead; any other choice of the player stays
    {
        const auto has = [&](int action, int input) {
            const std::vector<int> &v = config.inputs[action];
            return std::find(v.begin(), v.end(), input) != v.end();
        };
        if (have && (has(keymap::Square, keymap::kMouseLeft) || has(keymap::Triangle, keymap::kMouseRight) || has(keymap::R1, keymap::kMouseRight))) {
            const keymap::Config fresh = keymap::defaults();
            for (int action : {static_cast<int>(keymap::Square), static_cast<int>(keymap::Triangle), static_cast<int>(keymap::R1), static_cast<int>(keymap::Circle),
                               static_cast<int>(keymap::L1), static_cast<int>(keymap::Roll)}) {
                config.inputs[action] = fresh.inputs[action];
                text = keymap::with_inputs(text, action, fresh.inputs[action]);
            }
            config.mouse_stick = 0;
            text = keymap::with_mouse_stick(text, 0);
            if (std::FILE *out = ps2::os::open(g_keys_path, "w")) {
                std::fwrite(text.data(), 1, text.size(), out);
                std::fclose(out);
            }
            std::fprintf(stderr, "[keys] %s: keys only now (G hits, T powers, F aims)\n", g_keys_path.c_str());
        }
    }
    g_keys = config;
    if (!g_look_forced && config.look >= 0) g_look = config.look;
    g_keys.look = g_look;
    apply_video_options();
    remember_keys_time();
    std::fprintf(stderr, "[keys] %s: %s%zu problem%s; mouse stick %s\n", g_keys_path.c_str(), have ? "read, " : "defaults, ", problems.size(),
                 problems.size() == 1 ? "" : "s", g_keys.mouse_stick == 0 ? "off" : g_keys.mouse_stick == 1 ? "left" : "right");
    apply_mouse_mode();
}

// when the window gets the focus back, and when the key card opens: pick up changes the player made to keys.ini
void reload_keys_if_changed() {
    if (g_keys_path.empty()) return;
    std::error_code error;
    const auto t = std::filesystem::last_write_time(ps2::os::path(g_keys_path), error);
    if (error || t != g_keys_time) load_keys();  // missing: written again with the defaults
}

#ifdef _WIN32
void edit_keys_file() {
    const std::wstring path = ps2::os::path(g_keys_path).wstring();
    if (reinterpret_cast<INT_PTR>(ShellExecuteW(nullptr, L"open", path.c_str(), nullptr, nullptr, SW_SHOWNORMAL)) <= 32)
        ShellExecuteW(nullptr, L"open", L"notepad.exe", (L"\"" + path + L"\"").c_str(), nullptr, SW_SHOWNORMAL);
}
#endif

// F1 (or the help key, H by default): the key card. A message box of the system. The buttons are the quick save and the quick load,
// for laptops where F5 and F8 need the Fn key.
//
// Windows and macOS: the box blocks the window thread while it is open (Windows keeps answering the window's messages inside the box;
// the game holds: the picture stands, the sound goes quiet, and it goes on where it was when the box closes).
//
// Everywhere else (Linux, the BSDs): the box runs on a thread of its own and the game keeps running behind it. SDL's box there is a
// separate program (zenity) or a window of the compositor, and the window thread must never wait for it: a box that is hidden by the
// compositor, opened on another workspace, or simply not noticed stopped the whole game for as long as it stood (the window thread
// answers the compositor, draws the pictures and takes the emulation's frames; GTA III froze 14 s that way on 2026-10-29,
// docs/linux.md "The window freeze"). The answer is taken in poll(), on the window thread.
#if !defined(_WIN32) && !defined(__APPLE__)
#define PS2_KEY_CARD_ON_A_THREAD 1
#endif

enum KeyCardChoice { kCardClose, kCardSave, kCardLoad, kCardEdit };

struct KeyCard {
    std::string text;
    std::atomic<int> state{0};  // 0 no box, 1 the box is open (its thread is in SDL_ShowMessageBox), 2 closed, the answer waits in poll()
    std::atomic<int> chosen{kCardClose};
    std::atomic<bool> failed{false};
    ps2::hitch::Clock::time_point opened{};
};
// never destroyed: a box that is still open when the program ends must not meet a destroyed object
KeyCard &g_card = *new KeyCard;
Uint32 g_focus_gained_ticks = 0;  // when the window last got the keyboard focus, for the log line when the card opens

void close_menu_if_open(const char *why);

// what happens after the box: the cursor back, the mouse mode again, the button that was chosen
void key_card_answer(int chosen) {
    SDL_ShowCursor(g_menu.is_open() ? SDL_ENABLE : SDL_DISABLE);
    apply_mouse_mode();
    if (chosen == kCardSave || chosen == kCardLoad) {
        close_menu_if_open("a button of the key card");  // the card was opened from the menu, which still holds the game
        g_note_wanted = true;
        ps2::quick_request(chosen == kCardSave ? ps2::QuickKey::save : ps2::QuickKey::load);
    }
#ifdef _WIN32
    else if (chosen == kCardEdit) edit_keys_file();
#endif
}

// the window thread, once per pass of poll(): the box on its thread has closed
void take_key_card_answer() {
#ifdef PS2_KEY_CARD_ON_A_THREAD
    if (g_card.state.load(std::memory_order_acquire) != 2) return;
    const double seconds = ps2::hitch::ms_since(g_card.opened) / 1000.0;
    if (!g_card.failed.load()) std::fprintf(stderr, "[keys] the key card was closed after %.1f s (the game ran on behind it)\n", seconds);
    const int chosen = g_card.chosen.load();
    g_card.state.store(0, std::memory_order_release);
    key_card_answer(chosen);
#endif
}

// why: the name of the key that opened it, for the log (how a card opens that nobody meant to open is the question this answers)
void show_key_card(const char *why) {
#ifdef PS2_KEY_CARD_ON_A_THREAD
    if (g_card.state.load(std::memory_order_acquire) != 0) return;  // one box at a time
#endif
    reload_keys_if_changed();
    g_card.text = keymap::card_text(g_keys);
    if (!g_keys_path.empty())
        g_card.text += "\nTo change keys: \"Change keys\" in the quick menu, or edit this file (the game reads it again when you come back):\n" + g_keys_path + "\n";
    if (g_notice_text == kStartNotice) {
        g_notice_text.clear();
        refresh_title();
    }
    const Uint32 since_focus = SDL_GetTicks() - g_focus_gained_ticks;
    std::fprintf(stderr, "[keys] the key card opens (%s; the window got the keyboard focus %s)\n", why,
                 g_focus_gained_ticks && since_focus < 3000 ? (std::to_string(since_focus) + " ms before").c_str() : "more than 3 s before or never");
    SDL_SetRelativeMouseMode(SDL_FALSE);  // the box needs the pointer
    SDL_ShowCursor(SDL_ENABLE);
    g_card.opened = ps2::hitch::Clock::now();
#ifdef PS2_KEY_CARD_ON_A_THREAD
    g_card.failed.store(false);
    g_card.chosen.store(kCardClose);
    g_card.state.store(1, std::memory_order_release);
    std::thread([] {
        SDL_MessageBoxButtonData buttons[] = {
            {SDL_MESSAGEBOX_BUTTON_RETURNKEY_DEFAULT | SDL_MESSAGEBOX_BUTTON_ESCAPEKEY_DEFAULT, kCardClose, "Close"},
            {0, kCardSave, "Quick save (F5)"},
            {0, kCardLoad, "Quick load (F8)"},
        };
        SDL_MessageBoxData box{};
        box.flags = SDL_MESSAGEBOX_INFORMATION;
        box.window = nullptr;  // the box is not tied to the game window, whose thread is not the one that waits for it
        box.title = "Keys (F1)";
        box.message = g_card.text.c_str();
        box.numbuttons = static_cast<int>(std::size(buttons));
        box.buttons = buttons;
        int chosen = kCardClose;
        if (SDL_ShowMessageBox(&box, &chosen) != 0) {
            std::fprintf(stderr, "[keys] cannot show the key card: %s\n", SDL_GetError());
            g_card.failed.store(true);
            chosen = kCardClose;
        }
        g_card.chosen.store(chosen);
        g_card.state.store(2, std::memory_order_release);
    }).detach();
#else
    SDL_MessageBoxButtonData buttons[] = {
        {SDL_MESSAGEBOX_BUTTON_RETURNKEY_DEFAULT | SDL_MESSAGEBOX_BUTTON_ESCAPEKEY_DEFAULT, kCardClose, "Close"},
        {0, kCardSave, "Quick save (F5)"},
        {0, kCardLoad, "Quick load (F8)"},
#ifdef _WIN32
        {0, kCardEdit, "Edit keys.ini"},
#endif
    };
    SDL_MessageBoxData box{};
    box.flags = SDL_MESSAGEBOX_INFORMATION;
    box.window = g_window;
    box.title = "Keys (F1)";
    box.message = g_card.text.c_str();
    box.numbuttons = static_cast<int>(std::size(buttons));
    box.buttons = buttons;
    int chosen = kCardClose;
    if (SDL_ShowMessageBox(&box, &chosen) != 0) {
        std::fprintf(stderr, "[keys] cannot show the key card: %s\n", SDL_GetError());
        chosen = kCardClose;
    }
    key_card_answer(chosen);
#endif
}

// A stick pushed by keys: all the way in a direction; two keys make a diagonal that is as far from the middle as a straight push
// (not 1.4 times as far, which the game would take as a push past the stick's circle).
// the keys push the stick all the way, diagonals included: the game runs only when the stick is far enough on its axes (a diagonal
// cut to the circle, 90 of 127 on each, made the hero walk)
void push_stick(int dx, int dy, std::uint8_t &x, std::uint8_t &y) {
    if (dx) x = dx < 0 ? 0x00 : 0xFF;
    if (dy) y = dy < 0 ? 0x00 : 0xFF;
}

// the mouse as a stick: how fast it moves, sampled every 16 ms (the window thread runs more often than the game's frames)
void mouse_stick_value(std::uint8_t &x, std::uint8_t &y) {
    const Uint32 now = SDL_GetTicks();
    const Uint32 dt = now - g_mouse_sample;
    if (dt >= 16) {
        g_mouse_vx = g_mouse_vx * 0.5 + 0.5 * g_mouse_sum_x / dt;
        g_mouse_vy = g_mouse_vy * 0.5 + 0.5 * g_mouse_sum_y / dt;
        g_mouse_sum_x = g_mouse_sum_y = 0;
        g_mouse_sample = now;
    }
    const auto level = [&](double v) {
        double d = v * 60.0 * g_keys.mouse_speed;
        // past the game's own dead zone at once, so slow mouse moves still turn the camera
        if (std::abs(d) > 2.0) d += std::copysign(g_keys.mouse_deadzone * 127.0, d);
        return static_cast<std::uint8_t>(std::clamp(128.0 + d, 0.0, 255.0));
    };
    x = level(g_keys.mouse_invert & 1 ? -g_mouse_vx : g_mouse_vx);
    y = level(g_keys.mouse_invert & 2 ? -g_mouse_vy : g_mouse_vy);
}

// the keyboard and the mouse as the first controller
void open_menu(const char *why);
void window_pixels(int &w, int &h);
// the Holomap with the mouse: the stick's sides turn the map (not given to the game); the territory a click went for, and when
bool g_holo_eats_stick = false;
std::mutex g_holo_hover_lock;
std::string g_holo_hover;  // the name of the territory under the pointer (mouse_cursor writes it above the eye, as on Wii)
int g_holo_go = -1;
Uint32 g_holo_go_at = 0, g_holo_go_wait = 0;  // (the wait: the map turning to a territory just picked)
void read_keyboard(std::uint16_t &pressed, std::uint8_t &lx, std::uint8_t &ly, std::uint8_t &rx, std::uint8_t &ry) {
    static const std::uint16_t kDpad[] = {kUp, kDown, kLeft, kRight};
    const Uint8 *keys = SDL_GetKeyboardState(nullptr);
    // mouse buttons only count while the window is the one in front (a click on another window is not for the game)
    const bool focus = !g_window || (SDL_GetWindowFlags(g_window) & SDL_WINDOW_INPUT_FOCUS);
    const Uint32 raw_mouse = focus ? SDL_GetMouseState(nullptr, nullptr) : 0;
    const Uint32 now = SDL_GetTicks();
    const auto down = [&](int input) {
        switch (input) {
        case keymap::kMouseLeft: return (raw_mouse & SDL_BUTTON_LMASK) != 0;
        case keymap::kMouseMiddle: return (raw_mouse & SDL_BUTTON_MMASK) != 0;
        case keymap::kMouseRight: return (raw_mouse & SDL_BUTTON_RMASK) != 0;
        case keymap::kMouseX1: return (raw_mouse & SDL_BUTTON_X1MASK) != 0;
        case keymap::kMouseX2: return (raw_mouse & SDL_BUTTON_X2MASK) != 0;
        case keymap::kWheelUp: return static_cast<Sint32>(g_wheel_up_until - now) > 0;
        case keymap::kWheelDown: return static_cast<Sint32>(g_wheel_down_until - now) > 0;
        default: return input > 0 && input < SDL_NUM_SCANCODES && keys[input] != 0;
        }
    };
    const auto any = [&](int action) {
        for (int input : g_keys.inputs[action])
            if (down(input)) return true;
        return false;
    };
    // the mouse game: what the code below calls the left and the right button are the inputs set for "OK / shoot" and "back / aim"
    // (Left Mouse and Right Mouse unless the player changed them)
    Uint32 mouse = raw_mouse;
    if (g_keys.mouse_stick == 2) {
        mouse &= ~(SDL_BUTTON_LMASK | SDL_BUTTON_RMASK);
        if (any(keymap::MouseOk)) mouse |= SDL_BUTTON_LMASK;
        if (any(keymap::MouseBack)) mouse |= SDL_BUTTON_RMASK;
    }
    for (int i = 0; i < 4; ++i)
        if (any(keymap::DpadUp + i)) pressed |= kDpad[i];
    static const struct {
        int action;
        std::uint16_t mask;
    } kButtons[] = {
        {keymap::Cross, kCross}, {keymap::Circle, kCircle}, {keymap::Square, kSquare}, {keymap::Triangle, kTriangle},
        {keymap::L1, kL1},       {keymap::R1, kR1},         {keymap::L2, kL2},         {keymap::R2, kR2},
        {keymap::L3, kL3},       {keymap::R3, kR3},         {keymap::Start, kStart},   {keymap::Select, kSelect},
    };
    for (const auto &b : kButtons)
        if (any(b.action)) pressed |= b.mask;
    if (any(keymap::Rage)) pressed |= kL3 | kR3;
    // the game's pause menu with the mouse: the left button picks the line under the pointer (mouse_cursor highlights it), as Cross
    if (!(g_keys.mouse_stick == 2 && ps2::lyoko::pad_style() == 1)) ps2::lyoko::holomap_far(false);  // a controller: the map as the game has it
    if (g_keys.mouse_stick == 2 && ps2::lyoko::pad_style() == 1 && !g_menu.is_open()) {
        const std::uint32_t where = ps2::lyoko::place();
        // (a film, wherever it plays, even in a level: the buttons as in the menus, the right one is circle and skips it)
        const bool menus = ps2::film::playing() || ps2::lyoko::pause_menu_open() || !ps2::lyoko::in_level() || where == 1 || where == 4 || where == 6 || where == 7 || where == 8;
        static int icons_for = -1;  // the icons follow: the mouse's buttons in the menus, the keys in a level
        const bool picking = menus || ps2::lyoko::help_open();  // a help box is closed as a menu is answered: the left button
        if (icons_for != static_cast<int>(picking)) icons_for = picking, note_pad_keys(picking);
        if (menus && any(keymap::Start) && ps2::lyoko::pause_menu_open())  // Escape goes back in the menus, as the right button
            pressed = static_cast<std::uint16_t>((pressed & ~kStart) | kCircle);
        if (!(menus && where == 8 && !ps2::lyoko::pause_menu_open())) ps2::lyoko::holomap_far(false);
        if (menus) {  // the game's menus, the school, the factory, Jeremie's computer: the left button picks (Cross), the right one goes back (Circle)
            const double ox = g_pointer_fx, oy = g_pointer_fy;
            const int answer = ps2::lyoko::yes_no_box() >= 0 ? ps2::lyoko::yes_no_box() : ps2::lyoko::evolution_box();
            if (answer < 0) g_yes_no_want = -1;
            if (answer >= 0) {
                // a yes or no box: the answer under the pointer gets picked (the stick, a push at a time), a click on it gives it
                static Uint32 push_at = 0;
                static std::uint8_t push = 0x80;
                if (g_yes_no_want < 0) push = 0x80;
                if (push != 0x80 && now - push_at > 90) push = 0x80, push_at = now;
                else if (push == 0x80 && g_yes_no_want >= 0 && g_yes_no_want != answer && now - push_at > 90)
                    push = g_yes_no_want > answer ? 0xFF : 0x00, push_at = now;
                if (push != 0x80) lx = push;
                if ((mouse & SDL_BUTTON_LMASK) && g_yes_no_want == answer) pressed = static_cast<std::uint16_t>((pressed & ~kSquare) | kCross);
                if (ps2::dbg::debug) {
                    static int told = -9;
                    if (told != answer * 10 + g_yes_no_want) told = answer * 10 + g_yes_no_want, std::fprintf(stderr, "[yes-no] answer %d, under the pointer %d, pressed %04x\n", answer, g_yes_no_want, pressed);
                }
            } else if (ps2::lyoko::options_open() && options_line(ox, oy) >= 0) {
                // the Options: a bar is picked by the pointer alone; the two arrows below change its value (Left, Right); a
                // click elsewhere validates (Cross)
            } else if (ps2::lyoko::options_open() && oy > 0.59 && oy < 0.73 && ox > 0.24 && ox < 0.43) {
                // the arrows beside the value (wherever the picture's width puts them): the stick, as the menu reads it
                if (mouse & SDL_BUTTON_LMASK) lx = 0x00;
            } else if (ps2::lyoko::options_open() && oy > 0.59 && oy < 0.73 && ox > 0.57 && ox < 0.76) {
                if (mouse & SDL_BUTTON_LMASK) lx = 0xFF;
            } else if (where == 6 && !ps2::lyoko::pause_menu_open()) {
                // the Evolutions: the box under the pointer gets picked (the D-pad, a step at a time), a click on the picked one
                // takes it (Cross); a click on a hero's tab turns to that hero (R1, L1); the help at the bottom works too
                static Uint32 step_at = 0;
                static std::uint16_t step = 0;
                const auto box = [](double v, const double (*edges)[2], int n) {
                    for (int i = 0; i < n; ++i)
                        if (v >= edges[i][0] && v <= edges[i][1]) return i;
                    return -1;
                };
                static const double kColumns[4][2] = {{0.464, 0.578}, {0.594, 0.708}, {0.724, 0.839}, {0.854, 0.974}};
                static const double kRows[2][2] = {{0.576, 0.729}, {0.757, 0.910}};
                // the heroes' tabs: the one shown is wider, the others after it move along
                double tabs[4][2];
                {
                    const int shown = ps2::lyoko::evolutions_hero();
                    double x = 0.083;
                    for (int i = 0; i < 4; ++i) {
                        const double w = i == shown ? 0.198 : 0.122;
                        tabs[i][0] = x, tabs[i][1] = x + w, x += w + 0.011;
                    }
                }
                const int column = box(ox, kColumns, 4), row = box(oy, kRows, 2);
                const int tab = oy > 0.188 && oy < 0.375 ? box(ox, tabs, 4) : -1;
                static int want_column = -1, want_row = -1, want_tab = -1;
                const bool click = (mouse & SDL_BUTTON_LMASK) != 0 && !g_menu_left;
                if (column >= 0 && row >= 0) {
                    want_column = column, want_row = row;
                    if (click && column == ps2::lyoko::evolutions_column() && row == ps2::lyoko::evolutions_row()) pressed |= kCross;
                } else if (click && tab >= 0)
                    want_tab = tab;
                else if (click && oy > 0.87 && oy < 0.92 && ox < 0.25)
                    pressed |= kCircle;
                else if (click && oy >= 0.92 && ox < 0.25)
                    pressed |= kL1;
                else if (click && oy >= 0.92 && ox > 0.75)
                    pressed |= kR1;
                else if (click && oy > 0.87 && oy < 0.92 && ox > 0.7)
                    pressed |= kCross;
                // a step at a time: after a change of hero, the next waits for the hero shown to have changed (its tabs slide)
                static int hero_before = -1;
                const bool hero_moved = hero_before < 0 || ps2::lyoko::evolutions_hero() != hero_before || now - step_at > 600;
                if (step && now - step_at > 90) step = 0, step_at = now;
                else if (!step && now - step_at > 90 && hero_moved) {
                    hero_before = -1;
                    const int hero = ps2::lyoko::evolutions_hero(), c = ps2::lyoko::evolutions_column(), r = ps2::lyoko::evolutions_row();
                    if (want_tab >= 0 && want_tab != hero) {  // straight to it, in one step: R1 from the hero before it
                        if ((want_tab - hero + 4) % 4 != 1 && (want_tab - hero + 4) % 4 != 3) ps2::lyoko::evolutions_from(want_tab);
                        step = (want_tab - hero + 4) % 4 == 3 ? kL1 : kR1, hero_before = hero;
                    }
                    else if (want_tab >= 0) want_tab = -1;
                    else if (want_row >= 0 && want_row != r) step = want_row > r ? kDown : kUp;
                    else if (want_column >= 0 && want_column != c) step = want_column > c ? kRight : kLeft;
                    if (step) step_at = now;
                }
                if (!ps2::lyoko::in_level() && where != 6) want_column = want_row = want_tab = -1;
                pressed |= step;
            } else if (where == 8 && !ps2::lyoko::pause_menu_open()) {
                // the Holomap, as on Wii: seen from further (every territory shows); a click on a territory picks it (the stick, a
                // step at a time: the map turns to it), a click on the picked one goes in; at a side of the picture the map keeps
                // turning; the help at the bottom works too (Evolutions, Back)
                // (in 16:9 the map is drawn narrowed around the middle, its backdrop alone widened: GSState::FlushPrim)
                ps2::lyoko::holomap_far(true);
                const double ox = ps2::widescreen_wanted() ? 0.5 + (g_pointer_fx - 0.5) / 0.75 : g_pointer_fx;
                float spots[32][2], world[32][3];
                int chosen = -1;
                const int n = ps2::lyoko::holomap_spots(spots, 32, chosen, world);
                // only the territories the game draws a sphere for (those not open yet are not drawn); where the renderer saw
                // them is on the picture as the game draws it, narrowed in 16:9 (GSState::FlushPrim)
                std::vector<std::pair<float, float>> drawn;
                {
                    std::lock_guard lock(ps2::lyoko::g_spheres_lock);
                    drawn = ps2::lyoko::g_spheres;
                }
                if (ps2::widescreen_wanted())
                    for (auto &d : drawn) d.first = static_cast<float>(0.5 + (d.first - 0.5) / 0.75);
                // each sphere drawn is the territory nearest to it (one not open yet can lie just behind one that is)
                bool shown_list[32] = {};
                for (const auto &[x, y] : drawn) {
                    int nearest = -1;
                    double near_d = 0.07;
                    for (int i = 1; i < n; ++i) {
                        if (spots[i][0] < 0) continue;
                        const double d = std::hypot((x - spots[i][0]) * 4.0 / 3.0, y - spots[i][1]);
                        if (d < near_d) near_d = d, nearest = i;
                    }
                    if (nearest > 0) shown_list[nearest] = true;
                }
                const auto shown = [&](int i) { return shown_list[i]; };
                int under = -1;
                double best = 0.085 * 0.085;
                for (int i = 1; i < n; ++i) {
                    if (spots[i][0] < 0 || !(shown(i) || i == chosen)) continue;  // (the picked one: not lost for a frame its draw was missed)
                    const double dx = (ox - spots[i][0]) * 4.0 / 3.0, dy = oy - spots[i][1], d = dx * dx + dy * dy;
                    if (d < best) best = d, under = i;
                }
                const bool click = (mouse & SDL_BUTTON_LMASK) != 0 && !g_menu_left;
                const bool help = oy > 0.86;
                // the window's sides (not the 4:3 picture's, in 16:9 the map goes on beyond it); the pointer is -1 before it is known
                const double wx = g_pointer_fx, wy = g_pointer_fy;
                const bool left_side = !help && wx >= 0 && wx < 0.04, right_side = !help && wx > 0.96 && wx <= 1;
                const bool in_sheet = ps2::lyoko::holomap_sheet();
                const bool top_side = !help && !in_sheet && wy >= 0 && wy < 0.05, bottom_side = !in_sheet && wy > 0.96 && wy <= 1 && wx > 0.3 && wx < 0.62;  // (between Back and Select)
                ps2::lyoko::holomap_rise(top_side ? 5.0f : bottom_side ? -5.0f : 0.0f);
                // as on Wii the map does not turn to the territory picked; it goes round slowly by itself, faster with the pointer
                // at a side or the stick pushed sideways (the stick and the D-pad's sides no longer step through the territories)
                const bool sheet = ps2::lyoko::holomap_sheet();  // a territory gone into: its levels (the stick and D-pad as the game has them)
                if (sheet) under = -1;
                {
                    std::string name = under > 0 ? ps2::lyoko::holomap_name(under, lang::language()) : std::string();
                    std::lock_guard lock(g_holo_hover_lock);
                    if (ps2::dbg::holomap && name != g_holo_hover) std::fprintf(stderr, "[holomap] under the pointer: territory %d, %s\n", under, name.c_str());
                    g_holo_hover = std::move(name);
                }
                const int sideways = sheet ? 0 : (any(keymap::LeftRight) || (pressed & kRight) ? 1 : 0) - (any(keymap::LeftLeft) || (pressed & kLeft) ? 1 : 0);
                if (!sheet) pressed = static_cast<std::uint16_t>(pressed & ~(kLeft | kRight)), g_holo_eats_stick = true;
                const float rate = (right_side ? 1.4f : left_side ? -1.4f : 0.0f) + 1.4f * static_cast<float>(sideways);
                ps2::lyoko::holomap_spin(rate, under > 0);
                // the territory under the pointer gets picked (the game writes its name at the top, its share done around it); a
                // click on it goes in, as on Wii
                static Uint32 picked_at = 0;
                // (not picked on the way: the game turns its map to the one picked, and nothing must move until a click or the stick)
                static bool g_holo_was_sheet = false;
                struct WasSheet { bool now; ~WasSheet() { g_holo_was_sheet = now; } } was_sheet_after{sheet};
                if (sheet) {
                    // its levels, a row of icons at the bottom left: the one under the pointer gets picked (the D-pad, a step at a
                    // time, so that the game shows its sheet), a click on it goes (Select), as does Select at the bottom right; Back
                    // at the bottom left
                    // a step is a press (90 ms) then a wait for the game to move: a step right that does not move, or that comes
                    // round to the first, says the last level was the one before, and the one that came round is stepped back; so
                    // the pointer beyond the last level presses nothing (no clicks of the game's over and over)
                    static Uint32 step_at = 0;
                    static int step_dir = 0, step_from = -1, most = 8, undo = 0;
                    const int level = ps2::lyoko::holomap_level();
                    if (!g_holo_was_sheet) most = 8, step_from = -1, undo = 0;  // (a sheet just open: its own count)
                    // the level icons are where the game draws them (below its territory's sphere, wherever that is): those
                    // drawn at their size in the band at the bottom, left to right
                    std::vector<double> icons;
                    std::vector<std::array<float, 4>> boxes;
                    {
                        std::lock_guard lock(ps2::lyoko::g_spheres_lock);
                        boxes = ps2::lyoko::g_boxes;
                    }
                    for (auto &b : boxes) {
                        const double x = ps2::widescreen_wanted() ? 0.5 + (b[0] - 0.5) / 0.75 : b[0], y = b[1];
                        const double bw = ps2::widescreen_wanted() ? b[2] / 0.75 : b[2];
                        if (!(bw > 0.06 && b[3] > 0.08f && b[3] < 0.18f) || !(y > 0.66 && y < 0.86)) continue;
                        // one icon (the one picked, drawn on its own), or the row of them all in one draw: as many as fit, an
                        // icon's width (0.085) and a step (0.17) apart
                        const double iw = 0.085, step = 0.17;
                        const int many = bw < 0.14 ? 1 : std::max(1, static_cast<int>(std::lround((bw - iw) / step)) + 1);
                        for (int k = 0; k < many; ++k) {
                            const double cx = many == 1 ? x : x - bw / 2 + iw / 2 + k * (bw - iw) / (many - 1);
                            bool same = false;
                            for (double &i : icons)
                                if (std::fabs(i - cx) < 0.05) same = true;
                            if (!same) icons.push_back(cx);
                        }
                    }
                    std::sort(icons.begin(), icons.end());
                    int over = -1;
                    if (oy > 0.66 && oy < 0.86)
                        for (std::size_t i = 0; i < icons.size(); ++i)
                            if (std::fabs(icons[i] - ox) < 0.06) over = static_cast<int>(i);
                    if (ps2::dbg::holomap) {
                        static std::size_t told = 99;
                        static Uint32 told_at = 0;
                        if (told != icons.size() || now - told_at > 1000) {
                            told = icons.size(), told_at = now;
                            std::fprintf(stderr, "[holomap] sheet: %zu level icons:", icons.size());
                            for (double i : icons) std::fprintf(stderr, " %.2f", i);
                            std::fprintf(stderr, "\n");
                        }
                    }
                    int want = over >= 0 && over < most ? over : -1;
                    if (step_from >= 0 && step_dir == 0) {  // waiting for the step's outcome
                        if (level != step_from) {
                            if (level < step_from && want > step_from) most = step_from + 1, undo = -1;  // came round to the first
                            else if (level < step_from && level == 0 && step_from > 0 && over > step_from) most = step_from + 1, undo = -1;
                            step_from = -1;
                        } else if (now - step_at > 450) {
                            if (want > level) most = level + 1;  // did not move: none further right
                            step_from = -1;
                        }
                    }
                    want = over >= 0 && over < most ? over : -1;
                    if (step_dir && now - step_at > 90) step_dir = 0, step_at = now;
                    else if (!step_dir && step_from < 0 && undo) step_dir = undo, undo = 0, step_at = now;  // (back to the last)
                    else if (!step_dir && step_from < 0 && want >= 0 && want != level && now - step_at > 60)
                        step_dir = want > level ? 1 : -1, step_from = level, step_at = now;
                    if (step_dir && now == step_at && ps2::dbg::holomap) std::fprintf(stderr, "[holomap] step %d at level %d (want %d, most %d)\n", step_dir, level, want, most);
                    if (step_dir) pressed |= step_dir > 0 ? kRight : kLeft;
                    if (click) {
                        if (oy > 0.86 && ox < 0.3) pressed |= kCircle;
                        else if ((oy > 0.86 && ox > 0.6) || (want >= 0 && want == level)) g_holo_go = 0, g_holo_go_at = now;
                    }
                    if (g_holo_go == 0 && now - g_holo_go_at < 200) pressed = static_cast<std::uint16_t>((pressed & ~kSquare) | kCross);
                    else if (g_holo_go >= 0) g_holo_go = -1;  // (the click that came in is spent: not for the map once back on it)
                } else if (click) {
                    if (oy > 0.86 && oy < 0.915 && ox > 0.7) pressed |= kTriangle;
                    else if (oy > 0.915 && ox < 0.3) pressed |= kCircle;
                    else if (under > 1) {  // (the first territory is the factory: it only shows its name, going in there jams the game)
                        g_holo_go = under, g_holo_go_at = now, g_holo_go_wait = under != chosen ? 750 : 0;
                        if (under != chosen) ps2::lyoko::holomap_choose(under), picked_at = now;
                    }
                    if (ps2::dbg::debug) std::fprintf(stderr, "[holomap] click: under %d, picked %d\n", under, chosen);
                }
                // Cross once the game has the territory as picked and its map has turned to it (it goes in only then), held a moment
                if (g_holo_go > 0 && !sheet) {  // (a click on a territory)
                    if (chosen == g_holo_go && now - g_holo_go_at >= g_holo_go_wait) pressed = static_cast<std::uint16_t>((pressed & ~kSquare) | kCross);
                    if (now - g_holo_go_at > g_holo_go_wait + 400) g_holo_go = -1;
                }
                if (ps2::dbg::holomap) {
                    static Uint32 at = 0;
                    if (now - at > 1000) {
                        at = now;
                        std::string list;
                        for (int i = 1; i < n; ++i) list += " " + std::to_string(i) + ":" + std::to_string(static_cast<int>(spots[i][0] * 100)) + "," + std::to_string(static_cast<int>(spots[i][1] * 100));
                        std::string seen;
                        for (const auto &[x, y] : drawn) seen += " " + std::to_string(static_cast<int>(x * 100)) + "," + std::to_string(static_cast<int>(y * 100));
                        std::fprintf(stderr, "[holomap] spots%s | drawn%s\n", list.c_str(), seen.c_str());
                    }
                }
                if (ps2::dbg::debug) {
                    static int told = -9;
                    if (told != under * 100 + chosen) told = under * 100 + chosen, std::fprintf(stderr, "[holomap] %d territories, picked %d, under the pointer %d (%.2f %.2f)\n", n - 1, chosen, under, ox, oy);
                }
            } else if (mouse & SDL_BUTTON_LMASK)
                pressed = static_cast<std::uint16_t>((pressed & ~kSquare) | kCross);
            if (mouse & SDL_BUTTON_RMASK) pressed |= kCircle;
            g_menu_left = (mouse & SDL_BUTTON_LMASK) != 0;
            // the Options: to the bar under the pointer, a step of the stick at a time (the game moves its own highlight and box)
            static Uint32 step_at = 0;
            static std::uint8_t step = 0x80;  // the stick's push while a step lasts, 0x80 between them
            const bool own_menu = !ps2::lyoko::options_open() && ps2::lyoko::place_menu_open();  // the school's save and load page
            if (!ps2::lyoko::options_open() && !own_menu) g_options_want = -1;
            const int sel = own_menu ? ps2::lyoko::place_menu_selection() : ps2::lyoko::options_selection();
            if (step != 0x80 && now - step_at > 90) step = 0x80, step_at = now;
            else if (step == 0x80 && g_options_want >= 0 && g_options_want != sel && now - step_at > 90 && ly == 0x80)
                step = g_options_want > sel ? 0xFF : 0x00, step_at = now;
            if (step != 0x80) ly = step;
        } else {  // a level: the left button shoots or hits (Square), or closes a help box (Cross); the right one aims, see below
            if (mouse & SDL_BUTTON_LMASK) pressed |= ps2::lyoko::help_open() ? kCross : kSquare;
        }
        // a level, right button held, as on Wii: the pointer is free and its sight shown; the game locks (L1 held) only what is under
        // it, a button or an enemy, and the sight is then red; elsewhere it is white and a shot goes straight ahead. Near an edge of the
        // picture the camera turns that way.
        const bool aiming = !menus && ps2::lyoko::in_level() && !ps2::lyoko::in_vehicle() && (mouse & SDL_BUTTON_RMASK) != 0;
        if (aiming != g_free_aim.exchange(aiming)) {
            apply_mouse_mode();
            // the sight starts in the middle of the window each time (the mouse may have turned the camera since)
            if (aiming && g_window) {
                int ww = 0, wh = 0;
                SDL_GetWindowSize(g_window, &ww, &wh);
                SDL_WarpMouseInWindow(g_window, ww / 2, wh / 2);
            }
        }
        if (aiming && g_window) {
            int w = 0, h = 0, ww = 1, wh = 1, mx = 0, my = 0;
            window_pixels(w, h);
            SDL_GetWindowSize(g_window, &ww, &wh);
            SDL_GetMouseState(&mx, &my);
            if (ww > 0 && wh > 0) mx = mx * w / ww, my = my * h / wh;
            g_aim_x = mx, g_aim_y = my;
            const float fx = w > 0 ? static_cast<float>(mx) / w - 0.5f : 0.0f, fy = h > 0 ? static_cast<float>(my) / h - 0.5f : 0.0f;
            const auto push = [](float f, float dead) {
                const float a = std::fabs(f);
                if (a <= dead) return 0x80;
                const float k = std::min(1.0f, 0.3f + 0.7f * (a - dead) / (0.48f - dead));
                return std::clamp(static_cast<int>(0x80 + (f < 0 ? -k : k) * 127), 0, 255);
            };
            // near the left and right edges the camera turns, so the hero, who faces the pointer, can go all the way round; it does
            // not tilt (as on Wii): the pointer low on the picture aims at the ground near the hero, or behind him
            if (rx == 0x80) rx = static_cast<std::uint8_t>(push(fx, 0.36f));
            const double aspect = ps2::widescreen_wanted() ? 16.0 / 9.0 : 4.0 / 3.0;
            double pw = w, ph = w / aspect;
            if (ph > h) ph = h, pw = h * aspect;
            // as on Wii, the hero turns on the spot to face where the pointer is (its side of the game's picture, across its width)
            ps2::lyoko::hero_aim(true, static_cast<float>(std::clamp((mx - w / 2.0) / pw, -0.5, 0.5)), static_cast<float>(aspect));
            // where the pointer is in the game's picture: the game picks its target there, or none
            // as on Wii, while it aims and stands, Odd holds the pose of his shot (the shot button held; held while he runs, it would
            // stop him), and the game lets that pose shoot only when the left button says so. Aelita and Yumi charge while the left
            // button is held (Yumi gathering the targets the pointer goes over) and throw when it is let go, as before.
            const bool walking = any(keymap::LeftRight) || any(keymap::LeftLeft) || any(keymap::LeftDown) || any(keymap::LeftUp);
            const bool left = (mouse & SDL_BUTTON_LMASK) != 0, click = left && !g_aim_left;
            g_aim_left = left;
            if (ps2::lyoko::hero_kind() == 1) {
                // standing, the shot button held keeps the pose; walking, it would stop him: a short press now and then
                // keeps his arm out (the game's pose after a shot), and the game lets it shoot only when the left button says so
                static int beat = 0;
                beat = (beat + 1) % 18;
                if (!walking || beat < 2) pressed |= kSquare;
                ps2::lyoko::aim_fire(left, click);
            }
            ps2::lyoko::aim_point(static_cast<float>((mx - (w - pw) / 2) / pw), static_cast<float>((my - (h - ph) / 2) / ph), left);
            g_aim_on_target = ps2::lyoko::aim_on_target();
            // L1 makes the game lock and walk slowly: held while standing or on a target, let go while running, as on Wii (the hero
            // runs where the keys say and still faces the pointer)
            if (!walking || g_aim_on_target) pressed |= kL1;
        } else
            g_aim_x = g_aim_y = -1, ps2::lyoko::hero_aim(false, 0.0f, 0.0f);
    }
    // two opposite keys together cancel each other
    const int ldx = (any(keymap::LeftRight) ? 1 : 0) - (any(keymap::LeftLeft) ? 1 : 0);
    const int ldy = (any(keymap::LeftDown) ? 1 : 0) - (any(keymap::LeftUp) ? 1 : 0);
    const int rdx = (any(keymap::RightRight) ? 1 : 0) - (any(keymap::RightLeft) ? 1 : 0);
    const int rdy = (any(keymap::RightDown) ? 1 : 0) - (any(keymap::RightUp) ? 1 : 0);
    push_stick(ldx, ldy, lx, ly);
    push_stick(rdx, rdy, rx, ry);
    if (g_holo_eats_stick) lx = 0x80, g_holo_eats_stick = false;  // the Holomap's turn (above), not a step through the territories
    if (ldx || ldy) {
        g_last_dx = ldx;
        g_last_dy = ldy;
    }
    // The roll: God of War's evade is a push of the right stick. While the roll key is held the walk keys push it too (the left
    // stick keeps its push, so Kratos faces the way he rolls); held with no walk key, it rolls the way he was last walking.
    if (any(keymap::Roll)) {
        const bool walking = ldx || ldy;
        push_stick(walking ? ldx : g_last_dx, walking ? ldy : g_last_dy, rx, ry);
    }
    // the school, the factory and Jeremy's computer with the mouse, as on Wii: the mouse moves the game's own pointer (the one the Wii
    // version's remote moves); the game turns its view near the edges, picks what is under the pointer and draws its eye there
    {
        static bool pointing = false;
        const std::uint32_t where = ps2::lyoko::place();
        std::vector<ps2::lyoko::PlaceSpot> spots;
        int game_chosen = -1;
        float game_turn = 0.0f;
        const bool want = g_keys.mouse_stick == 2 && ps2::lyoko::pad_style() == 1 && !g_menu.is_open() && !ps2::lyoko::pause_menu_open() &&
                          g_window && (where == 1 || where == 4 || where == 7) && !ps2::film::playing() && !ps2::film::overlay_playing() &&
                          ps2::lyoko::place_spots(spots, game_chosen, game_turn);  // not over a film (the game would draw its eye on it)
        if (!want) {
            if (pointing) ps2::lyoko::place_pointer(false, 0.5f, 0.5f), pointing = false, apply_mouse_mode();
        } else {
            if (!pointing) pointing = true, apply_mouse_mode();  // the pointer is free in the window here
            int w = 0, h = 0, ww = 1, wh = 1, mx = 0, my = 0;
            window_pixels(w, h);
            SDL_GetWindowSize(g_window, &ww, &wh);
            SDL_GetMouseState(&mx, &my);
            if (ww > 0 && wh > 0) mx = mx * w / ww, my = my * h / wh;
            const double aspect = ps2::widescreen_wanted() ? 16.0 / 9.0 : 4.0 / 3.0;
            double pw = w, ph = w / aspect;
            if (ph > h) ph = h, pw = h * aspect;
            const float fx = static_cast<float>((mx - (w - pw) / 2) / pw), fy = static_cast<float>((my - (h - ph) / 2) / ph);
            ps2::lyoko::place_pointer(true, std::clamp(fx, 0.0f, 1.0f), std::clamp(fy, 0.0f, 1.0f));
            // Jeremy's computer: its pointer does not pick there; the icon under ours gets the frame (a frame is about 0.2 x 0.25)
            float icons[16][2];
            if (const int n = ps2::lyoko::computer_icons(icons, 16); n > 0) {
                int best = -1;
                float best_d = 0.16f * 0.16f;
                for (int i = 0; i < n; ++i) {
                    const float dx = fx - (icons[i][0] + 0.075f), dy = fy - (icons[i][1] + 0.1f), d = dx * dx + dy * dy;
                    if (d < best_d) best_d = d, best = i;
                }
                static float was_x = -1, was_y = -1;
                const bool moved = std::abs(fx - was_x) > 0.004f || std::abs(fy - was_y) > 0.004f;
                was_x = fx, was_y = fy;
                if (best >= 0 && moved && best != ps2::lyoko::computer_choice()) ps2::lyoko::set_computer_choice(best);
            }
            if (ps2::dbg::debug) {
                static Uint32 told = 0;
                if (SDL_GetTicks() - told > 1000) told = SDL_GetTicks(), std::fprintf(stderr, "[pointer] %.2f %.2f (mouse %d %d, relative %d, focus %d)\n", fx, fy, mx, my, SDL_GetRelativeMouseMode() == SDL_TRUE, (SDL_GetWindowFlags(g_window) & SDL_WINDOW_INPUT_FOCUS) != 0);
            }
        }
    }
    if (g_keys.mouse_stick && !g_free_aim.load()) {  // with the free pointer of a level, its place turns the camera, not its moves
        std::uint8_t mx = 0x80, my = 0x80;
        mouse_stick_value(mx, my);
        // in the Navskid, as with the Wii remote: the sight is where the pointer is on the picture (the Navskid follows its sight)
        static bool sea_was = false;
        const bool sea = g_keys.mouse_stick == 2 && ps2::lyoko::pad_style() == 1 && ps2::lyoko::in_sea() && g_window && !g_menu.is_open() && !ps2::lyoko::pause_menu_open();
        if (sea != sea_was) sea_was = sea, apply_mouse_mode();
        if (!sea) ps2::lyoko::sea_sight(false, 0.5f, 0.5f);
        if (sea) {
            int w = 0, h = 0, ww = 1, wh = 1, px = 0, py = 0;
            window_pixels(w, h);
            SDL_GetWindowSize(g_window, &ww, &wh);
            SDL_GetMouseState(&px, &py);
            if (ww > 0 && wh > 0) px = px * w / ww, py = py * h / wh;
            const double aspect = ps2::widescreen_wanted() ? 16.0 / 9.0 : 4.0 / 3.0;
            double pw = w, ph = w / aspect;
            if (ph > h) ph = h, pw = h * aspect;
            const float fx = static_cast<float>((px - (w - pw) / 2) / pw), fy = static_cast<float>((py - (h - ph) / 2) / ph);
            ps2::lyoko::sea_sight(true, std::clamp(fx, 0.0f, 1.0f), std::clamp(fy, 0.0f, 1.0f));
            // and the Navskid is steered toward it: the stick pushed as far as the sight is from the middle of the picture
            const auto steer = [](float f) {
                const float d = f - 0.5f, a = std::fabs(d), dead = 0.04f, full = 0.38f;
                if (a <= dead) return 0x80;
                const float k = std::min(1.0f, (a - dead) / (full - dead));
                return std::clamp(static_cast<int>(std::lround(0x80 + (d < 0 ? -k : k) * 127)), 0, 255);
            };
            // the mouse shaken (to shake off what holds the Navskid, the kraken's arms, done with the stick shaken on a controller):
            // while it moves fast, the stick is pushed all the way the way it moves
            static float last_fx = 0.5f, last_fy = 0.5f;
            const float vx = fx - last_fx, vy = fy - last_fy;
            last_fx = fx, last_fy = fy;
            const bool shaken_x = std::fabs(vx) > 0.012f, shaken_y = std::fabs(vy) > 0.016f;
            if (lx == 0x80) lx = static_cast<std::uint8_t>(shaken_x ? (vx < 0 ? 0x00 : 0xFF) : steer(std::clamp(fx, 0.0f, 1.0f)));
            if (ly == 0x80) ly = static_cast<std::uint8_t>(shaken_y ? (vy < 0 ? 0x00 : 0xFF) : steer(std::clamp(fy, 0.0f, 1.0f)));
        } else if (!(g_keys.mouse_stick == 2 && ps2::lyoko::pad_style() == 1 && ps2::lyoko::place() == 8)) {  // the map: the pointer picks, it turns nothing
            std::uint8_t &sx = g_keys.mouse_stick == 1 ? lx : rx, &sy = g_keys.mouse_stick == 1 ? ly : ry;
            if (sx == 0x80) sx = mx;
            if (sy == 0x80) sy = my;
        }
    }
}

void poll_port(int port) {
    static bool plugged[4] = {};
    SDL_GameController *pad = g_pads[port];
    if (port > 0 && plugged[port] != (pad != nullptr)) {
        plugged[port] = pad != nullptr;
        ps2::set_pad_connected(port, plugged[port]);
    }
    std::uint16_t pressed = 0;
    std::uint8_t l2 = 0xFF, r2 = 0xFF;
    std::uint8_t lx = 0x80, ly = 0x80, rx = 0x80, ry = 0x80;
    if (port == 0) read_keyboard(pressed, lx, ly, rx, ry);
    if (pad) {
        const bool nintendo = nintendo_buttons(pad);
        for (const PadBinding &b : kPadButtons)
            if (b.button != SDL_CONTROLLER_BUTTON_BACK && SDL_GameControllerGetButton(pad, b.button))
                pressed |= nintendo && b.mask == kCross ? kCircle : nintendo && b.mask == kCircle ? kCross : b.mask;
        // Select, then Start opens the quick menu, and the game must get neither. So the game gets this Select late: once it has been
        // held for 300 ms without Start, or as a short press when it is let go without Start. (Start first and then Select would
        // already have reached the game: the way is Select first.) A Select of the keyboard (Tab) is not held back.
        static Uint32 select_since[4] = {}, select_tap_until[4] = {};
        static bool select_combo[4] = {};
        const bool sel = SDL_GameControllerGetButton(pad, SDL_CONTROLLER_BUTTON_BACK), st = SDL_GameControllerGetButton(pad, SDL_CONTROLLER_BUTTON_START);
        const Uint32 now = SDL_GetTicks();
        bool select_to_game = false;
        if (sel) {
            if (!select_since[port]) select_since[port] = now ? now : 1;
            if (st) select_combo[port] = true;
            select_to_game = !select_combo[port] && now - select_since[port] >= 300;
        } else {
            if (select_since[port] && !select_combo[port]) select_tap_until[port] = now + 80;
            select_since[port] = 0;
            select_combo[port] = false;
        }
        if (select_to_game || static_cast<Sint32>(select_tap_until[port] - now) > 0) pressed |= kSelect;
        if (sel && st) pressed &= ~kStart;
        const auto trigger = [&](SDL_GameControllerAxis a, std::uint16_t bit, std::uint8_t &pressure) {
            const int v = SDL_GameControllerGetAxis(pad, a);
            if (v <= 2000 || (pressed & bit)) return;
            pressed |= bit;
            pressure = static_cast<std::uint8_t>(std::max(1, v * 255 / 32767));
        };
        trigger(SDL_CONTROLLER_AXIS_TRIGGERLEFT, kL2, l2);
        trigger(SDL_CONTROLLER_AXIS_TRIGGERRIGHT, kR2, r2);
        stick(pad, SDL_CONTROLLER_AXIS_LEFTX, SDL_CONTROLLER_AXIS_LEFTY, lx, ly);
        stick(pad, SDL_CONTROLLER_AXIS_RIGHTX, SDL_CONTROLLER_AXIS_RIGHTY, rx, ry);
    }
    if (port == 0 && !g_menu.is_open()) {
        // Start (or its key) held for half a second opens the options; a short press is the game's own pause, given when it is let go
        static Uint32 start_since = 0, start_tap_until = 0;
        static bool start_used = false;
        const Uint32 t = SDL_GetTicks();
        if (pressed & kStart) {
            if (!start_since) start_since = t ? t : 1;
            if (!start_used && t - start_since >= 500) {
                start_used = true;
                open_menu("Start held");
            }
            pressed &= static_cast<std::uint16_t>(~kStart);
        } else {
            if (start_since && !start_used) start_tap_until = t + 100;
            start_since = 0;
            start_used = false;
        }
        if (static_cast<Sint32>(start_tap_until - t) > 0) pressed |= kStart;
        // F1 in a level: Start held for a moment opens the game's pause menu, then ours opens in it
        if (const std::uint64_t until = g_pause_first_until.load(); until > 1 && !ps2::lyoko::pause_menu_open() && ps2::frames_run() + 130 < until)
            pressed |= kStart;  // held for the first 20 frames
    }
    // A film is skipped with circle: held 3 s (lyoko::Settings::skip_hold), so that a press by mistake does not. The first press shows
    // "Passer" at the bottom right (film_skip_prompt), with the hold's progress around the button.
    // (in the digital sea the game's own sight is the pointer: its red ring, when it locks, stays drawn)
    if (port == 0) ps2::lyoko::g_hide_lock_marker = g_keys.mouse_stick == 2 && ps2::lyoko::pad_style() == 1 && !ps2::lyoko::in_sea();
    if (port == 0) {  // the game aims while L1 is held, and locks onto the nearest target it can hit
        const bool held = (pressed & kL1) != 0;
        if (held != g_lock_held.exchange(held) && ps2::dbg::debug)
            std::fprintf(stderr, "[cursor] L1 %s, in a level: %s\n", held ? "held" : "let go", ps2::lyoko::in_level() ? "yes" : "no");
    }
    // the game's pause menu: Triangle (its picture at the bottom, pause_hint) opens our settings in the game's look ("Options avancees")
    if (port == 0 && !g_menu.is_open()) {
        static bool was = false;
        const bool now = (pressed & kTriangle) != 0, open = ps2::lyoko::pause_menu_open() || ps2::lyoko::options_open();
        if (now && !was && ps2::dbg::debug) std::fprintf(stderr, "[menu] triangle, pause menu %s\n", open ? "open" : "closed");
        if (open && now && !was) g_open_advanced = true;
        was = now;
        if (open) pressed &= static_cast<std::uint16_t>(~kTriangle);
    }
    // otherwise, as asked: a press of any button shows "Passer" with circle's picture (film_skip_prompt) for 3 s, and circle pressed
    // while it shows skips the film; nothing else reaches the game meanwhile (a press by mistake skips nothing)
    if (port == 0 && !ps2::lyoko::g_settings.skip_hold.load() && ps2::film::playing()) {
        static bool circle_was = true;  // (a circle already down when the film starts does not skip it)
        const Uint32 t = SDL_GetTicks();
        const bool shown = static_cast<Sint32>(g_skip_until.load() - t) > 0, circle = (pressed & kCircle) != 0;
        static Uint32 skip_held = 0;  // circle is given for a moment (the game reads it at its own frames)
        if (shown && circle && !circle_was) skip_held = t + 150;
        const bool skip = static_cast<Sint32>(skip_held - t) > 0;
        const bool moved = lx < 0x40 || lx > 0xC0 || ly < 0x40 || ly > 0xC0 || rx < 0x40 || rx > 0xC0 || ry < 0x40 || ry > 0xC0;
        static Uint32 rest_until = 0;  // after a skip: the next film's prompt waits for a new press
        if ((pressed || moved) && static_cast<Sint32>(rest_until - t) <= 0) g_skip_until = t + 3000;
        circle_was = circle;
        g_skip_progress = 0;
        pressed = skip ? kCircle : 0;
        lx = ly = rx = ry = 0x80;
        if (skip) g_skip_until = 0, rest_until = t + 800;
    } else if (port == 0 && !ps2::film::playing() && !ps2::lyoko::g_settings.skip_hold.load())
        g_skip_until = 0;
    if (port == 0 && ps2::lyoko::g_settings.skip_hold.load() && ps2::film::playing()) {
        static Uint32 since = 0;
        const Uint32 t = SDL_GetTicks();
        if (pressed & kCircle) {
            if (!since) since = t ? t : 1;
            const Uint32 held = t - since;
            g_skip_progress = static_cast<int>(std::min<Uint32>(1000, held / 3));
            if (held < 3000) pressed &= static_cast<std::uint16_t>(~kCircle);
        } else {
            since = 0;
            g_skip_progress = 0;
        }
        if (pressed & kCircle || since) g_skip_until = t + 3000;
    }
    if (g_menu.is_open()) g_block_input[port] = true;
    if (g_block_input[port]) {
        if (!pressed) g_block_input[port] = false;  // all let go: from the next pass on the game gets this port again
        pressed = 0;
        lx = ly = rx = ry = 0x80;
        l2 = r2 = 0xFF;
    } else {
        rumble(port);  // while the game waits its rumble is not sent again, so it stops after 200 ms
    }
    static std::uint64_t last[4] = {~0ull, ~0ull, ~0ull, ~0ull};
    const std::uint64_t state = pressed | (static_cast<std::uint64_t>(rx) << 16) | (static_cast<std::uint64_t>(ry) << 24) | (static_cast<std::uint64_t>(lx) << 32) |
                                (static_cast<std::uint64_t>(ly) << 40) | (static_cast<std::uint64_t>(l2) << 48) | (static_cast<std::uint64_t>(r2) << 56);
    if (state == last[port]) return;
    last[port] = state;
    if (g_pad_log) {
        static const char *const kNames[16] = {"select", "l3", "r3", "start", "up", "right", "down", "left",
                                               "l2", "r2", "l1", "r1", "triangle", "circle", "cross", "square"};
        std::string names;
        for (int i = 0; i < 16; ++i)
            if (pressed & (1u << i)) names += std::string(" ") + kNames[i];
        std::fprintf(stderr, "[pad] frame %llu port %d buttons %04X%s, left stick %u %u, right stick %u %u, l2 %u r2 %u\n",
                     static_cast<unsigned long long>(ps2::frames_run()), port + 1, pressed, names.empty() ? " none" : names.c_str(), lx, ly, rx, ry,
                     pressed & kL2 ? l2 : 0, pressed & kR2 ? r2 : 0);
    }
    ps2::set_pad_pressure(8, l2, port);
    ps2::set_pad_pressure(9, r2, port);
    ps2::set_pad_buttons(pressed, port);
    ps2::set_pad_axis(0, rx, port);
    ps2::set_pad_axis(1, ry, port);
    ps2::set_pad_axis(2, lx, port);
    ps2::set_pad_axis(3, ly, port);
}

// keys.ini with some lines changed (`change` maps the file's text to the new text, e.g. with keymap::with_look), the other lines as they are
void rewrite_keys_file(const std::function<std::string(const std::string &)> &change, const char *what) {
    if (g_keys_path.empty()) return;
    std::string text;
    if (std::FILE *f = ps2::os::open(g_keys_path, "rb")) {
        char buffer[4096];
        std::size_t n;
        while ((n = std::fread(buffer, 1, sizeof buffer, f)) > 0) text.append(buffer, n);
        std::fclose(f);
    } else {
        text = keymap::default_file_text();
    }
    text = change(text);
    if (std::FILE *out = ps2::os::open(g_keys_path, "wb")) {
        std::fwrite(text.data(), 1, text.size(), out);
        std::fclose(out);
        remember_keys_time();
    } else {
        std::fprintf(stderr, "[keys] cannot write %s: the %s is kept until the game closes\n", g_keys_path.c_str(), what);
    }
}

// F2: the next look (step -1: the one before, from the quick menu). The title says which one, and the choice goes into keys.ini (the
// other lines of the file stay as they are).
void cycle_look(int step = 1) {
    if (ps2::gs::backend_on()) {  // PCSX2's renderer has no such looks
        g_notice_text = "Picture look (F2): not with this renderer";
        g_notice_until = SDL_GetTicks() + 4000;
        refresh_title();
        return;
    }
    g_look = (g_look + step + keymap::kLookCount) % keymap::kLookCount;
    g_keys.look = g_look;
    apply_video_options();
    g_notice_text = std::string("Picture look (F2): ") + keymap::look_name(g_look);
    g_notice_until = SDL_GetTicks() + 4000;
    refresh_title();
    std::fprintf(stderr, "[video] picture look %d: %s\n", g_look, keymap::look_name(g_look));
    if (g_look_forced) return;
    rewrite_keys_file([](const std::string &t) { return keymap::with_look(t, g_look); }, "look");
}

// --- the quick menu ---

void toggle_fullscreen() {
    const bool full = SDL_GetWindowFlags(g_window) & SDL_WINDOW_FULLSCREEN;
    SDL_SetWindowFullscreen(g_window, full ? 0 : SDL_WINDOW_FULLSCREEN_DESKTOP);
}

void window_pixels(int &w, int &h) {
    w = h = 0;
    if (g_renderer) SDL_GetRendererOutputSize(g_renderer, &w, &h);
    else SDL_GetWindowSizeInPixels(g_window, &w, &h);
}

// How far the menu's resolution goes: the painter's memory for more than 4x would be too large, PCSX2's renderer takes 8.
int max_scale() {
    const ps2::gs::Backend *b = ps2::gs::backend_on() ? ps2::gs::g_backend.load() : nullptr;
    return b ? static_cast<int>(b->max_scale) : 4;
}

// The resolution of now into keys.ini for the next start.
void keep_scale(int scale) {
    g_keys.scale = scale;
    rewrite_keys_file([scale](const std::string &t) { return keymap::with_scale(t, scale); }, "resolution");
}

void show_panel(const quickmenu::Picture *p);
void menu_show_again();
void menu_paint(bool show_again);

// "Passer" at the bottom right of a film, with the controller's circle button (the pack's picture) and the hold's progress around it.
// Drawn on the overlay layer, when the quick menu and a transition film do not have it.
// Keyboard and mouse (the mouse turns the camera): the Wii version's pointer stays in the middle of the picture, as there. Its pictures
// come from the player's disc (ps2/lyoko_cursor.hpp): the brackets on Lyoko, the eye at the school and the factory.
void mouse_cursor() {
    static int shown = -1, shown_h = 0, shown_turn = -1, shown_x = -1, shown_y = -1;
    static bool was_pointer = false;
    const ps2::gs::Backend *b = ps2::gs::backend();
    if (!b || !g_gpu_present) return;
    const std::uint32_t where = ps2::lyoko::place();
    // the school, the factory, Jeremy's computer: with the keyboard, the eye is always there and goes where the mouse goes
    const bool paused = ps2::lyoko::pause_menu_open();
    const bool pointer_place = (where == 1 || where == 4 || where == 6 || where == 7 || where == 8 || paused) && ps2::lyoko::pad_style() == 1 && g_keys.mouse_stick == 2 &&
                               (!ps2::lyoko::place_pointer_on() || where == 4 || ps2::lyoko::place_menu_open() || ps2::lyoko::options_open());  // the game draws its own eye where its pointer is (place_pointer), not in Jeremy's computer nor in its menus
    if (pointer_place != was_pointer) {
        was_pointer = pointer_place;
        apply_mouse_mode();
        if (!g_menu.is_open()) SDL_ShowCursor(SDL_DISABLE);
    }
    if (pointer_place && !g_overlay_on && !ps2::film::overlay_playing() && !ps2::film::playing()) {
        const ps2::lyoko::cursor::Sprite &eye = ps2::lyoko::cursor::get(ps2::lyoko::cursor::kEye);
        int w = 0, h = 0, ww = 0, wh = 0, mx = 0, my = 0;
        window_pixels(w, h);
        SDL_GetWindowSize(g_window, &ww, &wh);
        SDL_GetMouseState(&mx, &my);
        if (ww > 0 && wh > 0) mx = mx * w / ww, my = my * h / wh;  // window points to drawn pixels (a Retina screen has two per point)
        // the game's pause menu: the line under the pointer is the highlighted one (its five bars, measured on the game's picture)
        {  // where the pointer is on the game's picture, for the clicks (read_keyboard)
            const double aspect = ps2::widescreen_wanted() ? 16.0 / 9.0 : 4.0 / 3.0;
            double pw = w, ph = w / aspect;
            if (ph > h) ph = h, pw = h * aspect;
            g_pointer_fx = (mx - (w - pw) / 2) / pw, g_pointer_fy = (my - (h - ph) / 2) / ph;
        }
        if (paused && (mx != shown_x || my != shown_y)) {
            const double fx = g_pointer_fx, fy = g_pointer_fy;
            const int line = static_cast<int>(std::floor((fy - 0.288) / 0.108));
            if (ps2::lyoko::options_open()) {  // its Options: four bars higher up
                const int option = options_line(fx, fy);
                if (option >= 0) g_options_want = option;  // read_keyboard goes there, a line at a time, as the stick does
            } else if (ps2::lyoko::yes_no_box() >= 0) {  // a yes or no box: read_keyboard goes to the one under the pointer
                // the save's questions have their answers higher up than the pause menu's (to quit: below its question)
                const bool low = ps2::lyoko::pause_menu_open() && ps2::lyoko::in_level();
                g_yes_no_want = (low ? fy > 0.54 && fy < 0.64 : fy > 0.36 && fy < 0.52) ? (fx < 0.5 ? 0 : 1) : -1;
            } else if (fx > 0.22 && fx < 0.78 && line >= 0 && line < 5 && line != ps2::lyoko::pause_selection())
                ps2::lyoko::set_pause_selection(line);
        }
        if (!paused && (ps2::lyoko::place_menu_open() || ps2::lyoko::options_open()) && (mx != shown_x || my != shown_y)) {  // the school's own menus, as the pause's
            const double fx = g_pointer_fx, fy = g_pointer_fy;
            if (ps2::lyoko::options_open()) {
                const int option = options_line(fx, fy);
                if (option >= 0) g_options_want = option;
            } else if (fx > 0.24 && fx < 0.77 && fy > 0.40 && fy < 0.56)  // save and load: its two bars
                g_options_want = fy < 0.477 ? 0 : 1;
        }
        if (!paused && ps2::lyoko::evolution_box() >= 0) {  // the Evolutions' question: its two answers side by side under it
            const double fx = g_pointer_fx, fy = g_pointer_fy;
            g_yes_no_want = fy > 0.58 && fy < 0.69 && fx > 0.23 && fx < 0.77 ? (fx < 0.5 ? 0 : 1) : -1;
            if (ps2::dbg::debug) {
                static int told = -9;
                if (told != g_yes_no_want) told = g_yes_no_want, std::fprintf(stderr, "[yes-no] evolutions: pointer %.2f %.2f -> %d\n", fx, fy, g_yes_no_want);
            }
        }
        if (paused) {  // the pause menu's layer has the hint at the bottom too: pause_hint draws the eye with it
            g_pause_mouse_x = mx;
            g_pause_mouse_y = my;
            shown = -1;
            return;
        }
        std::string hover;
        if (where == 8 && !ps2::lyoko::holomap_sheet()) {
            std::lock_guard lock(g_holo_hover_lock);
            hover = g_holo_hover;
        }
        static std::string shown_hover;
        if (eye.rgba.empty() || (shown == ps2::lyoko::cursor::kEye && shown_x == mx && shown_y == my && shown_h == h && shown_hover == hover)) return;
        const int th = std::max(16, h * 9 / 100), tw = std::max(1, eye.width * th / eye.height);
        // on the Holomap, as on Wii: the name of the territory under the pointer, above the eye. The picture (the name drawn, the
        // eye scaled) is made again only when the name or the window's size changes; a move of the mouse only moves it
        static std::vector<std::uint32_t> out;
        static int bw = 0, bh = 0, lh = 0, gap = 0, made_h = -1;
        if (made_h != h || shown_hover != hover || out.empty()) {
            quickmenu::Picture label;
            if (!hover.empty()) quickmenu::draw_label(hover, std::max(1, h / 360), label);
            const int lw = label.width;
            lh = label.height, gap = lh ? th / 8 : 0;
            bw = std::max(tw, lw), bh = th + lh + gap;
            out.assign(static_cast<std::size_t>(bw) * bh, 0u);
            for (int y = 0; y < lh; ++y)
                for (int x = 0; x < lw; ++x) out[static_cast<std::size_t>(y) * bw + (bw - lw) / 2 + x] = label.rgba[static_cast<std::size_t>(y) * lw + x];
            for (int y = 0; y < th; ++y)
                for (int x = 0; x < tw; ++x)
                    out[static_cast<std::size_t>(lh + gap + y) * bw + (bw - tw) / 2 + x] = eye.rgba[static_cast<std::size_t>(y * eye.height / th) * eye.width + x * eye.width / tw];
            made_h = h;
        }
        shown_hover = hover;
        // the eye's middle on the pointer's tip, kept inside the window (the name above it, inside too)
        const int ox = std::clamp(mx - bw / 2, 0, std::max(0, w - bw)), oy = std::clamp(my - th / 2 - lh - gap, 0, std::max(0, h - bh));
        b->overlay(out.data(), static_cast<unsigned>(bw), static_cast<unsigned>(bh), static_cast<unsigned>(ox), static_cast<unsigned>(oy));
        if (ps2::dbg::debug) std::fprintf(stderr, "[cursor] eye at %d,%d (mouse %d,%d)\n", ox, oy, mx, my);
        shown = ps2::lyoko::cursor::kEye;
        shown_x = mx;
        shown_y = my;
        shown_h = h;
        return;
    }
    const bool want = g_keys.mouse_stick == 2 && ps2::lyoko::pad_style() == 1 && !g_overlay_on && !ps2::film::overlay_playing() &&
                      !ps2::film::playing() && static_cast<Sint32>(g_skip_until.load() - SDL_GetTicks()) <= 0 && where != 16 && where != 12 && where != 0 &&
                      !ps2::lyoko::pause_menu_open() && g_free_aim.load();  // while the right button is held, as on Wii
    using ps2::lyoko::cursor::Sprite;
    const bool school = where == 1 || where == 4 || where == 6 || where == 7 || where == 8, locked = !school && g_aim_on_target.load();  // red only on the locked target
    const int which = school ? ps2::lyoko::cursor::kEye : locked ? ps2::lyoko::cursor::kAimLocked : ps2::lyoko::cursor::kAim;
    // the red one turns, as on Wii: a full turn a second, in 24 steps; only its brackets, no point on the target (the game marks
    // those Yumi gathers itself)
    const int turn = locked ? static_cast<int>(SDL_GetTicks() % 1000 * 24 / 1000) : 0;
    int w = 0, h = 0;
    window_pixels(w, h);
    if (!want) {
        // taken away as soon as no other picture uses the overlay (a film of the disc played by the game does not: the eye left
        // over its scenes stayed there); while one of ours does, it has replaced the cursor already
        if (shown >= 0 && !g_overlay_on && !ps2::film::overlay_playing()) b->overlay(nullptr, 0, 0, 0, 0), shown = -1;
        else if (ps2::film::overlay_playing()) shown = -1;
        return;
    }
    const int ax = g_aim_x.load(), ay = g_aim_y.load();
    if (shown == which && shown_h == h && shown_turn == turn && shown_x == ax && shown_y == ay) return;
    if (shown != which && ps2::dbg::debug) std::fprintf(stderr, "[cursor] now %d (place %u) at %d,%d of %dx%d\n", which, where, ax, ay, w, h);
    const Sprite &s = ps2::lyoko::cursor::get(static_cast<ps2::lyoko::cursor::Which>(which));
    if (s.rgba.empty()) return;
    // about the Wii's size: 7 hundredths of the picture's height for the brackets, a bit more for the eye; a square to turn in
    const int th = std::max(16, h * (school ? 9 : 7) / 100), tw = std::max(1, s.width * th / s.height), side = locked ? std::max(tw, th) * 3 / 2 : 0;
    const int ow = locked ? side : tw, oh = locked ? side : th;
    std::vector<std::uint32_t> out(static_cast<std::size_t>(ow) * oh, 0);
    const double a = turn * 2 * 3.14159265358979 / 24, ca = std::cos(a), sa = std::sin(a);
    for (int y = 0; y < oh; ++y)
        for (int x = 0; x < ow; ++x) {
            // back from the output to the sprite, turned around the middle
            const double dx = x - ow / 2.0 + 0.5, dy = y - oh / 2.0 + 0.5;
            const double rx = locked ? ca * dx + sa * dy : dx, ry = locked ? -sa * dx + ca * dy : dy;
            const int sx = static_cast<int>((rx + tw / 2.0) * s.width / tw), sy = static_cast<int>((ry + th / 2.0) * s.height / th);
            if (sx >= 0 && sy >= 0 && sx < s.width && sy < s.height) out[static_cast<std::size_t>(y) * ow + x] = s.rgba[static_cast<std::size_t>(sy) * s.width + sx];
        }
    // a little above the middle, where the game's aim points (the hero stands in the lower half)
    // with the mouse the sight is where the pointer is
    const int cx = ax >= 0 ? ax : w / 2, cy = ay >= 0 ? ay : school ? h / 2 : h * 44 / 100;
    b->overlay(out.data(), static_cast<unsigned>(ow), static_cast<unsigned>(oh), static_cast<unsigned>(std::clamp(cx - ow / 2, 0, std::max(0, w - ow))),
               static_cast<unsigned>(std::clamp(cy - oh / 2, 0, std::max(0, h - oh))));
    shown = which;
    shown_x = ax;
    shown_y = ay;
    shown_h = h;
    shown_turn = turn;
}

quickmenu::GameSkin game_skin();

// In the game's pause menu, at the bottom between its Back and Select: Triangle (the controller's picture) and "Options avancees" in the
// game's letters. Triangle opens our settings in the game's look.
void pause_hint() {
    static bool showing = false;
    static int shown_style = -1, shown_h = 0;
    const ps2::gs::Backend *b = ps2::gs::backend();
    if (!b || !g_gpu_present) return;
    const bool want = (ps2::lyoko::pause_menu_open() || ps2::lyoko::options_open()) && !g_overlay_on && !ps2::film::overlay_playing() && !ps2::film::playing();
    int w = 0, h = 0;
    window_pixels(w, h);
    if (!want) {
        if (showing && !g_overlay_on && !ps2::film::overlay_playing() && !ps2::film::playing()) b->overlay(nullptr, 0, 0, 0, 0);
        showing = false;
        return;
    }
    const int style = ps2::lyoko::pad_style();
    const bool eye = style == 1 && g_keys.mouse_stick == 2;  // the keyboard and the mouse: the eye goes where the pointer is
    static int shown_x = -1, shown_y = -1;
    const int mx = g_pause_mouse_x.load(), my = g_pause_mouse_y.load();
    if (showing && style == shown_style && h == shown_h && (!eye || (mx == shown_x && my == shown_y))) return;
    const quickmenu::GameSkin skin = game_skin();
    if (!skin.letters) return;  // the game has not drawn its letters yet
    const std::string text = lang::tr("OPTIONS AVANCEES");
    const bool thin_ok = skin.thin != nullptr;
    const int th = thin_ok ? std::max(8, h * 27 / 1000) : std::max(8, h * 2 / 100), icon = thin_ok ? th * 13 / 10 : th * 17 / 10;
    std::vector<std::uint32_t> pic = ps2::pad_icons::picture(style, 3, icon);
    quickmenu::Picture p;
    p.width = icon + th / 2 + (thin_ok ? quickmenu::thin_text_width(skin, text, th) : quickmenu::game_text_width(skin, text, th)) + 4;
    p.height = icon;
    p.rgba.assign(static_cast<std::size_t>(p.width) * p.height, 0);
    for (int y = 0; y < icon && !pic.empty(); ++y)
        for (int x = 0; x < icon; ++x) p.rgba[static_cast<std::size_t>(y) * p.width + x] = pic[static_cast<std::size_t>(y) * icon + x];
    if (!thin_ok || !quickmenu::draw_thin_text(skin, text, th, 0xFFFFFFFFu, p, icon + th / 3, (icon - th) / 2))
        quickmenu::draw_game_text(skin, text, th, 0xFFFFFFFFu, p, icon + th / 2, (icon - th) / 2);
    // the game's own Back and Select sit at the picture's bottom corners: ours goes in the middle, on their line
    const int hx = std::max(0, (w - p.width) / 2), hy = std::max(0, h - h * 55 / 1000 - p.height / 2);
    const ps2::lyoko::cursor::Sprite &look = ps2::lyoko::cursor::get(ps2::lyoko::cursor::kEye);
    if (eye && mx >= 0 && !look.rgba.empty()) {  // the whole window: the hint and the eye in one layer
        quickmenu::Picture all;
        all.width = w;
        all.height = h;
        all.rgba.assign(static_cast<std::size_t>(w) * h, 0);
        for (int y = 0; y < p.height && hy + y < h; ++y)
            for (int x = 0; x < p.width && hx + x < w; ++x) all.rgba[static_cast<std::size_t>(hy + y) * w + hx + x] = p.rgba[static_cast<std::size_t>(y) * p.width + x];
        const int th = std::max(16, h * 9 / 100), tw = std::max(1, look.width * th / look.height);
        const int ox = std::clamp(mx - tw / 2, 0, std::max(0, w - tw)), oy = std::clamp(my - th / 2, 0, std::max(0, h - th));
        for (int y = 0; y < th; ++y)
            for (int x = 0; x < tw; ++x) {
                const std::uint32_t c = look.rgba[static_cast<std::size_t>(y * look.height / th) * look.width + x * look.width / tw];
                if (c >> 24) all.rgba[static_cast<std::size_t>(oy + y) * w + ox + x] = c;
            }
        b->overlay(all.rgba.data(), static_cast<unsigned>(w), static_cast<unsigned>(h), 0, 0);
    } else
        b->overlay(p.rgba.data(), static_cast<unsigned>(p.width), static_cast<unsigned>(p.height), static_cast<unsigned>(hx), static_cast<unsigned>(hy));
    shown_x = mx;
    shown_y = my;
    showing = true;
    shown_style = style;
    shown_h = h;
}

void film_skip_prompt() {
    static bool showing = false;
    static int shown_progress = -1, shown_style = -1;
    const ps2::gs::Backend *b = ps2::gs::backend();
    const bool want = b && g_gpu_present && !g_overlay_on && !ps2::film::overlay_playing() && ps2::film::playing() &&
                      static_cast<Sint32>(g_skip_until.load() - SDL_GetTicks()) > 0;
    if (!want) {
        if (showing && ps2::dbg::debug) std::fprintf(stderr, "[loading] the game draws again: uncovered (place %u)\n", ps2::lyoko::place());
        if (showing && b && !g_overlay_on && !ps2::film::overlay_playing()) b->overlay(nullptr, 0, 0, 0, 0);
        showing = false;
        shown_progress = -1;
        return;
    }
    // holding: how far the hold has gone; a press: the time left before "Passer" goes (the arc shrinks over the 3 seconds)
    const bool hold = ps2::lyoko::g_settings.skip_hold.load();
    const Sint32 left = static_cast<Sint32>(g_skip_until.load() - SDL_GetTicks());
    const int progress = hold ? g_skip_progress.load() / 20 * 20 : std::clamp(left / 3, 0, 1000) / 25 * 25, style = ps2::lyoko::pad_style();
    if (showing && progress == shown_progress && style == shown_style) return;
    int w = 0, h = 0;
    window_pixels(w, h);
    const int size = std::max(20, h / 21);  // (inside its ring, which keeps about the size it had)
    std::vector<std::uint32_t> icon = ps2::pad_icons::picture(style, 1, size);
    std::string ok, back;
    pad_words(ok, back);
    quickmenu::Picture p;
    quickmenu::draw_prompt(lang::tr("PASSER"), icon, size, back, progress / 1000.0, std::max(1, h / 300), p);
    b->overlay(p.rgba.data(), p.width, p.height, static_cast<unsigned>(std::max(0, w - p.width - size / 2)), static_cast<unsigned>(std::max(0, h - p.height - size / 2)));
    showing = true;
    shown_progress = progress;
    shown_style = style;
}

// Code Lyoko: the transition film the player shows over the loading (film.cpp), on top of the game's picture, under the quick menu.
void film_over_loading() {
    static bool showing = false;
    const ps2::gs::Backend *b = ps2::gs::backend();
    ps2::film::overlay_window(b && g_gpu_present);
    if (!b || !g_gpu_present || !ps2::film::overlay_playing()) {
        if (showing && b) b->overlay(nullptr, 0, 0, 0, 0);
        if (showing && g_overlay_on) menu_paint(true);
        showing = false;
        return;
    }
    if (g_overlay_on) return;  // the quick menu is up: it has the layer, the film goes on beneath
    int w = 0, h = 0;
    window_pixels(w, h);
    const std::uint32_t *rgba = nullptr;
    unsigned fw = 0, fh = 0;
    bool changed = false;
    if (!ps2::film::overlay_frame(static_cast<unsigned>(w), static_cast<unsigned>(h), rgba, fw, fh, changed)) {
        if (showing) b->overlay(nullptr, 0, 0, 0, 0);
        if (showing && ps2::film::overlay_holding()) b->present_again();
        showing = false;
        return;
    }
    if (changed || !showing) {
        b->overlay(rgba, fw, fh, (static_cast<unsigned>(w) - fw) / 2, (static_cast<unsigned>(h) - fh) / 2);
        showing = true;
        if (ps2::film::overlay_holding()) b->present_again();  // the game sends no picture while it waits for the film
    }
}

// Code Lyoko: the next level's loading picture, as on Wii, where the game loads with none behind its kankrelat (lyoko::loading_still):
// DATA/LOADING/<name>.BKG from the disc (a TGA, 512 x 384), over the game's picture but for the kankrelat's blue box at the bottom
// right, which the picture's own blue band goes on into.
void loading_still_over() {
    static bool showing = false;
    static std::string shown_name;
    static int shown_w = 0, shown_h = 0;
    static std::vector<std::uint32_t> rgba;
    static int ow = 0, oh = 0, ox = 0, oy = 0;
    const ps2::gs::Backend *b = ps2::gs::backend();
    std::string name;
    const bool want = b && g_gpu_present && !g_overlay_on && !ps2::film::overlay_playing() && ps2::film::ms_since_picture() > 150 && ps2::lyoko::loading_still(name);  // (a film ended: no half second's wait; while one plays its pictures come every 40 to 70 ms)
    if (!want) {
        if (showing && ps2::dbg::debug) std::fprintf(stderr, "[loading] the game draws again: uncovered (place %u)\n", ps2::lyoko::place());
        if (showing && b && !g_overlay_on && !ps2::film::overlay_playing()) b->overlay(nullptr, 0, 0, 0, 0);
        showing = false;
        return;
    }
    int w = 0, h = 0;
    window_pixels(w, h);
    if (showing && name == shown_name && w == shown_w && h == shown_h) return;
    if (ps2::dbg::debug && !showing) std::fprintf(stderr, "[loading] the picture frozen: covered (%s, place %u)\n", name.empty() ? "black" : name.c_str(), ps2::lyoko::place());
    if (name == "*film") {  // the film's last picture, the player's copy (larger than the disc's), over the picture's place
        std::vector<std::uint32_t> film;
        unsigned fw = 0, fh = 0;
        if (ps2::film::last_picture(film, fw, fh) && fw && fh) {
            const double aspect = ps2::widescreen_wanted() ? 16.0 / 9.0 : 4.0 / 3.0;
            double pw = w, ph = w / aspect;
            if (ph > h) ph = h, pw = h * aspect;
            ow = std::max(1, static_cast<int>(pw)), oh = std::max(1, static_cast<int>(ph)), ox = (w - ow) / 2, oy = (h - oh) / 2;
            rgba.assign(static_cast<std::size_t>(ow) * oh, 0);
            for (int y = 0; y < oh; ++y) {
                const double fy = (y + 0.5) / oh;
                const std::size_t row = static_cast<std::size_t>(std::min<unsigned>(fh - 1, static_cast<unsigned>(fy * fh))) * fw;
                for (int x = 0; x < ow; ++x) {
                    const double fx = (x + 0.5) / ow;
                    if (fx > 0.823 && fy > 0.854 && fy < 0.973) continue;  // the kankrelat's box, the game's own
                    rgba[static_cast<std::size_t>(y) * ow + x] = film[row + std::min<unsigned>(fw - 1, static_cast<unsigned>(fx * fw))];
                }
            }
            shown_name = name, shown_w = w, shown_h = h;
            b->overlay(rgba.data(), static_cast<unsigned>(ow), static_cast<unsigned>(oh), static_cast<unsigned>(ox), static_cast<unsigned>(oy));
            showing = true;
            return;
        }
        name.clear();
    }
    if (name.empty()) {  // between films, nothing loading: black, not the game's last picture frozen
        shown_name = name, shown_w = w, shown_h = h;
        ow = std::max(1, w), oh = std::max(1, h), ox = oy = 0;
        rgba.assign(static_cast<std::size_t>(ow) * oh, 0xFF000000u);
        {  // the kankrelat's box stays seen (the game's own), as on the pictures
            const double aspect = ps2::widescreen_wanted() ? 16.0 / 9.0 : 4.0 / 3.0;
            double pw = w, ph = w / aspect;
            if (ph > h) ph = h, pw = h * aspect;
            const int px = static_cast<int>((w - pw) / 2), py = static_cast<int>((h - ph) / 2);
            for (int y = static_cast<int>(py + 0.854 * ph); y < static_cast<int>(py + 0.973 * ph) && y < oh; ++y)
                for (int x = static_cast<int>(px + 0.823 * pw); x < static_cast<int>(px + pw) && x < ow; ++x) rgba[static_cast<std::size_t>(y) * ow + x] = 0;
        }
        b->overlay(rgba.data(), static_cast<unsigned>(ow), static_cast<unsigned>(oh), 0u, 0u);
        showing = true;
        return;
    }
    if (name != shown_name || w != shown_w || h != shown_h) {
        shown_name = name, shown_w = w, shown_h = h;
        rgba.clear();
        std::vector<std::uint8_t> d;
        if (const auto e = ps2::disc::find("DATA/LOADING/" + name + ".BKG")) {
            d.resize((static_cast<std::size_t>(e->size) + ps2::disc::kSector - 1) / ps2::disc::kSector * ps2::disc::kSector);
            if (!ps2::disc::read(e->sector, static_cast<std::uint32_t>(d.size() / ps2::disc::kSector), d.data())) d.clear();
            if (!d.empty()) d.resize(e->size);
        }
        // the texture pack's larger one when it has it, else the disc's
        const ps2::lyoko::cursor::Sprite big = ps2::lyoko::cursor::pack_backdrop("LOADING_" + name);
        if (!big.rgba.empty()) {
            const double aspect = ps2::widescreen_wanted() ? 16.0 / 9.0 : 4.0 / 3.0;
            double pw = w, ph = w / aspect;
            if (ph > h) ph = h, pw = h * aspect;
            ow = std::max(1, static_cast<int>(pw)), oh = std::max(1, static_cast<int>(ph)), ox = (w - ow) / 2, oy = (h - oh) / 2;
            rgba.assign(static_cast<std::size_t>(ow) * oh, 0);
            const int bw = big.width, bh = big.height;
            for (int y = 0; y < oh; ++y) {
                const double fy = (y + 0.5) / oh, sy = std::clamp(fy * bh - 0.5, 0.0, bh - 1.0);
                const int y0 = static_cast<int>(sy), y1 = std::min(bh - 1, y0 + 1);
                const double ty = sy - y0;
                for (int x = 0; x < ow; ++x) {
                    const double fx = (x + 0.5) / ow;
                    if (fx > 0.823 && fy > 0.854 && fy < 0.973) continue;  // the kankrelat's box: the game's own, seen through
                    const double sx = std::clamp(fx * bw - 0.5, 0.0, bw - 1.0);
                    const int x0 = static_cast<int>(sx), x1 = std::min(bw - 1, x0 + 1);
                    const double tx = sx - x0;
                    std::uint32_t v = 0xFF000000u;
                    for (int c = 0; c < 3; ++c) {
                        const auto at = [&](int xx, int yy) { return static_cast<double>(big.rgba[static_cast<std::size_t>(yy) * bw + xx] >> (8 * c) & 0xFF); };
                        const double t = (at(x0, y0) * (1 - tx) + at(x1, y0) * tx) * (1 - ty) + (at(x0, y1) * (1 - tx) + at(x1, y1) * tx) * ty;
                        v |= static_cast<std::uint32_t>(std::lround(t)) << (8 * c);
                    }
                    rgba[static_cast<std::size_t>(y) * ow + x] = v;
                }
            }
            d.clear();
        }
        const unsigned tw = d.size() >= 18 ? (d[12] | d[13] << 8) : 0, th = d.size() >= 18 ? (d[14] | d[15] << 8) : 0;
        const std::size_t at = d.size() >= 18 ? 18u + d[0] : 0;
        if (tw && th && d[2] == 2 && d[16] == 24 && d.size() >= at + std::size_t{tw} * th * 3) {
            // the picture's place in the window: the game's picture (4:3, or 16:9 widened), the BKG stretched over it as the game does
            const double aspect = ps2::widescreen_wanted() ? 16.0 / 9.0 : 4.0 / 3.0;
            double pw = w, ph = w / aspect;
            if (ph > h) ph = h, pw = h * aspect;
            ow = std::max(1, static_cast<int>(pw)), oh = std::max(1, static_cast<int>(ph)), ox = (w - ow) / 2, oy = (h - oh) / 2;
            rgba.assign(static_cast<std::size_t>(ow) * oh, 0);
            const bool top_first = d[17] & 0x20;
            for (int y = 0; y < oh; ++y) {
                const double fy = (y + 0.5) / oh;
                const unsigned sy = std::min<unsigned>(th - 1, static_cast<unsigned>(fy * th));
                const std::uint8_t *row = &d[at + std::size_t{top_first ? sy : th - 1 - sy} * tw * 3];
                for (int x = 0; x < ow; ++x) {
                    const double fx = (x + 0.5) / ow;
                    if (fx > 0.823 && fy > 0.854 && fy < 0.973) continue;  // the kankrelat's box: the game's own, seen through
                    const std::uint8_t *px = row + 3 * std::min<unsigned>(tw - 1, static_cast<unsigned>(fx * tw));
                    rgba[static_cast<std::size_t>(y) * ow + x] = 0xFF000000u | static_cast<std::uint32_t>(px[0]) << 16 | static_cast<std::uint32_t>(px[1]) << 8 | px[2];
                }
            }
        }
        std::fprintf(stderr, "[loading] the picture %s behind the kankrelat%s\n", name.c_str(), rgba.empty() ? ": not found on the disc" : "");
    }
    if (rgba.empty()) return;
    b->overlay(rgba.data(), static_cast<unsigned>(ow), static_cast<unsigned>(oh), static_cast<unsigned>(ox), static_cast<unsigned>(oy));
    showing = true;
}

// The panel to the one who draws the window, nullptr: none.
void show_panel(const quickmenu::Picture *p) {
    const std::uint32_t *rgba = p ? p->rgba.data() : nullptr;
    const std::uint32_t w = p ? static_cast<std::uint32_t>(p->width) : 0, h = p ? static_cast<std::uint32_t>(p->height) : 0;
    const std::uint32_t x = p ? static_cast<std::uint32_t>(p->x) : 0, y = p ? static_cast<std::uint32_t>(p->y) : 0;
    if (const ps2::gs::Backend *b = ps2::gs::backend()) {
        b->overlay(rgba, w, h, x, y);
        return;
    }
#ifdef PS2_GPU
    ps2::gs::gpu::set_overlay(rgba, w, h, x, y);
#endif
}

// Makes the panel (the menu, or the note after it) for the window's size and hands it to the one who draws (or takes it away).
// the game's own look for our settings (quickmenu::GameSkin): its frame and bar from the player's disc, its letters from the chip's
// memory once the game has drawn its pause menu, the controller's OK and Back pictures from the button pack
quickmenu::GameSkin game_skin() {
    quickmenu::GameSkin skin;
    static std::vector<std::uint32_t> letters;
    {
        std::lock_guard lock(ps2::lyoko::g_letters_lock);
        if (letters.empty() && ps2::lyoko::g_letters_size == 256) letters = ps2::lyoko::g_letters;
    }
    if (letters.empty()) return skin;
    skin.letters = &letters;
    skin.letters_size = 256;
    static std::vector<std::uint32_t> thin;
    {
        std::lock_guard lock(ps2::lyoko::g_letters_lock);
        if (thin.empty() && ps2::lyoko::g_thin_letters_size == 256) thin = ps2::lyoko::g_thin_letters;
    }
    if (!thin.empty()) skin.thin = &thin;
    static std::vector<std::uint32_t> bar;
    {
        std::lock_guard lock(ps2::lyoko::g_letters_lock);
        if (bar.empty() && ps2::lyoko::g_bar_letters_size == 256) bar = ps2::lyoko::g_bar_letters;
    }
    if (!bar.empty()) skin.bar_letters = &bar;
    const auto image = [](ps2::lyoko::cursor::Which which) {
        const ps2::lyoko::cursor::Sprite &s = ps2::lyoko::cursor::get(which);
        quickmenu::Image img;
        img.width = s.width;
        img.height = s.height;
        img.rgba = s.rgba;
        return img;
    };
    skin.frame = image(ps2::lyoko::cursor::kMenuFrame);
    skin.bar = image(ps2::lyoko::cursor::kMenuBar);
    const int style = ps2::lyoko::pad_style();
    for (int role = 0; role < 2; ++role) {
        quickmenu::Image &img = role == 0 ? skin.ok : skin.back;
        img.rgba = ps2::pad_icons::picture(style, role, 64);
        img.width = img.height = img.rgba.empty() ? 0 : 64;
    }
    return skin;
}

// the graphics the PCSX2 renderer draws with, for the menu's line (the launcher's choice on Windows, PS2_GS_API)
const char *renderer_name() {
#if defined(__APPLE__)
    return "PCSX2, Metal";
#elif defined(_WIN32)
    const char *api = std::getenv("PS2_GS_API");
    const std::string a = api ? api : "";
    return a == "d3d11" ? "PCSX2, Direct3D 11" : a == "vulkan" ? "PCSX2, Vulkan" : "PCSX2, Direct3D 12";
#else
    return "PCSX2, Vulkan";
#endif
}

void menu_paint(bool show_again = true) {
    if (show_again) g_menu_redraw = true;
    g_overlay_on = g_menu.is_open() || !g_note_text.empty();
    if (!g_overlay_on) {
        if (g_gpu_present) show_panel(nullptr);
        return;
    }
    int w = 0, h = 0;
    window_pixels(w, h);
    if (g_menu.is_open()) {
        g_scale_now = g_scale_next = static_cast<int>(ps2::video_scale());
        quickmenu::Values v;
        pad_words(v.ok_word, v.back_word);
        v.look = keymap::look_name(g_look);
        v.renderer = ps2::gs::backend_on() ? renderer_name() : lang::tr("ancien");
        v.scale_now = g_scale_now;
        v.scale_next = g_scale_next;
        v.scale_locked = false;
        v.sharp_now = g_sharp_now;
        v.sharp_next = g_sharp_next;
        v.sharp_locked = g_sharp_locked;
        v.overscan = g_overscan;
        v.widescreen = ps2::widescreen_wanted();
        v.widescreen_built = ps2::g_options.widescreen_built;
        v.fullscreen = SDL_GetWindowFlags(g_window) & SDL_WINDOW_FULLSCREEN;
        v.cheats = ps2::lyoko::g_settings.cheats.load();
        v.config_b = ps2::lyoko::config_b();
        v.cheat_waiting = ps2::lyoko::cheat_waiting();
        v.mouse_stick = g_keys.mouse_stick;
        v.keyboard = ps2::lyoko::pad_style() == 1;
        v.cheat_note = g_cheat_note;
        if (g_menu.on_keys_page()) {
            for (int a = 0; a < keymap::kChangeableCount; ++a) v.key_rows.push_back({keymap::action_label(a), keymap::keys_shown(g_keys, a)});  // (in French when the game is)
            v.key_note = g_key_note;
        }
        quickmenu::GameSkin skin = game_skin();
        if (g_pause_screen_asked && ps2::screen_picture(false, g_pause_screen, g_pause_screen_w, g_pause_screen_h)) g_pause_screen_asked = false;
        if (!g_pause_screen.empty()) {
            skin.screen = &g_pause_screen;
            skin.screen_w = static_cast<int>(g_pause_screen_w);
            skin.screen_h = static_cast<int>(g_pause_screen_h);
            skin.screen_selected = g_pause_screen_selected;
            skin.wide = ps2::widescreen_wanted();
            skin.options = g_pause_screen_options;
        }
        g_menu.set_game_look(skin.ready());
        if (!g_menu.draw_game(w, h, v, skin, g_menu_picture)) g_menu.draw(w, h, v, g_menu_picture);
        if (skin.screen && !g_menu.drawn_in_pause() && !g_pause_screen_asked && g_pause_screen_tries < 30) {  // another picture, a frame later
            ++g_pause_screen_tries;
            g_pause_screen_asked = !ps2::screen_picture(true, g_pause_screen, g_pause_screen_w, g_pause_screen_h);
        }
        // the keyboard and the mouse: the eye of the Wii version in place of the system's pointer, where the pointer is
        const ps2::lyoko::cursor::Sprite &look = ps2::lyoko::cursor::get(ps2::lyoko::cursor::kEye);
        if (ps2::lyoko::pad_style() == 1 && g_keys.mouse_stick == 2 && !look.rgba.empty()) {
            int mx = 0, my = 0, ww = 1, wh = 1;
            SDL_GetMouseState(&mx, &my);
            SDL_GetWindowSize(g_window, &ww, &wh);
            mx = mx * w / std::max(ww, 1) - g_menu_picture.x;
            my = my * h / std::max(wh, 1) - g_menu_picture.y;
            quickmenu::Picture &pic = g_menu_picture;
            const int th = std::max(16, h * 9 / 100), tw = std::max(1, look.width * th / look.height);
            for (int y = 0; y < th; ++y)
                for (int x = 0; x < tw; ++x) {
                    const int px = mx - tw / 2 + x, py = my - th / 2 + y;
                    if (px < 0 || py < 0 || px >= pic.width || py >= pic.height) continue;
                    const std::uint32_t c = look.rgba[static_cast<std::size_t>(y * look.height / th) * look.width + x * look.width / tw];
                    if (c >> 24) pic.rgba[static_cast<std::size_t>(py) * pic.width + px] = c;
                }
            SDL_ShowCursor(SDL_DISABLE);
        }
    } else if (!g_note_banner || !quickmenu::Menu::draw_banner(w, h, g_note_text, game_skin(), g_menu_picture)) {
        quickmenu::Menu::draw_note(w, h, g_note_text, g_menu_picture);
    }
    const quickmenu::Picture &p = g_menu_picture;
    if (g_gpu_present) {
        show_panel(&p);
        return;
    }
    if (!g_renderer) return;
    if (!g_menu_texture || g_menu_texture_w != p.width || g_menu_texture_h != p.height) {
        if (g_menu_texture) SDL_DestroyTexture(g_menu_texture);
        // ABGR8888 is a packed format: red in the low byte of the 32-bit value, as the panel is made
        g_menu_texture = SDL_CreateTexture(g_renderer, SDL_PIXELFORMAT_ABGR8888, SDL_TEXTUREACCESS_STREAMING, p.width, p.height);
        if (g_menu_texture) SDL_SetTextureBlendMode(g_menu_texture, SDL_BLENDMODE_BLEND);
        g_menu_texture_w = p.width;
        g_menu_texture_h = p.height;
    }
    if (g_menu_texture) SDL_UpdateTexture(g_menu_texture, nullptr, p.rgba.data(), p.width * 4);
}

// the SDL renderer: the panel on top of the game's picture, in window pixels (the game's picture is drawn with a logical size)
void draw_menu_sdl() {
    if (!g_overlay_on || !g_menu_texture) return;
    int lw = 0, lh = 0;
    SDL_RenderGetLogicalSize(g_renderer, &lw, &lh);
    SDL_RenderSetLogicalSize(g_renderer, 0, 0);
    const SDL_Rect place{g_menu_picture.x, g_menu_picture.y, g_menu_picture.width, g_menu_picture.height};
    SDL_RenderCopy(g_renderer, g_menu_texture, nullptr, &place);
    if (lw && lh) SDL_RenderSetLogicalSize(g_renderer, lw, lh);
}

// the last picture once more, with the panel as it is now: the game sends no new ones while it waits
void menu_show_again() {
    g_menu_redraw = false;
#ifdef PS2_GPU
    if (g_gpu_present) {
        if (const ps2::gs::Backend *b = ps2::gs::backend()) b->present_again();
        else ps2::gs::gpu::present_again();
        return;
    }
#endif
    if (!g_renderer || !g_texture) return;
    SDL_RenderClear(g_renderer);
    SDL_RenderCopy(g_renderer, g_texture, nullptr, nullptr);
    draw_menu_sdl();
    SDL_RenderPresent(g_renderer);
}

void open_menu(const char *why) {
    g_menu.set_game_look(game_skin().ready());
    if (g_menu.is_open()) return;
    const bool from_pause = std::strstr(why, "pause") != nullptr;
    if (!from_pause && !ps2::lyoko::pause_menu_open() && ps2::lyoko::in_level() && game_skin().ready() && g_pause_first_until.load() == 0) {
        g_pause_first_until = ps2::frames_run() + 200;  // read_keyboard presses Start; the loop opens ours once the game's pause is up
        std::fprintf(stderr, "[menu] %s: the game's pause menu first\n", why);
        return;
    }
    g_pause_first_until = 0;
    reload_keys_if_changed();
    g_note_text.clear();
    g_key_note.clear();
    g_menu.open();
    g_pause_screen.clear();
    g_pause_screen_w = g_pause_screen_h = 0;
    g_pause_screen_asked = false;
    g_pause_screen_tries = 0;
    g_pause_screen_options = ps2::lyoko::options_open();
    if (ps2::lyoko::pause_menu_open() || g_pause_screen_options) {  // opened from the game's pause menu or its Options: take its picture
        g_pause_screen_selected = g_pause_screen_options ? ps2::lyoko::options_selection() : ps2::lyoko::pause_selection();
        g_pause_screen_asked = !ps2::screen_picture(true, g_pause_screen, g_pause_screen_w, g_pause_screen_h);
    }
    g_menu.set_picture_entries(!ps2::gs::backend_on());
    g_menu.set_renderer_entry(ps2::gs::offered_backend() && g_gpu_present);
    g_menu.set_key_rows(keymap::kChangeableCount);
    g_menu_hold.store(true, std::memory_order_release);
    g_menu_opened_ticks = SDL_GetTicks();
    SDL_SetRelativeMouseMode(SDL_FALSE);  // the pointer can click the entries
    SDL_ShowCursor(SDL_ENABLE);
    if (g_notice_text == kStartNotice) {
        g_notice_text.clear();
        refresh_title();
    }
    std::fprintf(stderr, "[menu] the quick menu opens (%s) at frame %llu; the game waits\n", why, static_cast<unsigned long long>(ps2::frames_run()));
    menu_paint();
}

void close_menu(const char *why) {
    if (!g_menu.is_open()) return;
    g_menu.close();
    for (bool &blocked : g_block_input) blocked = true;
    menu_paint();  // takes the panel away (shown at once, before the game's next picture)
    SDL_ShowCursor(SDL_DISABLE);
    apply_mouse_mode();
    std::fprintf(stderr, "[menu] the quick menu closes (%s) after %.1f s; the game goes on\n", why, (SDL_GetTicks() - g_menu_opened_ticks) / 1000.0);
    g_menu_hold.store(false, std::memory_order_release);
}

void close_menu_if_open(const char *why) { close_menu(why); }

void set_notice(const std::string &text) {
    g_notice_text = text;
    g_notice_until = SDL_GetTicks() + 5000;
    refresh_title();
}

// the lines of keys.ini for these buttons, written with the keys now in force (comments and every other line stay as they are)
void write_key_lines(const std::vector<int> &actions) {
    if (actions.empty()) return;
    rewrite_keys_file(
        [&](const std::string &text) {
            std::string out = text;
            for (int a : actions) out = keymap::with_inputs(out, a, g_keys.inputs[a]);
            return out;
        },
        "new keys");
}

// the key card's and the menu's idea of a mouse button
int mouse_input(Uint8 button) {
    switch (button) {
    case SDL_BUTTON_LEFT: return keymap::kMouseLeft;
    case SDL_BUTTON_MIDDLE: return keymap::kMouseMiddle;
    case SDL_BUTTON_RIGHT: return keymap::kMouseRight;
    case SDL_BUTTON_X1: return keymap::kMouseX1;
    case SDL_BUTTON_X2: return keymap::kMouseX2;
    default: return 0;
    }
}

// The keys page waits for a key: the next key or mouse button (wheel too) is the highlighted button's new key. Esc or a controller button
// cancels. Always true for the events that belong to input (nothing reaches the game).
bool capture_event(const SDL_Event &e) {
    int input = 0;
    switch (e.type) {
    case SDL_KEYDOWN:
        if (e.key.repeat) return true;
        if (e.key.keysym.scancode == SDL_SCANCODE_ESCAPE) {
            g_menu.stop_capture();
            g_key_note = "Nothing changed.";
            menu_paint();
            return true;
        }
        input = e.key.keysym.scancode;
        break;
    case SDL_MOUSEBUTTONDOWN: input = mouse_input(e.button.button); break;
    case SDL_MOUSEWHEEL: input = e.wheel.y > 0 ? keymap::kWheelUp : e.wheel.y < 0 ? keymap::kWheelDown : 0; break;
    case SDL_CONTROLLERBUTTONDOWN:
        g_menu.stop_capture();
        g_key_note = "Nothing changed.";
        menu_paint();
        return true;
    case SDL_KEYUP: case SDL_MOUSEBUTTONUP: case SDL_MOUSEMOTION: case SDL_CONTROLLERBUTTONUP: case SDL_CONTROLLERAXISMOTION: return true;
    default: return false;
    }
    if (input == 0) return true;
    std::vector<int> changed;
    std::string message;
    const int action = g_menu.key_row();
    if (!keymap::assign_input(g_keys, action, input, changed, message)) {
        g_key_note = message;  // (it stays waiting)
    } else {
        g_menu.stop_capture();
        g_key_note = message;
        write_key_lines(changed);
        std::fprintf(stderr, "[menu] keys: %s\n", message.c_str());
    }
    menu_paint();
    return true;
}

// what an entry does; step is -1 or 1 for left and right (Enter and a click go forward)
void menu_command(quickmenu::Command c, int step) {
    using quickmenu::Command;
    switch (c) {
    case Command::none: menu_paint(); return;  // (Quit asked once: the entry shows the question)
    case Command::resume: close_menu("Resume"); return;
    case Command::save:
        close_menu("Quick save");
        g_note_wanted = true;  // the answer ("Saved") is shown over the picture
        ps2::quick_request(ps2::QuickKey::save);
        return;
    case Command::load:
        close_menu("Quick load");
        g_note_wanted = true;
        ps2::quick_request(ps2::QuickKey::load);
        return;
    case Command::renderer:  // two of them: left, right and Enter all mean the other one
        close_menu("Renderer");
        g_note_wanted = true;
        ps2::quick_request(ps2::QuickKey::renderer);
        return;
    case Command::look: cycle_look(step); break;
    case Command::scale:
        g_scale_now = g_scale_next = (static_cast<int>(ps2::video_scale()) - 1 + step + max_scale()) % max_scale() + 1;
        ps2::set_video_scale(static_cast<std::uint32_t>(g_scale_next));
        keep_scale(g_scale_next);
        set_notice("Resolution " + std::to_string(g_scale_next) + "x" +
                   (g_scale_locked ? " (PS2_SCALE still sets the next start)" : ""));
        std::fprintf(stderr, "[menu] resolution switched live to %dx\n", g_scale_next);
        break;
    case Command::sharp_2d:
        if (g_sharp_locked) {
            set_notice("Text and menus are set by PS2_SHARP_2D; remove it to choose here");
            break;
        }
        g_sharp_next = (g_sharp_next + step + 3) % 3;
        g_keys.sharp_2d = g_sharp_next;
        rewrite_keys_file([](const std::string &t) { return keymap::with_sharp_2d(t, g_sharp_next); }, "2D art filter");
        set_notice(std::string("Text and menus: ") + keymap::sharp_2d_word(g_sharp_next) + (g_sharp_next == g_sharp_now ? "" : ", used when the game starts the next time"));
        std::fprintf(stderr, "[menu] 2D art %s for the next start (this run: %s)\n", keymap::sharp_2d_word(g_sharp_next), keymap::sharp_2d_word(g_sharp_now));
        break;
    case Command::overscan: {
        static const char *const kCrop[] = {"off", "3%", "5%", "7%", "10%"};
        g_overscan = (g_overscan + step + kOverscanCount) % kOverscanCount;
        apply_video_options();
        set_notice(std::string("Overscan crop: ") + kCrop[g_overscan]);
        std::fprintf(stderr, "[menu] overscan crop: %s\n", kCrop[g_overscan]);
        break;
    }
    case Command::widescreen: {
        // takes effect at the game's next frame (the 16:9 stretch and the game's widescreen words together; ps2::set_widescreen)
        if (ps2::g_options.widescreen_built) {
            set_notice("Widescreen: 16:9 is built into this game");
            std::fprintf(stderr, "[menu] widescreen: 16:9 is built into this game, not switched\n");
            break;
        }
        const bool on = !ps2::widescreen_wanted();
        ps2::set_widescreen(on);
        g_keys.widescreen = on ? 1 : 0;
        set_notice(std::string("Widescreen: ") + (on ? "16:9" : "4:3"));
        std::fprintf(stderr, "[menu] widescreen %s\n", on ? "on" : "off");
        rewrite_keys_file([on](const std::string &t) { return keymap::with_widescreen(t, on); }, "widescreen setting");
        break;
    }
    case Command::fullscreen: toggle_fullscreen(); break;
    case Command::mouse_camera: {  // keyboard players: the mouse turns the camera (the right stick), the pointer stays in the window
        if (ps2::lyoko::pad_style() != 1) break;
        g_keys.mouse_stick = g_keys.mouse_stick == 2 ? 0 : 2;
        const int stick = g_keys.mouse_stick;
        rewrite_keys_file([stick](const std::string &t) { return keymap::with_mouse_stick(t, stick); }, "mouse setting");
        std::fprintf(stderr, "[menu] mouse camera %s\n", stick == 2 ? "on" : "off");
        break;
    }
    case Command::stick_camera: ps2::lyoko::g_settings.stick_camera = !ps2::lyoko::g_settings.stick_camera.load(); ps2::lyoko::save(); break;
    case Command::invert_y: ps2::lyoko::g_settings.invert_y = !ps2::lyoko::g_settings.invert_y.load(); ps2::lyoko::save(); break;
    case Command::camera_speed: ps2::lyoko::g_settings.speed = (ps2::lyoko::g_settings.speed.load() - 1 + step + 10) % 10 + 1; ps2::lyoko::save(); break;
    case Command::free_camera:  // the option allows L3 + R3; turned off, it also ends a free camera that is on
        ps2::lyoko::g_settings.free_camera_key = !ps2::lyoko::g_settings.free_camera_key.load();
        if (!ps2::lyoko::g_settings.free_camera_key.load()) ps2::lyoko::g_settings.free_camera = 0;
        ps2::lyoko::save();
        break;
    case Command::view: ps2::lyoko::g_settings.view = (ps2::lyoko::g_settings.view.load() + step + 4) % 4; ps2::lyoko::save(); break;
    case Command::pad: ps2::lyoko::g_settings.pad = (ps2::lyoko::g_settings.pad.load() + step + 6) % 6; ps2::lyoko::save(); break;
    case Command::skip_films: ps2::lyoko::g_settings.skip_hold = !ps2::lyoko::g_settings.skip_hold.load(); ps2::lyoko::save(); break;
    case Command::films16: ps2::lyoko::g_settings.films16 = (ps2::lyoko::g_settings.films16.load() + step + 3) % 3; ps2::lyoko::save(); break;
    case Command::vsync: ps2::lyoko::g_settings.vsync = !ps2::lyoko::g_settings.vsync.load(); ps2::lyoko::save(); break;
    case Command::heroes: ps2::lyoko::g_settings.dpad_heroes = !ps2::lyoko::g_settings.dpad_heroes.load(); ps2::lyoko::save(); break;
    case Command::volume: {
        auto &v = ps2::lyoko::g_settings.volume;
        v = std::clamp(v.load() + (step < 0 ? -1 : 1), 0, 10);
        ps2::lyoko::save();
        break;
    }
    case Command::defaults: {  // the section's own settings as they come (the keys have their own line on the keys page)
        ps2::lyoko::Settings &g = ps2::lyoko::g_settings;
        switch (g_menu.section()) {
        case 0: g.view = 0, g.vsync = 0, g.films16 = 1; break;
        case 1: g.pad = 0, g.stick_camera = 1, g.invert_y = 0, g.speed = 5, g.dpad_heroes = 1; break;
        case 2: g.volume = 10; break;
        case 3: g.free_camera_key = 0, g.free_camera = 0, g.skip_hold = 0, g.cheats = 0; break;
        default: break;
        }
        ps2::lyoko::save();
        std::fprintf(stderr, "[menu] section %d: the settings as they come\n", g_menu.section());
        break;
    }
    case Command::change_keys: g_key_note.clear(); break;  // (the menu has switched to its keys page)
    case Command::cheats: g_cheat_note.clear(); break;     // (the menu has switched to its cheats page)
    case Command::cheat: {
        const int row = g_menu.cheat_row();
        ps2::lyoko::cheat(row);
        static const char *const kGiven[4] = {"900 000 points", "tous les bonus", "tous les goodies", "toutes les specialites"};
        g_cheat_note = row >= 4 && row < 8 ? std::string(lang::tr("Demande : ")) + lang::tr(kGiven[row - 4]) + lang::tr(". Se fait dans un niveau, a l'usine ou sur l'ordinateur.")
                     : row == 3 ? lang::tr("Touches : la configuration choisie sert des la reprise.") : "";
        std::fprintf(stderr, "[menu] cheat row %d\n", row);
        break;
    }
    case Command::key_edit: g_key_note.clear(); break;     // (the highlighted line waits for a key now)
    case Command::key_defaults: {
        std::vector<int> changed;
        keymap::restore_default_inputs(g_keys, changed);
        write_key_lines(changed);
        g_key_note = changed.empty() ? "These are the default keys already." : "The default keys are back.";
        std::fprintf(stderr, "[menu] the default keys are back (%zu button%s changed)\n", changed.size(), changed.size() == 1 ? "" : "s");
        break;
    }
    case Command::keys:
        // the menu stays open behind the card (the game keeps holding); the card's own buttons close it when they save or load
        show_key_card("Keys in the quick menu");
        break;
    case Command::quit:
        std::fprintf(stderr, "[menu] Quit the game: the memory card is written, the game ends\n");
        ps2::flush_memory_card();  // right away, as when the window is closed
        ps2::halt("quit from the quick menu");
        close_menu("Quit the game");  // a game that waits for the menu must go on to see the halt
        return;
    }
    menu_paint();
}

bool is_help_key(SDL_Scancode k) {
    const std::vector<int> &keys = g_keys.inputs[keymap::Help];
    return std::find(keys.begin(), keys.end(), static_cast<int>(k)) != keys.end();
}

bool is_menu_key(SDL_Scancode k) {
    const std::vector<int> &keys = g_keys.inputs[keymap::Menu];
    return k == SDL_SCANCODE_F1 || std::find(keys.begin(), keys.end(), static_cast<int>(k)) != keys.end();
}

// the pointer in window pixels (events can be in the SDL renderer's logical units; the mouse state is not)
bool menu_pointer_select() {
    int x = 0, y = 0, ww = 1, wh = 1, pw = 0, ph = 0;
    SDL_GetMouseState(&x, &y);
    SDL_GetWindowSize(g_window, &ww, &wh);
    window_pixels(pw, ph);
    return g_menu.select_at(x * pw / std::max(ww, 1), y * ph / std::max(wh, 1));
}

// Keys, buttons and the mouse for the menu. True when the event was the menu's (while it is open every key and button is).
// F6 the picture's format (4:3, 16:9), F7 the internal resolution (1x, 2x, ...), in the menu or during the game: the setting changes
// at once and, the menu closed, the game's bar at the top of the picture says the new one for 2 seconds (quickmenu::Menu::draw_banner)
void setting_key(bool format) {
    menu_command(format ? quickmenu::Command::widescreen : quickmenu::Command::scale, 1);
    if (g_menu.is_open()) return;
    g_note_text = format ? std::string(lang::tr("Format d'image")) + "  " + (ps2::widescreen_wanted() ? "16:9" : "4:3")
                         : std::string(lang::tr("Resolution interne")) + "  x" + std::to_string(static_cast<int>(ps2::video_scale()));
    g_note_banner = true;
    g_note_until = SDL_GetTicks() + 2000;
    menu_paint(false);
}

bool menu_event(const SDL_Event &e) {
    using quickmenu::Command;
    if (!g_menu.is_open()) {
        if (e.type == SDL_KEYDOWN && !e.key.repeat && is_menu_key(e.key.keysym.scancode)) {
            open_menu((std::string("key ") + SDL_GetScancodeName(e.key.keysym.scancode)).c_str());
            return true;
        }
        if (e.type == SDL_CONTROLLERBUTTONDOWN) {
            SDL_GameController *pad = SDL_GameControllerFromInstanceID(e.cbutton.which);
            const int b = e.cbutton.button;
            const bool both = pad && ((b == SDL_CONTROLLER_BUTTON_START && SDL_GameControllerGetButton(pad, SDL_CONTROLLER_BUTTON_BACK)) ||
                                      (b == SDL_CONTROLLER_BUTTON_BACK && SDL_GameControllerGetButton(pad, SDL_CONTROLLER_BUTTON_START)));
            if (b == SDL_CONTROLLER_BUTTON_GUIDE || both) {
                open_menu(b == SDL_CONTROLLER_BUTTON_GUIDE ? "the controller's Guide button" : "Select + Start on the controller");
                return true;
            }
        }
        return false;
    }
    const auto side = [](int step) { menu_command(g_menu.side(), step); };
    const auto move = [](int step) {
        g_menu.move(step);
        menu_paint();
    };
    // Esc, Circle (its key too), the right mouse button: one page back on the keys page, else the menu closes
    const auto back = [](const char *why) {
        if (g_menu.back()) menu_paint();
        else close_menu(why);
    };
    if (g_menu.capturing()) return capture_event(e);
    switch (e.type) {
    case SDL_KEYDOWN: {
        const SDL_Scancode k = e.key.keysym.scancode;
        if (!e.key.repeat && is_menu_key(k)) {
            close_menu("its key");
            return true;
        }
        // the key that is the game's Circle (E): back, as in the game's menus (WASD and the keys below keep their use)
        if (const std::vector<int> &circle = g_keys.inputs[keymap::Circle];
            k != SDL_SCANCODE_W && k != SDL_SCANCODE_A && k != SDL_SCANCODE_S && k != SDL_SCANCODE_D && k != SDL_SCANCODE_RETURN && k != SDL_SCANCODE_SPACE &&
            std::find(circle.begin(), circle.end(), static_cast<int>(k)) != circle.end()) {
            if (!e.key.repeat) back("Circle");
            return true;
        }
        switch (k) {
        case SDL_SCANCODE_UP: case SDL_SCANCODE_W: move(-1); break;
        case SDL_SCANCODE_DOWN: case SDL_SCANCODE_S: move(1); break;
        case SDL_SCANCODE_LEFT: case SDL_SCANCODE_A: side(-1); break;
        case SDL_SCANCODE_RIGHT: case SDL_SCANCODE_D: side(1); break;
        case SDL_SCANCODE_RETURN: case SDL_SCANCODE_KP_ENTER: case SDL_SCANCODE_SPACE:
            if (!e.key.repeat) menu_command(g_menu.choose(), 1);
            break;
        case SDL_SCANCODE_ESCAPE: case SDL_SCANCODE_BACKSPACE:
            if (!e.key.repeat) back(k == SDL_SCANCODE_ESCAPE ? "Esc" : "Backspace");
            break;
        // the program's keys keep working; those that need the game running close the menu first
        case SDL_SCANCODE_F2: if (!e.key.repeat) menu_command(Command::look, 1); break;
        case SDL_SCANCODE_F5: if (!e.key.repeat) menu_command(Command::save, 1); break;
        case SDL_SCANCODE_F8: if (!e.key.repeat) menu_command(Command::load, 1); break;
        case SDL_SCANCODE_F9:
            if (!e.key.repeat) {
                close_menu("F9");
                ps2::quick_request(ps2::QuickKey::report);
            }
            break;
        case SDL_SCANCODE_F11: if (!e.key.repeat) menu_command(Command::fullscreen, 1); break;
        case SDL_SCANCODE_F6: case SDL_SCANCODE_F7:  // the picture's format, the internal resolution (setting_key)
            if (!e.key.repeat) setting_key(k == SDL_SCANCODE_F6);
            break;
        default:
            if (!e.key.repeat && is_help_key(k)) menu_command(Command::keys, 1);  // (the quick menu's keys page)
            break;
        }
        return true;
    }
    case SDL_KEYUP: return true;
    case SDL_CONTROLLERBUTTONDOWN:
        switch (e.cbutton.button) {
        case SDL_CONTROLLER_BUTTON_DPAD_UP: move(-1); break;
        case SDL_CONTROLLER_BUTTON_DPAD_DOWN: move(1); break;
        case SDL_CONTROLLER_BUTTON_DPAD_LEFT: side(-1); break;
        case SDL_CONTROLLER_BUTTON_DPAD_RIGHT: side(1); break;
        case SDL_CONTROLLER_BUTTON_A:  // Cross (the bottom button); on a Nintendo controller that is B: back, as the game's circle
        case SDL_CONTROLLER_BUTTON_B: {  // Circle (the right one); on a Nintendo controller A: OK
            SDL_GameController *pad = SDL_GameControllerFromInstanceID(e.cbutton.which);
            const bool ok = (e.cbutton.button == SDL_CONTROLLER_BUTTON_A) != (pad && nintendo_buttons(pad));
            if (ok) menu_command(g_menu.choose(), 1);
            else back("Circle");
            break;
        }
        case SDL_CONTROLLER_BUTTON_GUIDE: close_menu("the Guide button"); break;
        case SDL_CONTROLLER_BUTTON_START: close_menu("Start"); break;
        default: break;
        }
        return true;
    case SDL_CONTROLLERBUTTONUP: return true;
    case SDL_CONTROLLERAXISMOTION:
        if (e.caxis.axis == SDL_CONTROLLER_AXIS_LEFTY) {
            // the left stick moves the highlight once per push
            int port = 0;
            for (int p = 0; p < 4; ++p)
                if (g_pads[p] && SDL_JoystickInstanceID(SDL_GameControllerGetJoystick(g_pads[p])) == e.caxis.which) port = p;
            int &was = g_stick_step[port];
            const int now = e.caxis.value < -20000 ? -1 : e.caxis.value > 20000 ? 1 : (std::abs(e.caxis.value) < 8000 ? 0 : was);
            if (now && now != was) move(now);
            was = now;
        }
        return true;
    case SDL_MOUSEMOTION:
        if (e.motion.xrel || e.motion.yrel) {  // only a pointer that moved (not one that the window moved under)
            const bool picked = menu_pointer_select();
            if (picked || (ps2::lyoko::pad_style() == 1 && g_keys.mouse_stick == 2)) menu_paint();  // the eye follows the pointer
        }
        return true;
    case SDL_MOUSEBUTTONDOWN:
        if (e.button.button == SDL_BUTTON_LEFT && menu_pointer_select()) menu_command(g_menu.choose(), 1);
        else if (e.button.button == SDL_BUTTON_RIGHT) back("the right mouse button");
        return true;
    case SDL_MOUSEBUTTONUP: return true;
    case SDL_MOUSEWHEEL:
        if (e.wheel.y) move(e.wheel.y > 0 ? -1 : 1);
        return true;
    default: return false;
    }
}

void show_notice() {
    ps2::QuickNotice n;
    if (ps2::quick_notice(n)) {
        if (n.kind == 5) {  // the choice stays for the next start
            const int renderer = ps2::gs::backend_on();
            g_keys.renderer = renderer;
            rewrite_keys_file([renderer](const std::string &t) { return keymap::with_renderer(t, renderer); }, "renderer");
            if (g_renderer_locked) n.text += " (PS2_GS still sets the next start)";
            else if (!renderer && ps2::gs::backend_automatic()) n.text += " (this PC still starts with PCSX2's: no graphics chip for the classic one)";
        }
        g_notice_text = n.text;
        g_notice_until = SDL_GetTicks() + (n.kind == 0 ? 5000u : 6000u);
        if (g_note_wanted && n.kind > 0) {  // the answer to a save or load that the menu asked for: shown over the picture for a moment
            g_note_wanted = false;
            if (!g_menu.is_open()) {
                g_note_text = n.text;
                g_note_until = SDL_GetTicks() + 2500;
                menu_paint(false);
            }
        }
        if (n.kind == 2 && g_pipe) g_pipe->flush();  // the sound from before the load (the tone comes on top of the game's sound, so it stays)
        if (g_beep_on && n.kind > 0 && n.kind < 5) g_beep_request = n.kind;
        refresh_title();
    } else if (!g_notice_text.empty() && static_cast<Sint32>(SDL_GetTicks() - g_notice_until) >= 0) {
        g_notice_text.clear();
        refresh_title();
    }
    if (!g_note_text.empty() && static_cast<Sint32>(SDL_GetTicks() - g_note_until) >= 0) {
        g_note_text.clear();
        g_note_banner = false;
        if (!g_menu.is_open()) menu_paint(false);
    }
}

// PS2_HITCH_LOG=<ms>: SDL_PollEvent also pumps the system's messages and looks for controllers; say when it, or the handling of
// one event, took long (docs/hitches.md).
void note_pad_style(const SDL_Event &e) {  // what the player touched last, for the buttons' names (pad_style)
    static int moved = 0;  // the mouse counts as the keyboard's (the pointer then shows): a click, or a real move (not a nudge)
    if (e.type == SDL_KEYDOWN || e.type == SDL_MOUSEBUTTONDOWN) ps2::lyoko::g_pad_used = 1, moved = 0;
    else if (e.type == SDL_MOUSEMOTION && ps2::lyoko::g_pad_used.load() != 1 && (moved += std::abs(e.motion.xrel) + std::abs(e.motion.yrel)) > 40)
        ps2::lyoko::g_pad_used = 1, moved = 0;
    else if (e.type == SDL_CONTROLLERBUTTONDOWN)
        if (SDL_GameController *pad = SDL_GameControllerFromInstanceID(e.cbutton.which)) ps2::lyoko::g_pad_used = style_of(pad), moved = 0;
}

bool timed_poll_event(SDL_Event &e) {
    window_stage("asking the system for window events (SDL_PollEvent)");
    if (!ps2::hitch::on()) {
        const bool got = SDL_PollEvent(&e) != 0;
        if (got) note_pad_style(e);
        return got;
    }
    const auto t0 = ps2::hitch::Clock::now();
    const bool got = SDL_PollEvent(&e) != 0;
    const double ms = ps2::hitch::ms_since(t0);
    if (ms > ps2::hitch::threshold_ms() / 3)
        std::fprintf(stderr, "[hitch] SDL_PollEvent took %.1f ms (it returned %s, event type 0x%x)%s", ms, got ? "an event" : "nothing", got ? e.type : 0u, "\n");
    if (got) note_pad_style(e);
    return got;
}

struct EventTimer {
    Uint32 type;
    ps2::hitch::Clock::time_point t0 = ps2::hitch::on() ? ps2::hitch::Clock::now() : ps2::hitch::Clock::time_point{};
    ~EventTimer() {
        if (!ps2::hitch::on()) return;
        const double ms = ps2::hitch::ms_since(t0);
        if (ms > ps2::hitch::threshold_ms() / 3) std::fprintf(stderr, "[hitch] handling the event of type 0x%x took %.1f ms%s", type, ms, "\n");
    }
};

void poll() {
    window_stage("window thread: starting a pass of poll()");
    if (!g_script.empty()) play_pad_script();
    ps2::quick_watchdog();
    take_key_card_answer();
    SDL_Event e;
    while (timed_poll_event(e)) {
        window_stage("handling a window event");
        const EventTimer event_timer{e.type};
        if (e.type == SDL_QUIT) {
            ps2::flush_memory_card();  // right away: a save made a moment ago must not wait for the emulation to wind down
            ps2::halt("window closed");
            close_menu("the window was closed");  // a game that waits for the menu must go on to see the halt
        }
        if (menu_event(e)) continue;
        if (e.type == SDL_KEYDOWN && e.key.keysym.scancode == SDL_SCANCODE_F11 && !e.key.repeat) toggle_fullscreen();
        // F1 the quick menu (menu_event), F5 quick save, F8 quick load, F9 "something is wrong here" (the game's own buttons: keys.ini,
        // host/keymap.cpp); a help key of the player's own shows the key card at once
        if (e.type == SDL_KEYDOWN && !e.key.repeat) {
            if (is_help_key(e.key.keysym.scancode))
                show_key_card((std::string("key ") + SDL_GetScancodeName(e.key.keysym.scancode) + " went down").c_str());
            if (e.key.keysym.scancode == SDL_SCANCODE_F2) cycle_look();
            if (e.key.keysym.scancode == SDL_SCANCODE_F6 || e.key.keysym.scancode == SDL_SCANCODE_F7) setting_key(e.key.keysym.scancode == SDL_SCANCODE_F6);
            if (e.key.keysym.scancode == SDL_SCANCODE_F5) ps2::quick_request(ps2::QuickKey::save);
            else if (e.key.keysym.scancode == SDL_SCANCODE_F8) ps2::quick_request(ps2::QuickKey::load);
            else if (e.key.keysym.scancode == SDL_SCANCODE_F9) ps2::quick_request(ps2::QuickKey::report);
        }
        if (e.type == SDL_WINDOWEVENT && e.window.event == SDL_WINDOWEVENT_SIZE_CHANGED && g_gpu_present) {
            int w = 0, h = 0;
            SDL_GetWindowSizeInPixels(g_window, &w, &h);
            ps2::resize_window(static_cast<std::uint32_t>(w), static_cast<std::uint32_t>(h));
        }
        if (e.type == SDL_WINDOWEVENT && (e.window.event == SDL_WINDOWEVENT_SIZE_CHANGED || e.window.event == SDL_WINDOWEVENT_EXPOSED) && g_overlay_on)
            menu_paint();  // the panel for the new size
        if (e.type == SDL_WINDOWEVENT && (e.window.event == SDL_WINDOWEVENT_FOCUS_GAINED || e.window.event == SDL_WINDOWEVENT_FOCUS_LOST)) {
            if (e.window.event == SDL_WINDOWEVENT_FOCUS_GAINED) {
                g_focus_gained_ticks = SDL_GetTicks();
                reload_keys_if_changed();
            }
            apply_mouse_mode();
        }
        if (e.type == SDL_MOUSEMOTION && g_keys.mouse_stick) {
            g_mouse_sum_x += e.motion.xrel;
            g_mouse_sum_y += e.motion.yrel;
        }
        if (e.type == SDL_MOUSEWHEEL) {
            // a turn of the wheel is a press of about a tenth of a second, which the game sees for a few frames
            (e.wheel.y > 0 ? g_wheel_up_until : g_wheel_down_until) = SDL_GetTicks() + 100;
        }
        if (e.type == SDL_CONTROLLERDEVICEADDED) open_pad(e.cdevice.which);
        if (e.type == SDL_CONTROLLERDEVICEREMOVED) close_pad(e.cdevice.which);
        if (e.type == SDL_JOYDEVICEADDED && !SDL_IsGameController(e.jdevice.which))
            std::fprintf(stderr, "[pad] %s is not used: SDL knows no button layout for it (docs/sound-pad.md: gamecontrollerdb.txt)\n",
                         or_unknown(SDL_JoystickNameForIndex(e.jdevice.which)));
    }
    window_stage("reading the controllers");
    const auto after_events = ps2::hitch::on() ? ps2::hitch::Clock::now() : ps2::hitch::Clock::time_point{};
    for (int port = 0; port < ps2::pad_count(); ++port) poll_port(port);
    show_notice();
    if (g_menu.is_open() && g_pause_screen_asked) menu_paint();  // the picture of the game's pause menu comes a frame or two later
    if (g_menu_redraw) menu_show_again();
    film_over_loading();
    loading_still_over();
    film_skip_prompt();
    mouse_cursor();
    pause_hint();
    if (g_open_advanced.exchange(false)) open_menu("Triangle in the game's pause menu");
    if (ps2::dbg::debug2) {
        static std::uint64_t told2 = 0;
        if (ps2::frames_run() >= told2 + 20) told2 = ps2::frames_run(), std::fprintf(stderr, "[menu] words: frame %llu, %s\n", static_cast<unsigned long long>(told2), ps2::lyoko::pause_debug().c_str());
    }
    if (const std::uint64_t until = g_pause_first_until.load()) {
        if (ps2::dbg::debug) {
            static std::uint64_t told = 0;
            if (ps2::frames_run() >= told + 10) told = ps2::frames_run(), std::fprintf(stderr, "[menu] waiting for the pause: frame %llu, %s\n", static_cast<unsigned long long>(told), ps2::lyoko::pause_debug().c_str());
        }
        // the game's pause panel slides in: ours opens once it stands still (its picture is taken then)
        static std::uint64_t open_since = 0;
        if (!ps2::lyoko::pause_menu_open()) open_since = 0;
        else if (!open_since) open_since = ps2::frames_run();
        if (open_since && ps2::frames_run() >= open_since + 45) open_since = 0, open_menu("F1, in the game's pause menu");
        else if (ps2::frames_run() >= until) {  // no pause menu came: ours in its own look
            g_pause_first_until = 0;
            g_pause_first_until.store(1);  // marks the direct opening (open_menu clears it)
            open_menu("F1, no pause menu");
        }
    }
    if (ps2::hitch::on() && ps2::hitch::ms_since(after_events) > ps2::hitch::threshold_ms() / 3)
        std::fprintf(stderr, "[hitch] reading the controllers and the notice took %.1f ms%s", ps2::hitch::ms_since(after_events), "\n");
}

void show_pixels(const std::uint32_t *rgba, std::uint32_t w, std::uint32_t h) {
    static bool tex_wide = false;
    if (w != g_tex_w || h != g_tex_h || tex_wide != ps2::g_options.widescreen) {
        if (w != g_tex_w || h != g_tex_h) {
            if (g_texture) SDL_DestroyTexture(g_texture);
            g_texture = SDL_CreateTexture(g_renderer, SDL_PIXELFORMAT_ABGR8888, SDL_TEXTUREACCESS_STREAMING, static_cast<int>(w), static_cast<int>(h));
        }
        tex_wide = ps2::g_options.widescreen;  // the quick menu can switch it while the game runs
        SDL_RenderSetLogicalSize(g_renderer, static_cast<int>(w), static_cast<int>(w) * (tex_wide ? 9 : 3) / (tex_wide ? 16 : 4));
        g_tex_w = w;
        g_tex_h = h;
    }
    SDL_UpdateTexture(g_texture, nullptr, rgba, static_cast<int>(w * 4));
    SDL_RenderClear(g_renderer);
    SDL_RenderCopy(g_renderer, g_texture, nullptr, nullptr);
    draw_menu_sdl();
    SDL_RenderPresent(g_renderer);
}

void present() {
    if (g_gpu_present) {
        ps2::present_frame();
        return;
    }
    std::uint32_t w = 0, h = 0;
    if (ps2::display_frame(g_pixels, w, h)) show_pixels(g_pixels.data(), w, h);
}

double audio_seconds() { return static_cast<double>(SDL_GetPerformanceCounter()) / static_cast<double>(SDL_GetPerformanceFrequency()); }

double queued_ms() { return g_pipe ? g_pipe->queued_ms() : 0.0; }  // the game's sound waiting for the device, in milliseconds of game time

void write_audio_dumps();
void note_audio();

// PS2_NO_LIMIT=1 (docs/speed.md): a window run goes as fast as it can, with no wait for the sound device and no wait for the clock, to
// measure what the processor threads and the graphics chip can do. The sound plays out of step (it is dropped when it runs too far
// behind). Off unless set; "0" counts as off.
bool no_limit() {
    static const bool on = [] {
        const std::string value = ps2::os::env("PS2_NO_LIMIT");
        const bool set = !value.empty() && value != "0";
        if (set) std::fprintf(stderr, "[pace] PS2_NO_LIMIT is set: the game runs with no speed limit; the sound plays out of step\n");
        return set;
    }();
    return on;
}

// PS2_PACE=audio: the sound device paces the game (the game waits while more than ~80 ms of sound is waiting), as before. A device
// that takes its sound in large blocks (wireless headsets over WASAPI) then makes the frames uneven: seven of 20 ms, one of 30 ms, one
// of 3 ms, about six times a second (measured with Urban Reign and a Corsair HS80), which shows as judder in every camera pan even
// at a steady 50 fps. By default the clock paces the game instead, one frame every 1/50 or 1/60 s, and the sound only steers that
// clock: frames up to 1% longer while more sound than kSteerMs is waiting, up to 1% shorter while less. The sound stretcher still
// covers a game that runs slow.
bool audio_paced() {
    static const bool on = ps2::os::env("PS2_PACE") == "audio";
    return on;
}

constexpr double kSteerMs = 90.0;  // the sound the clock-paced game keeps waiting for the device: enough that a device taking large blocks does not dip it under the stretcher's gap guard (~45 ms with a 20 ms frame), which would stretch the sound for no reason

// Waits until the performance counter reaches `target`: sleeps while more than 2 ms are left, then spins, for a frame edge within
// a few microseconds (SDL_Delay alone wakes up to a millisecond late, which is the unevenness this is meant to remove).
void wait_until(std::uint64_t target) {
    const std::uint64_t frequency = SDL_GetPerformanceFrequency();
    for (;;) {
        const std::uint64_t now = SDL_GetPerformanceCounter();
        if (now >= target) return;
        const double left_ms = static_cast<double>(target - now) * 1000.0 / static_cast<double>(frequency);
        if (left_ms > 2.0) SDL_Delay(static_cast<Uint32>(left_ms - 1.5));
        else std::this_thread::yield();
    }
}

void pace() {
    if (no_limit()) return;
    static bool stuck = false;  // the device took no sound for a second; the clock paces the game until it takes some again
    if (g_audio && !audio_paced() && !stuck) {
        g_pipe->frame(audio_seconds());
        const double started = audio_seconds();
        const double frequency = static_cast<double>(SDL_GetPerformanceFrequency());
        const double steer = std::clamp((g_pipe->queued_ms() - kSteerMs) / kSteerMs * 0.02, -0.01, 0.01);
        const auto period = static_cast<std::uint64_t>(frequency / (ps2::g_options.pal ? 50.0 : 60000.0 / 1001.0) * (1.0 + steer));
        const std::uint64_t now = SDL_GetPerformanceCounter();
        // more than two frames behind (a load, a hold): start counting again from now rather than rushing to catch up
        if (g_last && now < g_last + 2 * period) {
            g_last += period;
            wait_until(g_last);
        } else {
            g_last = now;
        }
        // a device that takes far less than the game makes (or none at all) must still hold the game: the old wait, as a ceiling
        const double hold = audio_seconds();
        while (g_pipe->queued_ms() > 3.0 * kSteerMs && audio_seconds() - hold < 1.0) SDL_Delay(1);
        const double waited = audio_seconds() - started;
        g_pipe->note_wait(waited);
        note_audio();
        if (audio_seconds() - hold >= 1.0) {
            std::fprintf(stderr, "[audio] the sound device took no sound for a second (unplugged?); the clock paces the game until it does\n");
            stuck = true;
        }
        return;
    }
    if (g_audio && !(stuck && g_pipe->full())) {
        // The audio device clock paces emulation: wait while more than ~80 ms of sound is waiting. The pipe times the game between
        // the frames (how much it slows down decides how much the sound is stretched) and does not count this wait as slowness.
        g_pipe->frame(audio_seconds());
        const double started = audio_seconds();
        while (g_pipe->full() && audio_seconds() - started < 1.0) SDL_Delay(1);  // at most a second: a stopped device must not hold the game
        const double waited = audio_seconds() - started;
        g_pipe->note_wait(waited);
        note_audio();
        if (!stuck && waited >= 1.0) std::fprintf(stderr, "[audio] the sound device took no sound for a second (unplugged?); the clock paces the game until it does\n");
        stuck = waited >= 1.0;
        return;
    }
    const std::uint64_t frequency = SDL_GetPerformanceFrequency();
    const std::uint64_t period = ps2::g_options.pal ? frequency / 50 : frequency * 1001 / 60000;  // NTSC fields are 59.94 a second (system.cpp, frame_cycles)
    const std::uint64_t now = SDL_GetPerformanceCounter();
    if (g_last && now - g_last < period) {
        SDL_Delay(static_cast<Uint32>((period - (now - g_last)) * 1000 / frequency));
        g_last += period;
    } else {
        g_last = now;
    }
}

double process_cpu_seconds() {
#ifdef _WIN32
    FILETIME created, exited, kernel, user;
    GetProcessTimes(GetCurrentProcess(), &created, &exited, &kernel, &user);
    const auto ticks = [](const FILETIME &t) { return static_cast<double>((static_cast<std::uint64_t>(t.dwHighDateTime) << 32) | t.dwLowDateTime); };
    return (ticks(kernel) + ticks(user)) / 1e7;
#else
    rusage usage{};
    getrusage(RUSAGE_SELF, &usage);
    return static_cast<double>(usage.ru_utime.tv_sec + usage.ru_stime.tv_sec) + static_cast<double>(usage.ru_utime.tv_usec + usage.ru_stime.tv_usec) / 1e6;
#endif
}

double resident_mb() {
#ifdef _WIN32
    PROCESS_MEMORY_COUNTERS counters{};
    GetProcessMemoryInfo(GetCurrentProcess(), &counters, sizeof counters);
    return static_cast<double>(counters.WorkingSetSize) / (1024.0 * 1024.0);
#elif defined(__APPLE__)
    mach_task_basic_info_data_t info{};
    mach_msg_type_number_t count = MACH_TASK_BASIC_INFO_COUNT;
    if (task_info(mach_task_self(), MACH_TASK_BASIC_INFO, reinterpret_cast<task_info_t>(&info), &count) != KERN_SUCCESS) return 0.0;
    return static_cast<double>(info.resident_size) / (1024.0 * 1024.0);
#else
    long pages = 0, resident = 0;
    if (std::FILE *f = std::fopen("/proc/self/statm", "r")) {
        if (std::fscanf(f, "%ld %ld", &pages, &resident) != 2) resident = 0;
        std::fclose(f);
    }
    return static_cast<double>(resident) * static_cast<double>(sysconf(_SC_PAGESIZE)) / (1024.0 * 1024.0);
#endif
}

void show_speed() {
    static std::uint64_t start = 0, frames = 0;
    static double cpu_start = 0.0, gpu_start = 0.0;
    const std::uint64_t now = SDL_GetPerformanceCounter();
    const int cur_scale = static_cast<int>(ps2::video_scale());
    const bool other = ps2::gs::backend_on();
    if (cur_scale != g_scale_now) {
        g_scale_now = g_scale_next = cur_scale;
        if (other == g_other_renderer) keep_scale(cur_scale);  // else the painter cut it to its 4x for this run, or the other one has its own back
    }
    g_other_renderer = other;
    if (!start) {
        start = now;
        cpu_start = process_cpu_seconds();
        gpu_start = ps2::gpu_busy_ms();
    }
    ++frames;
    const double seconds = static_cast<double>(now - start) / static_cast<double>(SDL_GetPerformanceFrequency());
    if (seconds < 1.0) return;
    const double cpu = process_cpu_seconds(), gpu = ps2::gpu_busy_ms();
    char title[192];
    const double queued = queued_ms();
    char stretched[40] = "";  // "audio 62 ms" is the game's sound waiting; when it is played slower, by how much
    if (g_pipe && g_pipe->tempo() < 0.995) std::snprintf(stretched, sizeof stretched, ", stretched x%.1f", 1.0 / g_pipe->tempo());
    std::snprintf(title, sizeof title, "ps2-native-recomp  %.1f fps  CPU %.0f%%  GPU %.0f%%  RAM %.0f MB  audio %.0f ms%s", static_cast<double>(frames) / seconds,
                  (cpu - cpu_start) / seconds * 100.0, (gpu - gpu_start) / (seconds * 10.0), resident_mb(), queued, stretched);
    g_speed_title = title;
    refresh_title();
    start = now;
    frames = 0;
    cpu_start = cpu;
    gpu_start = gpu;
}

// PS2_PRESENT_LOG=1: once a second, how long the emulation thread waited per frame for the window thread (post_present: the
// window thread is two pictures behind) and for the sound (pace), and how the window thread's time was spent (docs/speed.md).
struct WaitLog {
    using Clock = std::chrono::steady_clock;
    bool on = std::getenv("PS2_PRESENT_LOG") != nullptr;
    Clock::time_point since = Clock::now();
    double post = 0, sound = 0, seen_working = 0, seen_idle = 0;
    std::atomic<double> working{0}, idle{0};  // written by the window thread, read by the emulation thread
    std::uint32_t frames = 0;
    static double ms(Clock::time_point from) { return std::chrono::duration<double, std::milli>(Clock::now() - from).count(); }
    void emulation_frame() {
        if (++frames < 60) return;
        const double seconds = std::chrono::duration<double>(Clock::now() - since).count();
        std::fprintf(stderr, "[waits] %.1f frames/s; emulation thread per frame: waiting for the window thread %.2f ms, for the sound %.2f ms; window thread per second: rendering %.0f ms, no work %.0f ms\n",
                     frames / seconds, post / frames, sound / frames, (working.load() - seen_working) / seconds, (idle.load() - seen_idle) / seconds);
        since = Clock::now();
        post = sound = 0;
        seen_working = working.load();
        seen_idle = idle.load();
        frames = 0;
    }
};
WaitLog &waits() {  // made on first use, not when the program loads, so switches.txt can set PS2_PRESENT_LOG
    static WaitLog log;
    return log;
}

// PS2_FRAME_LOG=<file>: one line per emulated frame, to find what happens when a scene suddenly gets slow (docs/speed.md, the arena).
// Columns: frame number, milliseconds since the previous frame, CPU milliseconds all the threads used meanwhile, milliseconds the emulation
// thread waited for the window thread and for the sound, shapes drawn, vector programs run by the slow interpreter, sound queued (ms).
struct FrameLog {
    std::FILE *file = nullptr;
    std::uint64_t last_counter = 0, last_prims = 0, last_interpreted = 0;
    double last_cpu = 0;
    FrameLog() {
        const std::string path = ps2::os::env("PS2_FRAME_LOG");
        if (!path.empty()) {
            file = ps2::os::open(path, "w");
            if (file) std::fprintf(file, "frame wall_ms cpu_ms wait_window_ms wait_sound_ms shapes interpreted audio_ms\n");
        }
    }
    void frame(double wait_window_ms, double wait_sound_ms, double queued_ms) {
        const std::uint64_t now = SDL_GetPerformanceCounter();
        const double cpu = process_cpu_seconds();
        const std::uint64_t prims = ps2::primitives_drawn(), interpreted = ps2::vu1_interpreted_calls();
        if (last_counter)
            std::fprintf(file, "%llu %.2f %.2f %.2f %.2f %llu %llu %.0f\n", static_cast<unsigned long long>(ps2::frames_run()),
                         static_cast<double>(now - last_counter) * 1000.0 / static_cast<double>(SDL_GetPerformanceFrequency()), (cpu - last_cpu) * 1000.0,
                         wait_window_ms, wait_sound_ms, static_cast<unsigned long long>(prims - last_prims), static_cast<unsigned long long>(interpreted - last_interpreted), queued_ms);
        last_counter = now;
        last_cpu = cpu;
        last_prims = prims;
        last_interpreted = interpreted;
        if (ps2::frames_run() % 60 == 0) std::fflush(file);
    }
};
FrameLog &frame_log() {  // made on first use, so switches.txt can set PS2_FRAME_LOG
    static FrameLog log;
    return log;
}

void on_vblank() {
    show_speed();
    poll();
    present();
    pace();
    if (frame_log().file) frame_log().frame(0.0, 0.0, queued_ms());
    if (g_menu.is_open()) {  // the quick menu: this thread is the window's too, so it answers the window while the game waits
        const double since = audio_seconds();
        while (g_menu.is_open()) {
            poll();
            SDL_Delay(10);
        }
        if (g_pipe) g_pipe->note_wait(audio_seconds() - since);  // the wait is no slowness of the game: no stretched sound after it
        g_last = 0;
    }
}

// The quick menu with threads: the emulation thread waits here, at the end of its frame, until the menu closes.
void hold_for_menu() {
    if (!g_menu_hold.load(std::memory_order_acquire)) return;
    const double since = audio_seconds();
    while (g_menu_hold.load(std::memory_order_acquire)) std::this_thread::sleep_for(std::chrono::milliseconds(2));
    if (g_pipe) g_pipe->note_wait(audio_seconds() - since);  // the wait is no slowness of the game: no stretched sound after it
    g_last = 0;
}

// PS2_AUDIO_DUMP=<file.wav>: the sound exactly as the stretcher hands it to the sound device (no silence where it ran short),
// PS2_AUDIO_HEARD=<file.wav>: what the speaker got, silence included. 48000 Hz 16-bit stereo. The header is brought up to date
// about once a second, so a run that is killed keeps a file that plays up to there.
class WavOut {
public:
    ~WavOut() { close(); }
    bool open(const std::string &path) {
        file_ = ps2::os::open(path, "wb");
        if (!file_) std::fprintf(stderr, "[audio] cannot write %s\n", path.c_str());
        path_ = path;
        if (file_) header();
        return file_ != nullptr;
    }
    void write(const std::int16_t *samples, std::size_t frames) {
        if (!file_ || frames_ + frames > (0xFFFFFFFFull - 36) / 4) return;
        std::fwrite(samples, 4, frames, file_);
        frames_ += frames;
        if (frames_ - synced_ >= 48000) header();
    }
    void close() {
        if (!file_) return;
        header();
        std::fclose(file_);
        file_ = nullptr;
        std::fprintf(stderr, "[audio] wrote %llu samples (%.2f s) to %s\n", static_cast<unsigned long long>(frames_), static_cast<double>(frames_) / 48000.0, path_.c_str());
    }

private:
    void header() {
        const std::uint32_t bytes = static_cast<std::uint32_t>(frames_ * 4);
        const std::uint32_t words[] = {0x46464952u, 36 + bytes, 0x45564157u, 0x20746D66u, 16, 0x00020001u, 48000, 48000 * 4, 0x00100004u, 0x61746164u, bytes};
        std::fseek(file_, 0, SEEK_SET);
        std::fwrite(words, 4, sizeof words / 4, file_);
        std::fseek(file_, 0, SEEK_END);
        std::fflush(file_);
        synced_ = frames_;
    }
    std::FILE *file_ = nullptr;
    std::string path_;
    std::uint64_t frames_ = 0, synced_ = 0;
};

WavOut g_dump, g_heard;

// PS2_AUDIO_PUSHLOG=<file>: when the sound chip pushed its sound and when each video frame ended (time in seconds, kind and size, waiting
// ms, frame), written at the end. tests/stretch_test.cpp replay <file> runs the sound pipe on the real timing (docs/sound.md).
struct PushLog {
    struct Row {
        double time;
        int kind, frames;
        float waiting;
        unsigned frame;
    };
    std::vector<Row> rows;
    std::string path = ps2::os::env("PS2_AUDIO_PUSHLOG");
    void add(int kind, int frames, double now) {
        if (!path.empty()) rows.push_back({now, kind, frames, static_cast<float>(queued_ms()), static_cast<unsigned>(ps2::frames_run())});
    }
    void write() {
        if (path.empty()) return;
        if (std::FILE *f = ps2::os::open(path, "w")) {
            for (const Row &r : rows) std::fprintf(f, "%.6f %d %.1f %u\n", r.time, r.kind * 100000 + r.frames, static_cast<double>(r.waiting), r.frame);
            std::fclose(f);
        }
        path.clear();
    }
};
PushLog &pushlog() {  // made on first use, so switches.txt can set PS2_AUDIO_PUSHLOG
    static PushLog log;
    return log;
}

struct Tone {
    int hz, ms;
};
constexpr Tone kBeepSaved[] = {{1047, 90}};
constexpr Tone kBeepLoaded[] = {{784, 80}, {0, 40}, {1047, 80}};
constexpr Tone kBeepReport[] = {{1047, 70}, {0, 40}, {784, 70}, {0, 40}, {523, 110}};
constexpr Tone kBeepTrouble[] = {{196, 300}};
bool g_beep_running = false;

// Adds the tone that was asked for to the game's sound (48000 Hz stereo), in place. Runs on the sound device's thread.
void mix_beep(std::int16_t *samples, std::size_t frames) {
    static const Tone *seq = nullptr;
    static std::size_t count = 0, index = 0;
    static int left = 0, total = 0;
    static double phase = 0.0;
    if (const int kind = g_beep_request.exchange(0)) {
        seq = kind == 1 ? kBeepSaved : kind == 2 ? kBeepLoaded : kind == 3 ? kBeepReport : kBeepTrouble;
        count = kind == 1 ? std::size(kBeepSaved) : kind == 2 ? std::size(kBeepLoaded) : kind == 3 ? std::size(kBeepReport) : std::size(kBeepTrouble);
        index = 0;
        total = left = seq[0].ms * 48;
        phase = 0.0;
    }
    g_beep_running = seq != nullptr;
    for (std::size_t i = 0; seq && i < frames; ++i) {
        while (left == 0) {
            if (++index >= count) {
                seq = nullptr;
                g_beep_running = false;
                return;
            }
            total = left = seq[index].ms * 48;
            phase = 0.0;
        }
        const int position = total - left--;
        if (!seq[index].hz) continue;
        const double ramp = std::min({1.0, position / 240.0, left / 240.0});  // 5 ms in and out, so the tone does not click
        const int v = static_cast<int>(std::sin(phase) * ramp * 3500.0);
        phase += 2.0 * 3.14159265358979 * seq[index].hz / 48000.0;
        for (int ch = 0; ch < 2; ++ch) samples[i * 2 + ch] = static_cast<std::int16_t>(std::clamp(samples[i * 2 + ch] + v, -32768, 32767));
    }
}

// The sound chip's batches of 32 frames arrive here on the emulation thread.
void queue_audio(const std::int16_t *samples, std::size_t frames) {
    const double now = audio_seconds();
    pushlog().add(0, static_cast<int>(frames), now);
    g_pipe->push(samples, frames, now);
}

// The sound device asks for its next block (its own thread): the pipe hands over the game's sound, stretched when the game is slow,
// and the tone for F5, F8 and F9 is mixed on top.
void audio_callback(void *, Uint8 *stream, int length) {
    static thread_local bool named = false;  // the sound device's own thread
    if (!named) {
        named = true;
        ps2::crash::enter_thread(ps2::crash::Thread::Sound);
    }
    ps2::crash::test_poll(ps2::crash::Thread::Sound);
    g_pipe->render(reinterpret_cast<std::int16_t *>(stream), static_cast<std::size_t>(length) / 4, audio_seconds(), mix_beep);
    // the menu's volume (Son): 0 to 10, on a curve the ear hears as even steps; 10 leaves the sound as it is
    const int volume = std::clamp(ps2::lyoko::g_settings.volume.load(), 0, 10);
    if (volume < 10) {
        const int gain = volume * volume * 256 / 100;  // 0 to 256
        std::int16_t *s = reinterpret_cast<std::int16_t *>(stream);
        for (int i = 0, n = length / 2; i < n; ++i) s[i] = static_cast<std::int16_t>(s[i] * gain / 256);
    }
}

void write_audio_dumps() {
    static std::vector<std::int16_t> chunk;
    if (g_pipe->device_tap.on) {
        chunk.clear();
        g_pipe->device_tap.take(chunk);
        g_dump.write(chunk.data(), chunk.size() / 2);
    }
    if (g_pipe->heard_tap.on) {
        chunk.clear();
        g_pipe->heard_tap.take(chunk);
        g_heard.write(chunk.data(), chunk.size() / 2);
    }
}

// once per video frame (from pace): the dump files, and a line when the sound had to stop for lack of sound
void note_audio() {
    static std::uint64_t seen = 0, last_report = 0;
    write_audio_dumps();
    pushlog().add(1, 0, audio_seconds());
    const std::uint64_t dry = g_pipe->stats().dry;
    const std::uint64_t now = SDL_GetPerformanceCounter();
    if (dry > seen && (!last_report || now - last_report > 5 * SDL_GetPerformanceFrequency())) {
        std::fprintf(stderr, "[audio] the sound ran dry at frame %llu (%llu times so far): the game runs slower than real time%s\n", static_cast<unsigned long long>(ps2::frames_run()),
                     static_cast<unsigned long long>(dry), g_pipe->config().stretch ? " than the sound can be stretched to" : "");
        last_report = now;
    }
    seen = dry;
}

// at the end of a window run: how much sound the game made, how it was played, and how much silence there was
void finish_audio() {
    if (g_audio && g_pipe) {
        SDL_CloseAudioDevice(g_audio);  // the device thread stops here
        g_audio = 0;
        write_audio_dumps();
        const ps2sound::PipeStats s = g_pipe->stats();
        const double wall = s.first >= 0.0 ? s.last - s.first : 0.0;
        std::fprintf(stderr, "[audio] the device got %.2f s of sound in %.2f s; the queue ran dry %llu times (about %.2f s of silence in between), %llu samples dropped\n",
                     static_cast<double>(s.pushed) / 48000.0, wall, static_cast<unsigned long long>(s.dry), static_cast<double>(s.silence) / 48000.0,
                     static_cast<unsigned long long>(s.dropped));
        if (g_pipe->config().stretch)
            std::fprintf(stderr, "[audio] stretching: %.2f s of game sound played as %.2f s, %.2f s of that stretched (slowest tempo x%.2f; %.2f s at the limit of x%.1f, where it runs dry like without stretching)\n",
                         s.consumed / 48000.0, static_cast<double>(s.played) / 48000.0, static_cast<double>(s.stretched) / 48000.0, 1.0 / s.slowest,
                         static_cast<double>(s.at_cap) / 48000.0, g_pipe->config().max_ratio);
        else
            std::fprintf(stderr, "[audio] stretching is off (PS2_AUDIO_STRETCH=0)\n");
        pushlog().write();
        g_dump.close();
        g_heard.close();
    }
}

}

void poll_input() { poll(); }

// Between open_window and run_window the runner loads what earlier runs compiled (the live vector programs and translated code windows,
// main.cpp). That can take long: on one player's PC a single library of the cache took 11 s to load (a virus scanner most likely) and the
// window took no message for about a minute. Windows marks such a window "not responding" after 5 s and ends the program when it is clicked
// (exit code CFFFFFFF, no crash line in the log). So the work runs on a helper thread (with the emulation's big stack)
// while this thread lets SDL take the window's messages. SDL_PumpEvents only queues the events: a close request waits in the queue for
// run_window, which handles it as usual.
void while_window_answers(const std::function<void()> &work) {
    std::atomic<bool> finished{false};
    ps2::host::BigStackThread helper([&] {
        work();
        finished.store(true);
    });
    while (!finished.load()) {
        SDL_PumpEvents();
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
    helper.join();
}

bool open_window(bool fullscreen) {
    const std::string script = ps2::os::env("PS2_PAD_SCRIPT"), pad_log = ps2::os::env("PS2_PAD_LOG"), no_beep = ps2::os::env("PS2_NO_BEEP");
    g_beep_on = no_beep.empty() || no_beep == "0";
    g_pad_log = !pad_log.empty() && pad_log != "0";
    if (!script.empty()) SDL_SetHint(SDL_HINT_JOYSTICK_ALLOW_BACKGROUND_EVENTS, "1");
    // the buttons by their place, whatever the controller prints on them: the bottom one is the PS2's cross on every controller (a
    // Nintendo one too, where it says B)
    SDL_SetHint(SDL_HINT_GAMECONTROLLER_USE_BUTTON_LABELS, "0");
#ifdef _WIN32
    SDL_SetHint("SDL_WINDOWS_DPI_AWARENESS", "permonitorv2");  // the window in the screen's own pixels: Windows does not enlarge a small one (blurred)
#endif
    if (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_AUDIO | SDL_INIT_GAMECONTROLLER) != 0) {
        std::fprintf(stderr, "SDL: %s\n", SDL_GetError());
        return false;
    }
    // button layouts for pads SDL does not know by itself: a gamecontrollerdb.txt next to ps2run (SDL_GAMECONTROLLERCONFIG_FILE
    // and SDL_GAMECONTROLLERCONFIG work too)
    if (char *base = SDL_GetBasePath()) {
        const std::string db = std::string(base) + "gamecontrollerdb.txt";
        SDL_free(base);
        if (SDL_RWops *file = SDL_RWFromFile(db.c_str(), "rb")) std::fprintf(stderr, "[pad] %d button layouts from %s\n", SDL_GameControllerAddMappingsFromRW(file, 1), db.c_str());
    }
    if (!script.empty()) load_pad_script(script);
    g_keys_path = ps2::os::env("PS2_KEYS");
    if (g_keys_path.empty()) g_keys_path = ps2::quick_folder("keys.ini");  // next to the memory card, like the quick saves
    ps2::lyoko::load(ps2::quick_folder("lyoko.ini"));
    if (const char *v = std::getenv("PS2_PAD_STYLE"); v && ps2::lyoko::g_settings.pad.load() == 0) {  // the launcher's first value
        const std::string w = v;
        ps2::lyoko::g_settings.pad = w == "clavier" ? 1 : w == "xbox" ? 2 : w == "playstation" ? 3 : w == "nintendo" ? 4 : 0;
    }
    if (const std::string word = ps2::os::env("PS2_LOOK"); !word.empty()) {
        for (int i = 0; i < keymap::kLookCount; ++i)
            if (word == keymap::look_word(i) || word == std::to_string(i)) g_look = i, g_look_forced = true;
        if (!g_look_forced) std::fprintf(stderr, "[video] PS2_LOOK=%s is not crisp, crisp_edges, soft, soft_edges, sharp, sharp_edges or 0 to 5, ignored\n", word.c_str());
    }
    load_keys();
    // Widescreen: the 'widescreen' line of keys.ini (the quick menu writes it) wins over --widescreen, so the player's last choice stays.
    if (g_keys.widescreen >= 0 && ps2::g_options.widescreen_built) {
        std::fprintf(stderr, "[video] widescreen = %s in %s is ignored: this game's 16:9 patch is built in\n", g_keys.widescreen ? "on" : "off", g_keys_path.c_str());
    } else if (g_keys.widescreen >= 0) {
        ps2::g_options.widescreen = g_keys.widescreen != 0;
        std::fprintf(stderr, "[video] widescreen %s from %s\n", g_keys.widescreen ? "on" : "off", g_keys_path.c_str());
    }
    // The inner resolution: PS2_SCALE when it is set, else the 'scale' line of keys.ini (the quick menu writes it), else 1. It is read
    // when the graphics start (run_window, after this), so setting it here is in time.
    g_scale_locked = !ps2::os::env("PS2_SCALE").empty();
    if (!g_scale_locked && g_keys.scale >= 1) {
        ps2::os::set_env("PS2_SCALE", std::to_string(g_keys.scale));
        std::fprintf(stderr, "[video] resolution %dx from %s (scale = %d)\n", g_keys.scale, g_keys_path.c_str(), g_keys.scale);
    }
    // Who draws, the same way: PS2_GS when it is set, else the 'renderer' line of keys.ini, else the painter.
    g_renderer_locked = !ps2::os::env("PS2_GS").empty();
    if (!g_renderer_locked && g_keys.renderer == 1) {
        if (const char *name = ps2::gs::offered_backend()) {
            ps2::os::set_env("PS2_GS", name);
            std::fprintf(stderr, "[video] renderer %s from %s\n", name, g_keys_path.c_str());
        } else {
            std::fprintf(stderr, "[video] %s asks for the pcsx2 renderer, which is not in this program: the classic one draws\n", g_keys_path.c_str());
        }
    }
    // The picture pace (ps2/pace.hpp): the 'pace' line of keys.ini, unless PS2_PACE is set. The runtime reads it at boot, after this.
    if (!g_keys.pace.empty() && ps2::os::env("PS2_PACE").empty()) {
        ps2::os::set_env("PS2_PACE", g_keys.pace);
        ps2::os::set_env("PS2_PACE_FROM", g_keys_path);
    }
    g_scale_now = std::clamp(std::atoi(ps2::os::env("PS2_SCALE").c_str()), 1, 4);
    g_scale_next = g_scale_now;
    ps2::set_video_scale(static_cast<std::uint32_t>(g_scale_now));
    // the 2D art filter the same way: PS2_SHARP_2D, else the 'sharp_2d' line of keys.ini, else sharp (gpu.cpp reads it at its start)
    g_sharp_locked = !ps2::os::env("PS2_SHARP_2D").empty();
    if (!g_sharp_locked && g_keys.sharp_2d >= 0) ps2::os::set_env("PS2_SHARP_2D", std::to_string(g_keys.sharp_2d));
    g_sharp_now = ps2::os::env("PS2_SHARP_2D").empty() ? 1 : std::clamp(std::atoi(ps2::os::env("PS2_SHARP_2D").c_str()), 0, 2);
    g_sharp_next = g_sharp_locked ? g_sharp_now : (g_keys.sharp_2d >= 0 ? g_keys.sharp_2d : g_sharp_now);
    Uint32 flags = SDL_WINDOW_RESIZABLE | SDL_WINDOW_ALLOW_HIGHDPI | (fullscreen ? SDL_WINDOW_FULLSCREEN_DESKTOP : 0u);
#ifdef __APPLE__
    if (!std::getenv("PS2_SDL_RENDERER")) flags |= SDL_WINDOW_METAL;
#endif
    const bool hidden = ps2::os::env("PS2_WINDOW_HIDDEN") == "1";  // for tests while somebody works on the PC: the window is never shown
    if (hidden) flags |= SDL_WINDOW_HIDDEN;
    g_game_title = ps2::os::env("PS2_WINDOW_TITLE");
    const std::string initial_title = g_game_title.empty() ? g_speed_title : g_game_title + "   |   " + g_speed_title;
    g_window = SDL_CreateWindow(initial_title.c_str(), SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED, ps2::g_options.widescreen ? 1280 : 960, 720, flags);
    if (!g_window) {
        std::fprintf(stderr, "SDL: %s\n", SDL_GetError());
        return false;
    }
    if (!hidden) {
        SDL_ShowWindow(g_window);
        SDL_RaiseWindow(g_window);
    }
#ifdef _WIN32
    SDL_SysWMinfo wm_info;
    SDL_VERSION(&wm_info.version);
    if (!hidden && SDL_GetWindowWMInfo(g_window, &wm_info) && wm_info.subsystem == SDL_SYSWM_WINDOWS) {
        ShowWindow(static_cast<HWND>(wm_info.info.win.window), SW_SHOWNORMAL);
        SetForegroundWindow(static_cast<HWND>(wm_info.info.win.window));
    }
#endif
    SDL_SetHint(SDL_HINT_RENDER_SCALE_QUALITY, "linear");
    SDL_AudioSpec want{}, have{};
    want.freq = 48000;
    want.format = AUDIO_S16SYS;
    want.channels = 2;
    want.samples = 1024;
    // PS2_AUDIO_STRETCH=0 plays the sound as it comes (silence where it runs short); PS2_AUDIO_STRETCH_MAX=<ratio> changes the limit
    static ps2sound::PipeConfig config;
    const std::string stretch = ps2::os::env("PS2_AUDIO_STRETCH"), stretch_max = ps2::os::env("PS2_AUDIO_STRETCH_MAX");
    config.stretch = stretch != "0";
    if (const double limit = std::atof(stretch_max.c_str()); limit >= 1.5 && limit <= 20.0) config.max_ratio = limit;
    static ps2sound::SoundPipe pipe(config);
    g_pipe = &pipe;
    want.callback = audio_callback;
    g_audio = SDL_OpenAudioDevice(nullptr, 0, &want, &have, 0);
    if (g_audio) {
        // SDL converts the 48000 Hz stereo queue to whatever the device itself runs at
        SDL_AudioSpec device{};
        char *name = nullptr;
        if (SDL_GetDefaultAudioInfo(&name, &device, 0) == 0)
            std::fprintf(stderr, "[audio] sound device %s (%s): %d Hz, %d channels; the game's sound is 48000 Hz stereo\n", name ? name : "?",
                         SDL_GetCurrentAudioDriver(), device.freq, device.channels);
        SDL_free(name);
        const std::string dump = ps2::os::env("PS2_AUDIO_DUMP");
        if (!dump.empty() && g_dump.open(dump)) {
            g_pipe->device_tap.on = true;
            std::fprintf(stderr, "[audio] writing the sound that goes to the device to %s\n", dump.c_str());
        }
        const std::string heard = ps2::os::env("PS2_AUDIO_HEARD");
        if (!heard.empty() && g_heard.open(heard)) {
            g_pipe->heard_tap.on = true;
            std::fprintf(stderr, "[audio] writing what the speaker plays (silence included) to %s\n", heard.c_str());
        }
        std::fprintf(stderr, "[audio] %s\n", config.stretch ? "when the game runs slower than real time its sound is played slower, with the same pitch (PS2_AUDIO_STRETCH=0 switches that off)"
                                                          : "stretching is off: the sound is played as it comes, with silence where the game was too slow");
        SDL_PauseAudioDevice(g_audio, 0);
        ps2::set_audio_sink(queue_audio);
    } else {
        std::fprintf(stderr, "[audio] no sound device: %s\n", SDL_GetError());
    }
    for (int i = 0; i < SDL_NumJoysticks(); ++i)
        if (SDL_IsGameController(i)) open_pad(i);
    SDL_ShowCursor(SDL_DISABLE);  // no pointer over the game (the title bar and the window's edge still show it)
    g_notice_text = kStartNotice;
    std::fprintf(stderr, "[menu] the quick menu: F1%s on the keyboard, hold Select then press Start (or Guide) on a controller\n",
                 g_keys.inputs[keymap::Menu].empty() ? "" : (" or " + keymap::input_name(g_keys.inputs[keymap::Menu][0])).c_str());
    g_notice_until = SDL_GetTicks() + 30000;
    refresh_title();
    apply_mouse_mode();
    return true;
}

#ifdef __linux__
// A window run whose game stops (no new frame) used to stay silent: the owner closed the window, nothing answered, the compositor's
// "not responding" window killed the process, and the log ended without a word about where the threads were. This watches the frame
// counter; after kWatchdogSeconds without a new frame it writes one line and the stack of every thread (each thread is sent SIGUSR2 and
// writes its own, which is what the unwinder needs), once per stall. Nothing here touches the game.
namespace {
constexpr int kWatchdogSeconds = 10;
std::atomic<int> g_stack_done{0};

void write_number(long long value) {
    char digits[24];
    int n = 0;
    unsigned long long v = value < 0 ? 0ull : static_cast<unsigned long long>(value);
    do digits[n++] = static_cast<char>('0' + v % 10);
    while ((v /= 10) && n < 23);
    char text[24];
    for (int i = 0; i < n; ++i) text[i] = digits[n - 1 - i];
    ssize_t ignored = write(2, text, static_cast<std::size_t>(n));
    (void)ignored;
}

void on_stack_request(int) {
    const int saved = errno;
    char name[32] = {};
    prctl(PR_GET_NAME, name, 0, 0, 0);
    ssize_t ignored = write(2, "[watchdog] thread ", 18);
    write_number(syscall(SYS_gettid));
    ignored = write(2, " (", 2);
    ignored = write(2, name, std::strlen(name));
    ignored = write(2, "):\n", 3);
    (void)ignored;
#ifdef __GLIBC__
    void *frames[48];
    const int count = backtrace(frames, 48);
    backtrace_symbols_fd(frames, count, 2);
#endif
    g_stack_done.fetch_add(1);
    errno = saved;
}

void report_threads(std::uint64_t frame, int stalled_seconds) {
    std::fprintf(stderr, "[watchdog] no new frame for %d s (stuck at frame %llu); the stack of every thread, as addresses in ps2run (addr2line -f -C -e ps2run <address>):\n", stalled_seconds,
                 static_cast<unsigned long long>(frame));
    {
        const ps2::hitch::PresentStage &stage = ps2::hitch::present_stage();
        const char *where = stage.name.load(std::memory_order_acquire);
        if (where)
            std::fprintf(stderr, "[watchdog] the window thread has been in \"%s\" for %.1f s\n", where,
                         static_cast<double>(ps2::hitch::now_ns() - stage.since_ns.load(std::memory_order_relaxed)) / 1e9);
        else
            std::fprintf(stderr, "[watchdog] the window thread is not in the hand-over of a picture to the screen\n");
        const char *loop = g_window_stage.load(std::memory_order_acquire);
        if (loop)
            std::fprintf(stderr, "[watchdog] the window thread's loop has been in \"%s\" for %.1f s\n", loop,
                         static_cast<double>(ps2::hitch::now_ns() - g_window_stage_since_ns.load(std::memory_order_relaxed)) / 1e9);
        if (g_card.state.load() == 1) std::fprintf(stderr, "[watchdog] the key card is open (its box runs on a thread of its own)\n");
    }
    std::fflush(stderr);
    const pid_t self = getpid();
    std::error_code error;
    for (const auto &entry : std::filesystem::directory_iterator("/proc/self/task", error)) {
        const long tid = std::strtol(entry.path().filename().string().c_str(), nullptr, 10);
        if (tid <= 0 || tid == syscall(SYS_gettid)) continue;
        const int before = g_stack_done.load();
        if (syscall(SYS_tgkill, self, tid, SIGUSR2) != 0) continue;
        for (int waited = 0; g_stack_done.load() == before && waited < 500; ++waited) std::this_thread::sleep_for(std::chrono::milliseconds(2));
        if (g_stack_done.load() == before) std::fprintf(stderr, "[watchdog] thread %ld did not answer in 1 s (blocked inside the kernel)\n", tid);
    }
}

void watchdog() {
    ps2::crash::enter_thread(ps2::crash::Thread::Watchdog);
    std::signal(SIGUSR2, on_stack_request);
#ifdef __GLIBC__
    void *warm[2];
    backtrace(warm, 2);  // loads the unwinder now, not inside the handler
#endif
    std::uint64_t seen = ps2::frames_run();
    auto since = std::chrono::steady_clock::now();
    bool reported = false;
    for (;;) {
        std::this_thread::sleep_for(std::chrono::seconds(1));
        const std::uint64_t frame = ps2::frames_run();
        const auto now = std::chrono::steady_clock::now();
        const int stalled = static_cast<int>(std::chrono::duration_cast<std::chrono::seconds>(now - since).count());
        if (g_menu_hold.load()) since = now;  // the game waits for the quick menu: no stall
        if (frame != seen) {
            if (reported) std::fprintf(stderr, "[watchdog] the game runs again at frame %llu after %d s\n", static_cast<unsigned long long>(frame), stalled);
            seen = frame;
            since = now;
            reported = false;
        } else if (!reported && stalled >= kWatchdogSeconds) {
            reported = true;
            report_threads(frame, stalled);
        }
    }
}
}  // namespace
#endif

int run_window(const std::function<int()> &emulate) {
#ifdef _WIN32
    // The graphics start compiles the shaders: about 4 s with DXC on the test laptop (7 s without an answer from the window), 37 s with FXC
    // on a weak PC (Tekken 5's log). Windows marks a window "not responding" after 5 s, so it runs as the cache loading does
    // (while_window_answers). The live resolution switch, the same kind of work, gets the same through while_busy (system.hpp). wgpu's
    // device, queue and pipelines may be made on any thread; the surface is made and set up below (attach_gpu), on this thread as before.
    // Only on Windows: the other systems keep their path as it was.
    while_window_answers([] { ps2::init_graphics(); });
    ps2::g_options.while_busy = while_window_answers;
#else
    ps2::init_graphics();
#endif
    g_gpu_present = attach_gpu();
    g_other_renderer = ps2::gs::backend_on();
    if (g_other_renderer) g_scale_now = g_scale_next = static_cast<int>(ps2::video_scale());  // PS2_SCALE can say more than the painter's 4
    std::fprintf(stderr, "[window] %s\n", !g_gpu_present ? "presenting through SDL" : ps2::gs::backend_on() ? "presented by PCSX2's renderer" : "presenting through WebGPU");
    if (g_other_renderer && ps2::gs::backend_automatic()) {  // said once, in the title bar, for as long as the start note
        g_notice_text = "No graphics chip for the classic renderer here: PCSX2's draws. F1 = menu";
        g_notice_until = SDL_GetTicks() + 30000;
        refresh_title();
    }
    if (!g_gpu_present && !create_renderer()) return 1;
    // the controller at the start, for "automatique": the first one plugged in, else the keyboard; the keys for the keyboard's icons
    for (int i = 0; i < SDL_NumJoysticks(); ++i)
        if (SDL_IsGameController(i)) {
            if (SDL_GameController *pad = SDL_GameControllerOpen(i)) ps2::lyoko::g_pad_used = style_of(pad), SDL_GameControllerClose(pad);
            break;
        }
    note_pad_keys();
    const bool threads = !std::getenv("PS2_ONE_THREAD") && !std::getenv("PS2_TIME") && ps2::g_options.frames_dir.empty();
    if (!threads) {
        ps2::g_options.on_vblank = on_vblank;
        // The game runs on this thread, so while it waits for a live translation (15 to 35 s) it must still take the window's messages, or
        // Windows marks the window "not responding" and ends the program when it is clicked (ee_live.cpp, while_pumping).
        ps2::g_options.keep_alive = [] { poll(); };
        const int result = emulate();
        ps2::gs::close_backend();  // before its window and the libraries under it go, as in the branch with threads below
        finish_audio();
#ifdef __APPLE__
        destroy_metal_view();
#endif
        return result;
    }
    ps2::g_options.on_vblank = [] {
        const auto t0 = WaitLog::Clock::now();
        ps2::post_present();
        const auto t1 = WaitLog::Clock::now();
        pace();
        hold_for_menu();
        if (ps2::hitch::on()) {  // PS2_HITCH_LOG=<ms>: a frame of the emulation thread that took long, and what it waited for (docs/hitches.md)
            static auto last = WaitLog::Clock::now();
            static double last_cpu = ps2::hitch::thread_cpu_ms();
            const auto now = WaitLog::Clock::now();
            const double frame_ms = std::chrono::duration<double, std::milli>(now - last).count(), cpu = ps2::hitch::thread_cpu_ms();
            if (frame_ms > ps2::hitch::threshold_ms())
                std::fprintf(stderr, "[hitch] frame %llu took %.1f ms: waited for the window thread %.1f ms, for the sound %.1f ms; the emulation thread itself used %.1f ms of CPU; sound queued %.0f ms\n",
                             static_cast<unsigned long long>(ps2::frames_run()), frame_ms, std::chrono::duration<double, std::milli>(t1 - t0).count(), WaitLog::ms(t1), cpu - last_cpu, queued_ms());
            last = now;
            last_cpu = cpu;
        }
        if (frame_log().file)
            frame_log().frame(std::chrono::duration<double, std::milli>(t1 - t0).count(), WaitLog::ms(t1), queued_ms());
        if (waits().on) {
            waits().post += std::chrono::duration<double, std::milli>(t1 - t0).count();
            waits().sound += WaitLog::ms(t1);
            waits().emulation_frame();
        }
    };
    ps2::start_render_thread();
    if (!std::getenv("PS2_NO_VU_THREAD")) {
        ps2::start_vu_thread();
        std::thread(ps2::run_vu_thread).detach();
    }
#ifdef __linux__
    if (!std::getenv("PS2_NO_WATCHDOG")) std::thread(watchdog).detach();
#endif
    std::atomic<bool> done{false};
    int result = 0;
    ps2::host::BigStackThread emulation([&] {
        result = emulate();
        done.store(true);
        ps2::wake_render_thread();
    });
    const std::function<void(const std::uint32_t *, std::uint32_t, std::uint32_t)> copy = show_pixels, none;
    while (!done.load()) {
        if (ps2::hitch::on()) {  // PS2_HITCH_LOG=<ms>: the window's own event handling
            const auto p0 = WaitLog::Clock::now();
            poll();
            const double p_ms = WaitLog::ms(p0);
            if (p_ms > ps2::hitch::threshold_ms() / 3) std::fprintf(stderr, "[hitch] window event polling took %.1f ms (around frame %llu)\n", p_ms, static_cast<unsigned long long>(ps2::frames_run()));
        } else {
            poll();
        }
        window_stage("drawing the pictures of the emulation (render_pending)");
        if (!waits().on) {
            if (ps2::render_pending(g_gpu_present, g_gpu_present ? none : copy, show_speed, 8.0) == ps2::Rendered::idle) {
                window_stage("waiting for the emulation to post work (wait_render_work)");
                ps2::wait_render_work(4);
            }
            continue;
        }
        const auto t0 = WaitLog::Clock::now();
        const bool idle = ps2::render_pending(g_gpu_present, g_gpu_present ? none : copy, show_speed, 8.0) == ps2::Rendered::idle;
        const auto t1 = WaitLog::Clock::now();
        if (idle) {
            window_stage("waiting for the emulation to post work (wait_render_work)");
            ps2::wait_render_work(4);
        }
        waits().working.store(waits().working.load() + std::chrono::duration<double, std::milli>(t1 - t0).count());
        if (idle) waits().idle.store(waits().idle.load() + WaitLog::ms(t1));
    }
    emulation.join();
    ps2::flush_memory_card();  // the save first: whatever happens below, it is written
    // A closing that does not end (a player's Mac stayed on the spinning wheel after the last line of the log, the window frozen until forced
    // to quit): the program ends anyway after a few seconds, the card and the log being written already. Each step is in the log.
    std::thread([result] {
        std::this_thread::sleep_for(std::chrono::seconds(4));
        std::fprintf(stderr, "[exit] the closing did not end in 4 s: the program ends without it\n");
        std::fflush(nullptr);
        std::_Exit(result);
    }).detach();
    std::fprintf(stderr, "[exit] closing the renderer\n");
    ps2::gs::close_backend();
    std::fprintf(stderr, "[exit] closing the sound\n");
    finish_audio();
#ifdef __APPLE__
    std::fprintf(stderr, "[exit] closing the Metal view\n");
    std::fflush(stderr);
    destroy_metal_view();
#endif
    std::fprintf(stderr, "[exit] closing the window\n");
    std::fflush(stderr);
    if (g_card.state.load() == 0) SDL_Quit();  // a key card still open is on a thread inside SDL: the program ends without taking SDL down under it
    if (ps2::g_options.on_exit) ps2::g_options.on_exit();  // the host's log copy hands over the last lines before the process ends
    std::fflush(nullptr);
    std::_Exit(result);
}
