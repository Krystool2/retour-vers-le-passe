#include "ps2/lyoko.hpp"
namespace ps2::kernel {
std::uint32_t call_game(Cpu &c, std::uint32_t address, std::uint32_t a0, std::uint32_t a1);
}

#include <algorithm>
#include <array>
#include <cmath>
#include <unordered_map>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cctype>
#include <chrono>

#include "ps2/cpu.hpp"
#include "ps2/film.hpp"
#include "ps2/memory.hpp"
#include "ps2/os.hpp"
#include "ps2/system.hpp"
#include "ps2/debug_flags.hpp"

namespace ps2::lyoko {

Settings g_settings;

namespace {

// Where the game keeps things (SLES_551.72).
constexpr std::uint32_t kCameraStart = 0x489780, kCameraDone = 0x489988,
                        kVideoSound = 0x49D9A0;  // the film player is about to ask for its sound track: a2 is the number  // the camera update: its first instruction, and right after it
constexpr std::uint32_t kCamera = 0x5BC28C;                               // position (16.16) at +8, axes (3 x 3, 4.12) at +0x28, focal at +0x58
constexpr std::uint32_t kView = 0x5BC124;                                 // height / width factor at +0xC, near at +0x10, far at +0x14
constexpr std::uint32_t kHero = 0x600274;                                 // where the character is (16.16)
constexpr std::uint32_t kOffset = 0x600280;                               // from the character to the camera (16.16)
constexpr std::uint32_t kLook = 0x60028C;                                 // from the character to the point the camera looks at (16.16)
constexpr std::uint32_t kFollow = 0x5DE0B8, kFollowing = 0x488D70;        // what places the camera, and its value while it follows the character
constexpr std::uint32_t kStaged = 0x5DE090, kFollows = 0x5DE0A8;          // the game's two cameras, the staged one (a monster appears, a talk) and the one that follows; 4 in the flags: it is shown
constexpr std::uint32_t kChoose = 0x4A332C;                               // the character wheel reads the buttons held (a0)
constexpr std::uint32_t kLogic = 0x48DCF0;                                // the game begins the next picture: first its characters and objects, the camera last
constexpr std::uint32_t kFilmDecoded = 0x49DB8C, kFilmSent = 0x49DBA0;    // the film player has read its next picture; it sends the picture it has
constexpr std::uint32_t kDirection = 0x4A3350;                            // ... and then the direction (a0)
constexpr std::uint32_t kMissions = 0x518E94;
// The school, the factory and Jeremy's computer: the list of places to go (count at +636, the chosen one at +640, the view's turn at
// +644, each place at +120 + 8 i: a box of its own, or a group of pictures whose first shown one is its box), and the moment the
// game has turned its view for the picture to come (after it, and before the picture is drawn, the window's choice is written over)
constexpr std::uint32_t kSpots = 0x6002E0;
// The game's own pointer for those places, the one the Wii version moves with the remote: -1..1 across the picture at +204 and +208
// of the object at gp-31468; the game turns its view when it nears an edge, and here it is read to place the cursor (at this
// moment the window's pointer is written in)
constexpr std::uint32_t kPointerRead = 0x4C6DE8;
// The characters: each one is placed at each frame (the character in r4): its orientation, 3 x 3 in 4.12 stored by columns at
// +20, and where it is, 16.16 at +40, become what is drawn. The one the player moves is where kHero says.
constexpr std::uint32_t kCharacterPlace = 0x436B00;
// The game's lock: at each frame it picks one of the points it can lock, records of 64 bytes from kLockPoints (where the point is,
// 16.16, at +24); at kLockPicked its index is in r19, -1 for none.
// At kLockPick r19 holds the one it keeps from before (-1 for none: it then looks for the nearest to the hero's front).
// A shot's flight: each frame the game adds its step (16.16, x in r17, y in r16, z in r21) to the position of the shot (r19)
// at one of these, the ways a shot goes (Odd's arrows, Aelita's fields, ...).
// Odd's shot, from his shooting animation (0x4AED00; it returns at once when the flag 16 of the word at [[[a0 + 20] + 68] + 408] is
// set), and where it comes back to (0x524718). The kinds of character (+0x98) the heroes are made of, by the word they start with.
constexpr std::uint32_t kOddShoots = 0x4AED00, kOddShot = 0x524718;
// The factory, as it starts: the game plays its way in and Jeremy's talk when the place before was the school (1); a patch makes it
// the loading (16) that comes between them, and that loading also comes back from Lyoko: there, the place is hidden from that test
// (0x4F4064 reads it, the test's two ways go on at 0x4F4094 and 0x4F40BC, where it comes back).
constexpr std::uint32_t kFactoryTest = 0x4F4064, kFactoryTalk = 0x4F4094, kFactoryNoTalk = 0x4F40BC;
constexpr std::uint32_t kOddKind = 0x200001A, kAelitaKind = 0x2000018, kYumiKind = 0x2000017;  // the first word of each one's kind
constexpr std::uint32_t kShotSteps[] = {0x4C4E20, 0x4C4EC0, 0x4C4FEC, 0x4C5100, 0x4C51B4, 0x4C5280};
constexpr std::uint32_t kLockPick = 0x439148, kLockPicked = 0x439248, kLockPoints = 0x588F60;
// Which points can be locked (the list from kLockPoints, made at each frame): among other tests, only what is in front of the hero,
// a cone whose width is given at 0x438DD4 (f0 + f1, in f12, for the test at 0x438780: kept when below it). While the mouse aims,
// what is behind him can be locked too: the pointer, not his front, says what is aimed at.
constexpr std::uint32_t kLockFront = 0x438DD4;
// The drawing lists: 13 kinds, each two buffers (one being drawn, one being filled) from the heap, sized at the game's start from
// 0x5BC0C0.. (0x463670 sets them one by one through 0x463520, a0 the kind, a1 the size). The game never checks that a frame's list
// fits: kind 5 (32 KB) overflows with many effects at once (16:9 shows more of them), writes over the heap's next block and the game
// freezes at its next film, walking a broken heap (0x451550). Kind 5 is given 128 KB here (0x4636CC, as it is set).
constexpr std::uint32_t kListSize5 = 0x4636CC, kListSize5Bytes = 0x20000;
constexpr std::uint32_t kHoloCamera = 0x518308;  // the supercomputer's map: its camera is set (0x5180..), before what is placed by it
// The loading's picture: while the game loads it draws the kankrelat in its blue box at the bottom right (from another thread: the
// game's own frames stop), over the picture made the one shown (gp-0x7528), if any. Before a film that leads to the next level the
// PS2 has none there: the level stays on the screen, still, under the kankrelat. The Wii shows the next level's loading picture
// there, the one the level's table gives: [0x5F0030] the table, +0x14C the line in it, lines of 80 bytes with the picture's name at
// +0x18 (DATA\LOADING\<name>.BKG, the same pictures as the Wii's). The window shows it then (loading_still).
std::atomic<std::uint32_t> g_frames_seen{0};
constexpr float kLockReach = 0.06f;  // how near the pointer a point is under it, in heights of the picture

// Where a point of the world (16.16) is on the picture (0 to 1 across and down), as the game places it: false when behind the camera
// or off the picture.
bool on_picture(std::uint32_t at, float &x, float &y);
std::atomic<bool> g_pointer_on{false};
std::atomic<bool> g_holo_far{false};  // the map seen from further (the mouse)
std::atomic<float> g_holo_rise{0.0f};  // and raised or lowered (units a second) by the pointer at the top or the bottom
std::atomic<float> g_holo_spin{0.0f};  // and turned (radians a second) by the stick or the pointer at a side
std::atomic<bool> g_holo_still{false};  // the pointer on a territory: the map stops going round by itself
constexpr double kHoloDrift = 0.0;       // radians a second: the map going round by itself (on Wii it does; here it stays, the player asked: else the pointer chases the spheres)
std::atomic<float> g_pointer_x{0.5f}, g_pointer_y{0.5f};
std::atomic<bool> g_hero_aim{false};
std::atomic<bool> g_no_hero{false};  // the level's frames go on with no character at the camera's point: the digital sea
int g_near_hero = 0;                 // characters placed near the camera's point since the last frame
std::atomic<float> g_hero_aim_x{0.0f}, g_hero_aim_aspect{4.0f / 3.0f};
std::atomic<float> g_aim_px{0.5f}, g_aim_py{0.5f};
std::atomic<bool> g_aim_hit{false}, g_aim_holding{false};
std::int32_t g_lock_kept = -1;
float g_hero_heading = 0;
std::uint32_t g_hero_entity = 0;  // the hero last found where the camera's point is
// the point of the world the mouse aims at (as on Wii: under the pointer), and the frame it was found in; the game's frames
float g_aim_world[3] = {}, g_aim_target[3] = {};
// the points the pointer went over while the shot is held: where they are in the world (the game's list of points is made again
// each frame, in another order: by their index another enemy would be taken for one of them)
std::vector<std::array<float, 3>> g_chosen;
// Odd's shots while the mouse aims: shooting allowed while the left button is held, or until g_fire_until after it was pressed; the
// word set for the game to skip one, to put back
std::atomic<bool> g_fire_held{false};
std::atomic<std::uint32_t> g_fire_until{0};
std::uint32_t g_skip_at = 0, g_skip_was = 0;
// the ray from the camera through the pointer, and how far along it the ground is (-1: it does not meet the ground)
float g_aim_from[3] = {}, g_aim_way[3] = {}, g_aim_ground = -1.0f;
std::uint32_t g_aim_target_frame = 0;
std::uint32_t g_aim_world_frame = 0, g_frame = 0;
// the shots seen at the last frames (the frame each one last went a step), to tell a new one
std::unordered_map<std::uint32_t, std::uint32_t> g_last_step;
// how many characters stand where the hero is, in the last frame: more than one in a vehicle (the Navskid and its riders)
std::uint32_t g_at_hero = 0;
std::atomic<bool> g_in_vehicle{false}, g_in_sea{false};
bool g_hero_turning = false;

                             // the map's list of missions reads left and right (v1)
// The picture is drawn in layers, and each has a copy of the camera and of the view: 0 the world, 1 and 2 what lies over it (a character
// that dissolves or is doubled, signs), 3 and 4 the flat ones.
constexpr std::uint32_t kLayers = 3, kCameraStep = 0x5C, kViewStep = 0x24;
constexpr std::uint32_t kSize = kLayers * kCameraStep, kViewSize = kLayers * kViewStep;

constexpr std::uint16_t kL3 = 1u << 1, kR3 = 1u << 2, kUp = 1u << 4, kRight = 1u << 5, kDown = 1u << 6, kLeft = 1u << 7, kL2 = 1u << 8, kR2 = 1u << 9,
                        kL1 = 1u << 10, kR1 = 1u << 11;
constexpr std::uint16_t kDpad = kUp | kRight | kDown | kLeft;

struct V {
    double x = 0, y = 0, z = 0;
};
V operator+(V a, V b) { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
V operator-(V a, V b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
V operator*(V a, double k) { return {a.x * k, a.y * k, a.z * k}; }
double dot(V a, V b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
double length(V a) { return std::sqrt(dot(a, a)); }
V cross(V a, V b) { return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x}; }

struct Camera {
    V at, right, up, back;  // it looks along -back
};

std::uint8_t g_saved[kSize], g_saved_view[kViewSize];
bool g_have_saved = false;
bool g_level = false;
// The camera the right stick holds. The game computes its own all the time (where it is, it turns by itself); while the player holds
// his, the game is given his offset from the character for the length of its camera update only, and gets its own back afterwards. So
// the two never pull at each other, and going back to the game's camera is a turn, not a jump.
bool g_mine = false;
int g_ease = 0;                          // frames left of the slide from the player's camera to the game's
bool g_let_go = false;                   // the game took the camera back in this update
double g_ease_yaw = 0, g_ease_pitch = 0, g_ease_look_yaw = 0, g_ease_look_pitch = 0, g_ease_far = 0;
constexpr int kEase = 36;
int g_back = 0;                          // frames left of the turn back to the game's camera
double g_yaw = 0, g_pitch = 0, g_far_from = 4, g_low = -0.08, g_high = 1.2;  // the tilt stays between the last two
V g_last_hero;
std::int32_t g_offset[3] = {};
bool g_have_offset = false;
double g_free_yaw = 0, g_free_pitch = 0;
V g_free_at;
bool g_was_free = false;
int g_hold = 0;                          // frames the D-pad's R1 is still held
std::uint16_t g_hold_direction = 0;
bool g_toggle_down = false;
// the sticks as the player holds them, -1 to 1 (emulation thread only, like all of this)
double g_rx = 0, g_ry = 0, g_lx = 0, g_ly = 0, g_lift = 0;
bool g_fast = false;
std::string g_path;

double stick(std::uint8_t v) {
    const double x = (static_cast<int>(v) - 128) / 127.0, a = std::abs(x);
    if (a < 0.18) return 0;
    return std::copysign(std::min(1.0, (a - 0.18) / 0.8), x);
}

template <typename T> T get(std::uint32_t a) {
    T v;
    std::memcpy(&v, g_ram + a, sizeof v);
    return v;
}
template <typename T> void put(std::uint32_t a, T v) { std::memcpy(g_ram + a, &v, sizeof v); }

Camera read_camera() {
    Camera c;
    const auto pos = [](int i) { return get<std::int32_t>(kCamera + 8 + 4 * i) / 65536.0; };
    const auto m = [](int row, int col) { return get<std::int16_t>(kCamera + 0x28 + 2 * (row * 3 + col)) / 4096.0; };
    c.at = {pos(0), pos(1), pos(2)};
    c.right = {m(0, 0), m(1, 0), m(2, 0)};
    c.up = {m(0, 1), m(1, 1), m(2, 1)};
    c.back = {m(0, 2), m(1, 2), m(2, 2)};
    return c;
}

void write_camera(const Camera &c) {
    const double p[3] = {c.at.x, c.at.y, c.at.z};
    const V *axes[3] = {&c.right, &c.up, &c.back};
    for (int i = 0; i < 3; ++i) put(kCamera + 8 + 4 * i, static_cast<std::int32_t>(std::lround(std::clamp(p[i], -32000.0, 32000.0) * 65536.0)));
    for (int col = 0; col < 3; ++col) {
        const double v[3] = {axes[col]->x, axes[col]->y, axes[col]->z};
        for (int row = 0; row < 3; ++row)
            put(kCamera + 0x28 + 2 * (row * 3 + col), static_cast<std::int16_t>(std::clamp(std::lround(v[row] * 4096.0), -32767l, 32767l)));
    }
}

// yaw about the world's vertical; pitch up is positive
Camera facing(double yaw, double pitch, V at) {
    Camera c;
    c.at = at;
    c.back = {std::sin(yaw) * std::cos(pitch), -std::sin(pitch), std::cos(yaw) * std::cos(pitch)};
    c.right = {std::cos(yaw), 0, -std::sin(yaw)};
    c.up = cross(c.back, c.right);
    return c;
}
double yaw_of(const Camera &c) { return std::atan2(c.back.x, c.back.z); }
double pitch_of(const Camera &c) { return -std::asin(std::clamp(c.back.y, -1.0, 1.0)); }

V fixed3(std::uint32_t a) { return {get<std::int32_t>(a) / 65536.0, get<std::int32_t>(a + 4) / 65536.0, get<std::int32_t>(a + 8) / 65536.0}; }
double turn(double a) { return std::remainder(a, 6.283185307179586); }

// Before the game places its camera: the player's offset in place of the game's.
void hold_camera() {
    // The staged camera takes over for a while; the player's would not be seen, and would jump back in when it ends
    const bool staged = (get<std::uint32_t>(kStaged) & 4) || !(get<std::uint32_t>(kFollows) & 4);
    const bool follows = get<std::uint32_t>(kFollow) == kFollowing && !staged;
    const V hero = fixed3(kHero), look = fixed3(kLook), own = fixed3(kOffset) - look;
    const double distance = length(own);
    const bool jumped = length(hero - g_last_hero) > 4;  // another character, another place, or the game shows something else
    g_last_hero = hero;
    // while the mouse aims the camera stays where it was (as on Wii): the hero turns toward the pointer, the picture does not turn with
    // him (else what is aimed at would slide away from under the pointer); the pointer near an edge of the picture turns it
    static bool aim_took = false;
    const bool aiming = g_hero_aim.load() && !g_in_vehicle.load();
    if (!aiming && aim_took) {
        aim_took = false;
        if (g_mine && !g_back) g_back = 20;
    }
    if (!g_level || !follows || (!g_settings.stick_camera.load() && !aiming && !g_mine) || g_settings.free_camera.load() || distance < 0.5 || distance > 40 || jumped) {
        aim_took = false;
        g_let_go = g_mine && !jumped;
        if (jumped) g_ease = 0;
        g_mine = false;
        g_back = 0;
        return;
    }
    const double own_yaw = std::atan2(own.x, own.z), own_pitch = std::asin(std::clamp(own.y / distance, -1.0, 1.0));
    if (!g_mine) {
        if (g_rx == 0 && g_ry == 0 && !aiming) return;
        aim_took = g_rx == 0 && g_ry == 0;
        g_mine = true;  // from exactly where the camera shown is
        g_ease = 0;
        g_back = 0;
        g_yaw = own_yaw;
        g_pitch = own_pitch;
        g_far_from = distance;
        g_low = std::min(-0.08, own_pitch);
        g_high = std::max(1.2, own_pitch);
    }
    if (g_rx != 0 || g_ry != 0 || aiming) g_back = 0;
    if (aiming) {
        const float px = g_aim_px.load(), edge = 0.1f;
        const double ex = px < edge ? -(edge - px) / edge : px > 1 - edge ? (px - (1 - edge)) / edge : 0.0;
        g_yaw = turn(g_yaw - ex * std::abs(ex) * 0.0085 * 2.5);
    }
    const double step = 0.0085 * g_settings.speed.load();
    if (g_back > 0) {
        const double part = 1.0 / g_back;
        g_yaw += turn(own_yaw - g_yaw) * part;
        g_pitch += (own_pitch - g_pitch) * part;
        g_far_from += (distance - g_far_from) * part;
        if (--g_back == 0) {
            g_mine = false;
            return;
        }
    } else {
        // small tilts turn slowly: the square keeps the sign
        g_yaw = turn(g_yaw - g_rx * std::abs(g_rx) * step);
        g_pitch = std::clamp(g_pitch + g_ry * std::abs(g_ry) * step * 0.65 * (g_settings.invert_y.load() ? -1 : 1), g_low, g_high);
        g_far_from += (std::clamp(distance, 3.0, 8.0) - g_far_from) * 0.03;
    }
    const V mine = look + V{std::sin(g_yaw) * std::cos(g_pitch), std::sin(g_pitch), std::cos(g_yaw) * std::cos(g_pitch)} * g_far_from;
    const double m[3] = {mine.x, mine.y, mine.z};
    for (int i = 0; i < 3; ++i) {
        g_offset[i] = get<std::int32_t>(kOffset + 4 * i);
        put(kOffset + 4 * i, static_cast<std::int32_t>(std::lround(m[i] * 65536.0)));
    }
    g_have_offset = true;
}

void release_camera() {
    if (g_have_offset)
        for (int i = 0; i < 3; ++i) put(kOffset + 4 * i, g_offset[i]);
    g_have_offset = false;
}

struct Around {
    double yaw, pitch, far;
};
Around around(V pivot, V at) {
    const V d = at - pivot;
    const double far = std::max(0.01, length(d));
    return {std::atan2(d.x, d.z), std::asin(std::clamp(d.y / far, -1.0, 1.0)), far};
}

// The game takes its camera back: the picture slides there instead of cutting.
void slide(const Camera &game) {
    static Camera shown;
    static bool have_shown = false;
    const V pivot = fixed3(kHero) + fixed3(kLook);
    Camera c = game;
    if (g_let_go && have_shown) {
        const Around was = around(pivot, shown.at), now = around(pivot, game.at);
        g_ease_yaw = turn(was.yaw - now.yaw);
        g_ease_pitch = was.pitch - now.pitch;
        g_ease_far = was.far - now.far;
        g_ease_look_yaw = turn(yaw_of(shown) - yaw_of(game));
        g_ease_look_pitch = pitch_of(shown) - pitch_of(game);
        g_ease = kEase;
    }
    g_let_go = false;
    if (g_ease > 0) {
        const double t = static_cast<double>(g_ease--) / kEase, k = t * t * (3 - 2 * t);
        const Around now = around(pivot, game.at);
        const double yaw = now.yaw + g_ease_yaw * k, pitch = std::clamp(now.pitch + g_ease_pitch * k, -1.5, 1.5), far = std::max(0.3, now.far + g_ease_far * k);
        c = facing(yaw_of(game) + g_ease_look_yaw * k, std::clamp(pitch_of(game) + g_ease_look_pitch * k, -1.5, 1.5),
                   pivot + V{std::sin(yaw) * std::cos(pitch), std::sin(pitch), std::cos(yaw) * std::cos(pitch)} * far);
        write_camera(c);
    }
    shown = c;
    have_shown = true;
}

void apply() {
    const Camera game = read_camera();
    const float far_plane = get<float>(kView + 0x14), focal = get<float>(kCamera + 0x58);
    // a menu draws with axes that are exactly the world's and stands at 0; the levels have a real camera
    g_level = far_plane > 500.f && std::abs(length(game.back) - 1) < 0.05 && !(game.at.x == 0 && game.at.y == 0 && game.at.z == 0);
    if (ps2::dbg::camera) {
        static std::uint64_t n = 0;
        if (n++ % 60 == 0) std::fprintf(stderr, "[camdbg] place %u far %.1f focal %.3f view %.3f at %.2f %.2f %.2f level %d\n", place(), far_plane, focal, get<float>(kView + 0xC), game.at.x, game.at.y, game.at.z, g_level);
    }
    if (!g_level) {
        g_mine = false;
        g_was_free = false;
        return;
    }
    const double step = 0.0105 * g_settings.speed.load(), y_sign = g_settings.invert_y.load() ? -1 : 1;
    if (g_settings.free_camera.load()) {
        if (!g_was_free) {
            const Camera &now = game;
            g_free_at = now.at;
            g_free_yaw = yaw_of(now);
            g_free_pitch = pitch_of(now);
            g_was_free = true;
        }
        g_free_yaw -= g_rx * step;
        g_free_pitch = std::clamp(g_free_pitch - g_ry * step * 0.75 * y_sign, -1.5, 1.5);
        Camera c = facing(g_free_yaw, g_free_pitch, g_free_at);
        const double move = g_fast ? 1.2 : 0.3;
        g_free_at = g_free_at + c.back * (g_ly * move) + c.right * (g_lx * move) + V{0, g_lift * move, 0};
        c.at = g_free_at;
        write_camera(c);
    } else {
        g_was_free = false;
        slide(game);
    }
    if (g_options.widescreen) {  // a wider view, not a stretched one: what the 16:9 picture shows more of is at its sides
        put(kCamera + 0x58, focal * 0.75f);
        put(kView + 0xC, get<float>(kView + 0xC) * (4.0f / 3.0f));
    }
    static constexpr float kFar[] = {1.f, 1.5f, 2.f, 4.f};
    static const char *forced = std::getenv("LYO_VIEW");
    const int view = std::clamp(forced ? std::atoi(forced) : g_settings.view.load(), 0, 3);
    if (view) put(kView + 0x14, far_plane * kFar[view]);
}

// The game's codes (the table at 0x56E9B4: nine of six buttons, typed in its pause menu or Jeremy's OS). Its routine 0x537E50 (a0 the
// object 0x62B140, a1 the code's bit) does what the code does and notes the bit at +0x22C8 (0x62D408). The lasting ones are read there.
constexpr std::uint32_t kCheatObject = 0x62B140, kCheatBits = 0x62D408, kCheatDo = 0x537E50, kCheatCheck = 0x537F80, kLayout = 0x5EFFD8;
constexpr std::uint32_t kLasting = 0x1 | 0x80 | 0x100;
std::atomic<std::uint32_t> g_cheat_once{0};  // codes given once that wait for the game
std::atomic<int> g_layout{-1};               // the button layout to put (0 A, 1 B)

void cheats_now(Cpu &c) {
    const std::uint32_t once = g_cheat_once.exchange(0);
    for (std::uint32_t bit = 1; bit <= 0x10; bit <<= 1) {
        if (!(once & bit)) continue;
        put<std::uint32_t>(kCheatBits, get<std::uint32_t>(kCheatBits) & ~bit);  // so that the routine does it again
        kernel::call_game(c, kCheatDo, kCheatObject, bit);
        std::fprintf(stderr, "[lyoko] code 0x%X done\n", bit);
    }
}

// The transition films (the factory, Jeremy's computer, in and out) play over the loading, as on Wii, instead of a black screen before
// them. Places (0x5F0C60, the next at 0x5F0C64): 1 the school, 4 Jeremy's computer, 7 the factory, 12 leaving, 16 loading. The game's own
// call of the same film (0x540910, a1 its number) is skipped: going in it comes after the loading, going out before it.
constexpr std::uint32_t kPlayFilm = 0x540910;
int g_skip_film = -1;          // the game's number of the film shown over the loading, going in
bool g_film_over = false;      // one of ours is shown or about to be
std::uint32_t g_from = 0;      // the last place before the loading
bool g_entry_shown = false;    // this loading has had its film going in (a XANA attack's way to the factory asks twice)

std::string transition(int number) {
    const bool sixty = get<std::uint32_t>(0x5BC038) & 8;  // the 60 Hz mode plays the films made for it
    static const char *const kNames[10] = {"", "", "", "", "V95", "V96", "", "", "V97", "V98"};
    return std::string("VIDEO\\TRANS\\") + kNames[number] + (sixty ? "" : "_PAL") + ".PSS";
}

void films_over_loading() {
    static std::uint32_t was = 0;
    std::uint32_t &from = g_from;
    const std::uint32_t now = get<std::uint32_t>(0x5F0C60), next = get<std::uint32_t>(0x5F0C64);
    if (now != was && ps2::dbg::debug) std::fprintf(stderr, "[place] frame %llu: %u -> %u (next %u)\n", static_cast<unsigned long long>(frame_count()), was, now, next);
    if (now == 16 && was != 16 && from == 1 && (next == 7 || next == 4) && g_skip_film < 0) {
        const int number = next == 7 ? 8 : 4;
        if (film::overlay_start(transition(number))) {
            g_skip_film = number;
            g_entry_shown = true;
            g_film_over = true;
        }
    }
    if (now != 12 && now != 16) {
        from = now;
        g_entry_shown = false;
    }
    was = now;
    // the place is there: the game waits for the end of the film (the window shows it meanwhile)
    if (g_film_over && now != 12 && now != 16 && now != 0 && !(g_skip_film >= 0 && now == 1)) {
        if (film::overlay_playing()) film::overlay_wait();
        g_film_over = false;
    }
}

bool on_picture(std::uint32_t at, float &x, float &y) {
    float d[3], v[3];
    for (int i = 0; i < 3; ++i) d[i] = (get<std::int32_t>(at + 4 * i) - get<std::int32_t>(kCamera + 8 + 4 * i)) / 65536.0f;
    for (int i = 0; i < 3; ++i) {
        v[i] = 0;
        for (int j = 0; j < 3; ++j) v[i] += get<std::int16_t>(kCamera + 0x28 + 2 * (j * 3 + i)) / 4096.0f * d[j];
    }
    if (v[2] > -0.1f) return false;
    const float focal = get<float>(kCamera + 0x58), tall = get<float>(kView + 0xC);
    x = 0.5f + 0.5f * focal * v[0] / -v[2];
    y = 0.5f - 0.5f * focal * tall * v[1] / -v[2];
    return x > 0.0f && x < 1.0f && y > 0.0f && y < 1.0f;
}
// Whether the game's point of that index is under the mouse's pointer.
// how near the pointer a lockable point counts as under it: kLockReach far away, more for a near one (its enemy is bigger on the
// picture, the pointer on its body is far from its middle), up to three times as much
float lock_scale(std::uint32_t at) {
    const Camera cam = read_camera();
    const V p{get<std::int32_t>(at) / 65536.0, get<std::int32_t>(at + 4) / 65536.0, get<std::int32_t>(at + 8) / 65536.0};
    const double d = length(p - cam.at);
    return static_cast<float>(std::clamp(12.0 / std::max(d, 0.1), 1.0, 3.0));
}
// how far from that point the pointer is, in reaches (under it below 1): a near enemy's body is tall on the picture, so its
// reach grows up and down (up to three times), but little to the sides (one and a half), where another enemy may stand
float lock_off(std::uint32_t at, float x, float y) {
    const float k = lock_scale(at);
    // (the point is high on its enemy, about its head: below it, down to the feet, the reach is longer)
    const float below = g_aim_py.load() > y ? std::max(k, 2.2f) : k;
    const float dx = (x - g_aim_px.load()) * g_hero_aim_aspect.load() / (kLockReach * std::min(k, 1.5f)), dy = (y - g_aim_py.load()) / (kLockReach * below);
    return std::hypot(dx, dy);
}
bool under_pointer(std::int32_t index) {
    float x = 0, y = 0;
    return index >= 0 && index < 64 && on_picture(kLockPoints + 64 * index + 24, x, y) && lock_off(kLockPoints + 64 * index + 24, x, y) < 1.0f;
}
// The points under the pointer of the game's list (count of them), nearest first in reaches (a near enemy's wider one does not hide
// a far one the pointer is right on); how many
int points_under(std::int32_t count, std::int32_t (&out)[64]) {
    float off_of[64];
    int n = 0;
    for (std::int32_t i = 0; i < count && i < 64; ++i) {
        const std::uint32_t at = kLockPoints + 64 * i;
        if (get<std::uint32_t>(at) == 0 || (get<std::int32_t>(at + 24) == 0 && get<std::int32_t>(at + 32) == 0)) continue;
        float px = 0, py = 0;
        if (!on_picture(at + 24, px, py)) continue;
        const float off = lock_off(at + 24, px, py);
        if (off >= 1.0f) continue;
        int k = n++;
        for (; k > 0 && off_of[k - 1] > off; --k) out[k] = out[k - 1], off_of[k] = off_of[k - 1];
        out[k] = i, off_of[k] = off;
    }
    return n;
}
std::uint32_t g_ranks[64];
std::int32_t g_ranks_saved = 0;
std::int32_t g_under[64];  // the points under the pointer at the game's look (kLockPick), nearest first
int g_under_count = 0;
// While the mouse aims, a shot of the hero's is sent, at its first step, toward the point aimed at, up and down too, as on Wii:
// its step (16.16 at +12 of the shot's control, r18) keeps its length and takes that way, and its orientation (3 x 3 in 4.12 by
// columns at +20, copied at +60) is turned with it, kept upright. Only the shots born near the hero, while it aims, are sent.
void step_shot(Cpu &c) {
    const std::uint32_t e = c.r[19].w[0], ctl = c.r[18].w[0];
    if (e < 0x100000 || e >= 0x2000000 - 0x360 || ctl < 0x100000 || ctl >= 0x2000000 - 0x20) return;
    const auto seen = g_last_step.find(e);
    const bool first = seen == g_last_step.end() || g_frame - seen->second > 2;
    g_last_step[e] = g_frame;
    if (g_last_step.size() > 512)
        for (auto it = g_last_step.begin(); it != g_last_step.end();) it = g_frame - it->second > 60 ? g_last_step.erase(it) : std::next(it);
    if (!first || !g_hero_entity || !g_hero_aim.load() || g_in_vehicle.load() || g_frame - g_aim_world_frame > 3) return;
    float pos[3], near = 0;
    for (int j = 0; j < 3; ++j) {
        pos[j] = get<std::int32_t>(e + 40 + 4 * j) / 65536.0f;
        const float h = pos[j] - get<std::int32_t>(g_hero_entity + 40 + 4 * j) / 65536.0f;
        near += h * h;
    }
    if (near > 6.0f * 6.0f) return;  // not the hero's
    // a shot keeps its step as it is (a character walking, here too, has its own scaled to the frame's time)
    if (c.r[17].sw[0] != get<std::int32_t>(ctl + 12) || c.r[16].sw[0] != get<std::int32_t>(ctl + 16) || c.r[21].sw[0] != get<std::int32_t>(ctl + 20)) return;
    const bool on_target = g_frame - g_aim_target_frame <= 3;
    const float st[3] = {get<std::int32_t>(ctl + 12) / 65536.0f, get<std::int32_t>(ctl + 16) / 65536.0f, get<std::int32_t>(ctl + 20) / 65536.0f};
    const float speed = std::sqrt(st[0] * st[0] + st[1] * st[1] + st[2] * st[2]);
    if (speed < 1e-3f) return;
    // Seen from the camera the shot ends on the pointer when the point it goes to is on the pointer's ray where it would end:
    // as far from where it starts as it goes (Odd's arrows about 25, Aelita's fields about 20), or the ground if nearer.
    float aimed[3];
    {
        const float reach = speed > 2.0f ? 25.0f : 20.0f;
        float oc[3], along = 0, oc2 = 0;
        for (int j = 0; j < 3; ++j) oc[j] = pos[j] - g_aim_from[j], along += oc[j] * g_aim_way[j], oc2 += oc[j] * oc[j];
        const float disc = along * along - oc2 + reach * reach;
        float t = disc > 0 ? along + std::sqrt(disc) : along;
        if (g_aim_ground > 0 && g_aim_ground < t) t = g_aim_ground;
        for (int j = 0; j < 3; ++j) aimed[j] = g_aim_from[j] + t * g_aim_way[j];
    }
    const float *goal = on_target ? g_aim_target : aimed;
    float to[3];
    for (int j = 0; j < 3; ++j) to[j] = goal[j] - pos[j];
    const float tl = std::sqrt(to[0] * to[0] + to[1] * to[1] + to[2] * to[2]);
    if (tl < 0.5f) return;
    const float f[3] = {to[0] / tl, to[1] / tl, to[2] / tl};
    const std::int32_t step[3] = {static_cast<std::int32_t>(std::lround(f[0] * speed * 65536.0f)), static_cast<std::int32_t>(std::lround(f[1] * speed * 65536.0f)),
                                  static_cast<std::int32_t>(std::lround(f[2] * speed * 65536.0f))};
    for (int j = 0; j < 3; ++j) put<std::int32_t>(ctl + 12 + 4 * j, step[j]);
    c.r[17].sd[0] = step[0], c.r[16].sd[0] = step[1], c.r[21].sd[0] = step[2];
    float r[3] = {f[2], 0.0f, -f[0]};  // up x front
    const float rl = std::hypot(r[0], r[2]);
    if (rl > 1e-3f) {
        r[0] /= rl, r[2] /= rl;
        const float u[3] = {f[1] * r[2] - f[2] * r[1], f[2] * r[0] - f[0] * r[2], f[0] * r[1] - f[1] * r[0]};  // front x right
        const auto q = [](float v) { return static_cast<std::int16_t>(std::lround(std::clamp(v, -1.0f, 1.0f) * 4096.0f)); };
        const std::int16_t m[9] = {q(r[0]), q(u[0]), q(f[0]), q(r[1]), q(u[1]), q(f[1]), q(r[2]), q(u[2]), q(f[2])};
        for (std::uint32_t at : {20u, 60u})
            for (int k = 0; k < 9; ++k) put<std::int16_t>(e + at + 2 * k, m[k]);
    }
    if (ps2::dbg::debug)
        std::fprintf(stderr, "[aim] shot %08x (kind %08x) from %.1f %.1f %.1f sent to %.1f %.1f %.1f%s, speed %.2f\n", e, get<std::uint32_t>(e + 0x98), pos[0], pos[1], pos[2],
                     goal[0], goal[1], goal[2], on_target ? " (the target)" : "", speed);
}

}  // namespace

// (g_level is set by the levels' camera: back at the school, the factory, the computers or the map no camera tells it otherwise)
bool in_level() {
    const std::uint32_t p = place();
    return g_level && !(p == 1 || p == 2 || p == 4 || p == 6 || p == 7 || p == 8);
}
std::uint32_t place() { return get<std::uint32_t>(0x5F0C60); }
int pause_selection() { return static_cast<int>(get<std::uint32_t>(0x57EC94)); }
void set_pause_selection(int line) { put<std::uint32_t>(0x57EC94, static_cast<std::uint32_t>(line)); }
// Jeremy's computer: its icons (0x602858 how many, from 0x602860 the top left of each one's frame, 16 bytes apart, picture fractions)
// and the one framed (0x602830)
int computer_icons(float xy[][2], int most) {
    if (place() != 4) return 0;
    const std::uint32_t n = get<std::uint32_t>(0x602858);
    if (n == 0 || n > 16) return 0;
    const int k = std::min<int>(static_cast<int>(n), most);
    for (int i = 0; i < k; ++i) xy[i][0] = get<float>(0x602860 + 16 * i), xy[i][1] = get<float>(0x602864 + 16 * i);
    return k;
}
// the supercomputer's map: where each territory is on the picture (0x61A740: the territories, from 1; each one's node, its place in
// the world at +0x28, 16.16), and the one picked (0x5F0DB8)
int holomap_spots(float xy[][2], int most, int &chosen, float (*world)[3]) {
    if (place() != 8) return 0;
    const auto in_ram = [](std::uint32_t a) { return a >= 0x100000 && a < 0x2000000 - 256; };
    int n = 0;
    for (int i = 1; i < most; ++i) {
        const std::uint32_t t = get<std::uint32_t>(0x61A740 + 4 * i);
        if (!in_ram(t) || !in_ram(get<std::uint32_t>(t + 0x14))) break;
        const std::uint32_t node = get<std::uint32_t>(get<std::uint32_t>(t + 0x14) + 4);
        if (!in_ram(node)) break;
        float x = -1, y = -1;
        if (!on_picture(node + 0x28, x, y)) x = y = -1;
        xy[i][0] = x, xy[i][1] = y, n = i + 1;
        if (world)
            for (int k = 0; k < 3; ++k) world[i][k] = get<std::int32_t>(node + 0x28 + 4 * k) / 65536.0f;
    }
    chosen = static_cast<int>(get<std::uint32_t>(0x5F0DB8));
    return n;
}
void holomap_far(bool on) { g_holo_far = on; }
// a territory gone into: its levels and its sheet (0x5F0CD0, the help at the bottom: 2 the map, 11 a territory's levels)
bool holomap_sheet() { return place() == 8 && get<std::uint32_t>(0x5F0CD0) == 11; }
bool holomap_title_hidden() { return g_holo_far.load() && place() == 8 && get<std::uint32_t>(0x5F0CD0) == 2; }  // (the map itself, with the mouse)
// a territory's name, as the game writes it over the map when it is picked (0x518400: its text 0x45A + 7 x (number - 1) of the game's
// texts, *(*0x57EB50 + 8), each one's words in English, French, Italian and Spanish), in the menus' plain letters
std::string holomap_name(int territory, int language) {
    if (territory < 1 || territory > 64) return {};
    const auto in_ram = [](std::uint32_t a) { return a >= 0x100000 && a < 0x2000000 - 64; };
    const std::uint32_t texts = get<std::uint32_t>(0x57EB50);
    if (!in_ram(texts)) return {};
    const std::uint32_t table = get<std::uint32_t>(texts + 8);
    if (!in_ram(table)) return {};
    const std::uint32_t id = 0x45A + 7 * static_cast<std::uint32_t>(territory - 1);
    if (id >= get<std::uint32_t>(table)) return {};
    const std::uint32_t entry = get<std::uint32_t>(table + 8 + 4 * id);
    if (!in_ram(entry)) return {};
    const std::uint32_t column = language == 2 ? 8 : language == 5 ? 12 : language == 3 ? 16 : 4;
    const std::uint32_t words = get<std::uint32_t>(entry + column);
    if (!in_ram(words)) return {};
    const std::uint32_t n = std::min<std::uint32_t>(get<std::uint32_t>(words), 48);
    std::string out;
    for (std::uint32_t i = 0; i < n; ++i) {
        const std::uint16_t c = get<std::uint16_t>(words + 4 + 2 * i);
        static const char *const kPlain = "AAAAAAACEEEEIIIIDNOOOOOxOUUUUYPsaaaaaaaceeeeiiiidnooooo/ouuuuypy";
        out += c >= 32 && c < 127 ? static_cast<char>(c) : c >= 0xC0 && c <= 0xFF ? kPlain[c - 0xC0] : '?';
    }
    return out;
}

// there, the level picked (0x57EE3C, from 0, left to right)
int holomap_level() { return static_cast<int>(get<std::uint32_t>(0x57EE3C)); }
void holomap_spin(float rate, bool still) { g_holo_spin = rate, g_holo_still = still; }
void holomap_rise(float rate) { g_holo_rise = rate; }
// picks a territory: its number where the map keeps the one picked (with the mouse the map does not turn to it, kHoloCamera)
void holomap_choose(int i) { if (place() == 8 && i > 0) put<std::uint32_t>(0x5F0DB8, static_cast<std::uint32_t>(i)); }
int computer_choice() { return static_cast<int>(get<std::uint32_t>(0x602830)); }
void set_computer_choice(int i) { put<std::uint32_t>(0x602830, static_cast<std::uint32_t>(i)); }
// the pause menu's Options: 0x5F0C50 is 1 while they are up, their highlighted line at 0x57ED00 (0 languages ... 3 sounds)
// the Evolutions (place 6): the hero shown (0x602950: 0 Odd, 1 Yumi, 2 Ulrich, 3 Aelita), the picked box (column at 0x60296C,
// row at 0x602970)
int evolutions_hero() { return static_cast<int>(get<std::uint32_t>(0x602950)); }
// before a step to the next hero (R1): the hero the game counts from (0x602954), so that the step lands on `hero` itself, with
// one slide of the tabs and none through the heroes between
void evolutions_from(int hero) { put<std::uint32_t>(0x602954, static_cast<std::uint32_t>((hero + 3) % 4)); }
int evolutions_column() { return static_cast<int>(get<std::uint32_t>(0x60296C)); }
int evolutions_row() { return static_cast<int>(get<std::uint32_t>(0x602970)); }
// a help box of the game is up in a level (its tutorials): 0x57EBE4 is 1 then
// a help box (0x57EBE4), or a box that stops the game in a level (0x57EB44: a power's explanation with its picture, Yumi's
// balance...), but for the pause menu, which is one too
bool help_open() { return in_level() && (get<std::uint32_t>(0x57EBE4) == 1 || (get<std::uint32_t>(0x57EB44) == 1 && !pause_menu_open())); }
// a box asking yes or no (the save's questions): the menu's bar picked, at 0x57EB98, says 0x30011 at +52 then, and +56 is where it
// starts across the picture (left: yes, right: no). -1: no such box; else 0 yes, 1 no is picked
// the Evolutions' question (place 6) ("Etes vous sur de vouloir telecharger cette mise a jour ?"): 0x57EB60 is 1 while it
// is up, 0x5F0ADC the answer picked (0 yes, 1 no)
int evolution_box() {
    if (place() != 6 || get<std::uint32_t>(0x57EB60) != 1) return -1;
    return get<std::uint32_t>(0x5F0ADC) == 0 ? 0 : 1;
}
int yes_no_box() {
    const std::uint32_t list = get<std::uint32_t>(0x57EB98);
    if (list < 0x100000 || list >= 0x2000000 - 0x100 || get<std::uint32_t>(list + 52) != 0x30011) return -1;
    return get<float>(list + 56) < 0.5f ? 0 : 1;
}
// the game's Options: from the pause menu in a level, or behind their door at the school (no pause menu there: 0x57EB44 stays 0)
bool options_open() { return get<std::uint32_t>(0x5F0C50) == 1 && (pause_menu_open() || place() == 1); }
int options_selection() { return static_cast<int>(get<std::uint32_t>(0x57ED00)); }
void set_options_selection(int line) { put<std::uint32_t>(0x57ED00, static_cast<std::uint32_t>(line)); }
// the game's pause menu is up: 0x57EB44 goes to 1 when it opens and back to 0 once it has closed (0x57E824, read here before, is
// 1 in some levels only)
bool place_pointer_on() { return g_pointer_on.load(); }
// the school's or the factory's own menus (Start there: save and load, the options): the game draws its eye no more (0x60056C, 1
// while it does), the menu is up (0x600560)
int place_menu_selection() { return static_cast<int>(get<std::uint32_t>(0x57F08C)); }  // its bar picked (save, load: 0, 1)
bool place_menu_open() { const std::uint32_t p = place(); return (p == 1 || p == 7) && get<std::uint8_t>(0x60056C) == 0 && get<std::uint32_t>(0x600560) != 0; }
int hero_kind() {
    const std::uint32_t e = g_hero_entity;
    if (e < 0x100000 || e >= 0x2000000 - 0x100) return 0;
    const std::uint32_t kind = get<std::uint32_t>(e + 0x98);  // where its kind lies changes from a load to the next: its first word
    if (kind < 0x100000 || kind >= 0x2000000) return 0;
    switch (get<std::uint32_t>(kind)) {
    case kOddKind: return 1;
    case kAelitaKind: return 2;
    case kYumiKind: return 3;
    default: return 0;
    }
}

void aim_fire(bool held, bool pressed) {
    g_fire_held = held;
    if (pressed) g_fire_until = g_frame + 20;  // one shot, at the pose's next one, if it comes soon
}

void aim_point(float x, float y, bool holding) { g_aim_px = x, g_aim_py = y, g_aim_holding = holding; }
bool in_sea() {  // a level where the camera's point stays at 0, 0, 0: the digital sea (read here: the camera's hook may not run there)
    return in_level() && ((get<std::int32_t>(kHero) == 0 && get<std::int32_t>(kHero + 4) == 0 && get<std::int32_t>(kHero + 8) == 0) || g_no_hero.load());
}
bool in_vehicle() { return g_in_vehicle.load() || in_sea(); }
bool aim_on_target() { return g_hero_aim.load() && g_aim_hit.load(); }
// the aim let go: the pose's shot that letting the button go would make is skipped for a moment (the game shoots when the pose ends)
std::atomic<std::uint32_t> g_aim_off_until{0};
void hero_aim(bool on, float x, float aspect) {
    if (!on && g_hero_aim.load()) g_aim_off_until = g_frame + 30, g_fire_held = false, g_fire_until = 0;
    g_hero_aim_x = x, g_hero_aim_aspect = aspect > 0 ? aspect : 4.0f / 3.0f, g_hero_aim = on;
}

// The Navskid's sight: where it is on the picture (0 to 1 across and down, floats at +0 and +4 of the record in r17, 0x6002E0), moved
// at 0x4A6300..0x4A6488 by the stick at a speed that grows (+0x74), kept within 0 and 1; from 0x4A6488 the game takes it from there
// (the pointer's -1 to 1 at +0xCC of r16, what is aimed at, where the Navskid goes). The mouse puts it where the pointer is.
constexpr std::uint32_t kSightMoved = 0x4A6488;
std::atomic<bool> g_sight_on{false};
std::atomic<float> g_sight_x{0.5f}, g_sight_y{0.5f};
bool loading_still(std::string &name) {
    // the game's frames have stopped for a while in a level, with no film and no menu: it is loading
    using namespace std::chrono;
    static std::uint32_t last = 0;
    static steady_clock::time_point since = steady_clock::now();
    const std::uint32_t now_frame = g_frames_seen.load();
    if (now_frame != last) last = now_frame, since = steady_clock::now();
    // just after a film (the game loads the next scene behind it) the still comes at once: else the film's or the game's last
    // picture shows, frozen, until it does
    // the game's loading place (from a level to the factory too), or the map once a level is picked (the place to come is Lyoko:
    // after the scanners' films the game shows its loading picture there, its own at the disc's size)
    const bool loading = place() == 16 || (place() == 8 && get<std::uint32_t>(0x5F0C64) == 9);
    const bool after_film = ps2::film::ms_since_picture() < 4000;
    // the game draws nothing (it loads, everywhere: a level, the school, the factory, before a film or after one): what shows is
    // its last picture, frozen
    // (once covered, it stays so until the game draws again for a third of a second: while it loads it draws now and then, a
    // frame here and there, and the picture would flicker)
    // The game may draw only its kankrelat (half a dozen draws) over the last picture left in its memory (a film's, at the disc's
    // size, or the level's): that is frozen too. A picture of the game has hundreds; Jeremy's computer and the Evolutions are left
    // as they are
    static bool covered = false;
    static int few = 0;
    const int draws = g_frame_draws.load();
    few = draws <= 12 && place() != 4 && place() != 6 ? few + 1 : 0;
    if (g_undrawn_frames.load() >= (after_film ? 3 : 5) || few >= (after_film ? 3 : 6)) covered = true;
    else if (g_drawn_frames.load() >= 20 && draws > 12) covered = false;
    const bool no_draw = covered;
    // in a level its frames stopped (the picture of the level loading, when it has one); in the loading place the game goes on
    // drawing its kankrelat over the last picture: no stillness to wait for
    // (kept until its frames go on again for a third of a second: while it loads one comes now and then)
    static bool level_held = false;
    static steady_clock::time_point moving_since{};
    static bool moving = false;
    const auto gap = steady_clock::now() - since;
    if (gap < milliseconds(60)) {
        if (!moving) moving = true, moving_since = steady_clock::now();
    } else
        moving = false;
    if (in_level() && gap >= milliseconds(after_film ? 120 : 250)) level_held = true;
    // (not let go when in_level() says no a moment: while the game loads its level, the level's flag comes and goes)
    else if (moving && steady_clock::now() - moving_since >= milliseconds(330)) level_held = false;
    const bool level_still = level_held;
    // (a help box stops the game's frames and is not covered; in the loading place no box is up, whatever its flag still says)
    if (!(no_draw || loading || level_still) || pause_menu_open() || (help_open() && !loading)) return false;
    const bool black = no_draw || loading;  // when there is no picture of its own to show: black
    // the level's picture: its name in the game's table (which the game rewrites as it loads: the last name read stays meanwhile)
    static std::string last_name;
    const auto read_name = [&]() -> bool {
        name.clear();
        if (!(in_level() || loading)) return false;
        const std::uint32_t table = get<std::uint32_t>(0x5F0030);
        if (table < 0x100000 || table >= 0x2000000 - 0x200) return false;
        const std::uint32_t line = get<std::uint32_t>(table + 0x14C);
        if (line > 4) return false;
        for (std::uint32_t i = 0; i < 16; ++i) {
            const char ch = static_cast<char>(get<std::uint8_t>(table + line * 80 + 0x18 + i));
            if (!ch) break;
            if (!(std::isupper(static_cast<unsigned char>(ch)) || std::isdigit(static_cast<unsigned char>(ch)) || ch == '_')) return name.clear(), false;
            name += ch;
        }
        return !name.empty();
    };
    // just after a film, what is frozen is that film's last picture: the player's own copy of it is shown ("*film", the window
    // has it from film::last_picture); else the picture of the level loading, or the last one the level had (going back to the
    // factory the table is gone), else black
    if (no_draw && after_film) return name = "*film", true;
    if (read_name()) {
        last_name = name;
        return true;
    }
    if ((level_still || black) && !last_name.empty()) return name = last_name, true;
    name.clear();
    return black;
}
void sea_sight(bool on, float x, float y) { g_sight_x = x, g_sight_y = y, g_sight_on = on; }

void place_pointer(bool on, float x, float y) {
    g_pointer_x = x;
    g_pointer_y = y;
    g_pointer_on = on;
}

bool place_spots(std::vector<PlaceSpot> &spots, int &chosen, float &turn) {
    spots.clear();
    const std::uint32_t count = get<std::uint32_t>(kSpots + 636);
    if (count == 0 || count > 64) return false;
    const auto in_ram = [](std::uint32_t a) { return a >= 0x100000 && a < 0x2000000 - 256; };
    for (std::uint32_t i = 0; i < count; ++i) {
        PlaceSpot s{2, 2, 2, 2};  // off the picture: not chosen by the pointer
        const std::uint32_t one = get<std::uint32_t>(kSpots + 120 + 8 * i), group = get<std::uint32_t>(kSpots + 124 + 8 * i);
        if (in_ram(one)) {
            const float x = get<float>(one + 56), y = get<float>(one + 60), w = get<float>(one + 64), h = get<float>(one + 68);
            s = {x, y, x + w, y + h};
        } else if (in_ram(group)) {
            const std::uint32_t n = std::min<std::uint32_t>(get<std::uint32_t>(group + 12), 32);
            for (std::uint32_t j = 0; j < n; ++j) {
                const std::uint32_t e = get<std::uint32_t>(group + 16 + 4 * j);
                if (!in_ram(e) || get<std::uint8_t>(e + 1) == 0) continue;
                const std::uint32_t o = get<std::uint32_t>(e + 4);
                const float x = get<float>(e + 56), y = get<float>(e + 60), w = get<float>(e + 64), h = get<float>(e + 68);
                const float ox = in_ram(o) ? get<float>(o + 24) : 0.5f, oy = in_ram(o) ? get<float>(o + 28) : 0.5f;
                s = {x - ox * w, y - oy * h, x - ox * w + w, y - oy * h + h};
                break;
            }
        }
        spots.push_back(s);
    }
    chosen = static_cast<int>(get<std::uint32_t>(kSpots + 640));
    turn = get<float>(kSpots + 644);
    return true;
}

// (0x57EB44 is also 1 under a tutorial's window; 0x57EB98, the pause's list of lines, is set only while the pause menu is up)
bool pause_menu_open() { return get<std::uint32_t>(0x57EB44) == 1 && get<std::uint32_t>(0x57EB98) != 0; }
std::string pause_debug() {
    char b[96];
    std::snprintf(b, sizeof(b), "57E824=%u 57EB44=%u place=%u", get<std::uint32_t>(0x57E824), get<std::uint32_t>(0x57EB44), get<std::uint32_t>(0x5F0C60));
    return b;
}

// The ray from the camera through the pointer (the camera's rows, 4.12, and its focal length, as on_picture places points): where
// it starts, c, and its way, d, of length 1.
bool pointer_ray(float c[3], float d[3]) {
    const auto axis = [](int row, int col) { return get<std::int16_t>(kCamera + 0x28 + 2 * (row * 3 + col)) / 4096.0f; };
    const float focal = get<float>(kCamera + 0x58), tall = get<float>(kView + 0xC);
    if (focal < 1e-3f || tall < 1e-3f) return false;
    const float v[3] = {(g_aim_px.load() - 0.5f) * 2.0f / focal, -(g_aim_py.load() - 0.5f) * 2.0f / (focal * tall), -1.0f};
    for (int j = 0; j < 3; ++j) {
        d[j] = axis(j, 0) * v[0] + axis(j, 1) * v[1] + axis(j, 2) * v[2];
        c[j] = get<std::int32_t>(kCamera + 8 + 4 * j) / 65536.0f;
    }
    const float dl = std::sqrt(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
    if (dl < 1e-4f) return false;
    for (int j = 0; j < 3; ++j) d[j] /= dl;
    return true;
}

// While the mouse aims, the hero faces the pointer: the direction from the camera through that point of the picture, along the
// ground, is where he turns to, at most kTurnStep at each of the game's frames. His heading a gives the front (sin a, 0, cos a).
void turn_hero(std::uint32_t e) {
    constexpr float kTurnStep = 0.16f, kPi = 3.14159265f;
    if (!g_hero_aim.load()) g_hero_turning = false;
    if (e < 0x100000 || e >= 0x2000000 - 0x100) return;
    // the hero: where the camera's point is; while he runs that point is a frame behind him, so the one found standing still stays
    // the hero as long as he is near it
    std::int32_t off = 0;
    for (int i = 0; i < 3; ++i) off = std::max(off, std::abs(get<std::int32_t>(e + 40 + 4 * i) - get<std::int32_t>(kHero + 4 * i)));
    if (off <= 0x40000) ++g_near_hero;  // within 4 (the sea's test: none at all)
    if (off <= 0x800) {
        ++g_at_hero;
        g_hero_entity = e;
    } else if (e != g_hero_entity || off > 0x30000) {
        return;
    }
    if (g_in_vehicle.load() || !g_hero_aim.load()) return;  // in a vehicle the hero is one of those riding it, and the vehicle steers
    // as on Wii: the hero turns to the point of the world under the pointer. The ray from the camera through the pointer (the
    // camera's rows, 4.12, and its focal length, as on_picture places points) meets the ground where the hero stands; above the
    // horizon, or too far, a point far along the ray. (The Wii throws the ray at the level itself; the ground is near enough.)
    float d[3], c[3], h[3];
    if (!pointer_ray(c, d)) return;
    for (int j = 0; j < 3; ++j) h[j] = get<std::int32_t>(e + 40 + 4 * j) / 65536.0f;
    constexpr float kFar = 80.0f;
    float t = kFar;
    if (d[1] < -1e-3f) t = std::min(kFar, (h[1] - c[1]) / d[1]);
    if (t <= 0.0f) t = kFar;
    for (int j = 0; j < 3; ++j) g_aim_world[j] = c[j] + t * d[j], g_aim_from[j] = c[j], g_aim_way[j] = d[j];
    g_aim_ground = d[1] < -1e-3f && (h[1] - c[1]) / d[1] > 0.0f ? (h[1] - c[1]) / d[1] : -1.0f;
    g_aim_world_frame = g_frame;
    const float px = c[0] + t * d[0] - h[0], pz = c[2] + t * d[2] - h[2];
    if (std::hypot(px, pz) < 1.0f) return;  // the pointer on the hero himself: he keeps his heading
    const float want = std::atan2(px, pz);
    const std::uint32_t m = e + 20;
    if (!g_hero_turning) g_hero_heading = std::atan2(get<std::int16_t>(m + 4) / 4096.0f, get<std::int16_t>(m + 16) / 4096.0f), g_hero_turning = true;
    float turn = want - g_hero_heading;
    while (turn > kPi) turn -= 2 * kPi;
    while (turn < -kPi) turn += 2 * kPi;
    g_hero_heading += std::clamp(turn, -kTurnStep, kTurnStep);
    const auto q = [](float v) { return static_cast<std::int16_t>(std::lround(v * 4096.0f)); };
    const float cs = std::cos(g_hero_heading), sn = std::sin(g_hero_heading);
    const std::int16_t turned[9] = {q(cs), 0, q(sn), 0, 4096, 0, q(-sn), 0, q(cs)};
    for (int k = 0; k < 9; ++k) put<std::int16_t>(m + 2 * k, turned[k]);
    if (ps2::dbg::debug) {
        static int n = 0;
        if (n++ % 5 == 0) std::fprintf(stderr, "[aim] hero %08x pointer %.2f %.2f want %.2f heading %.2f at %.2f %.2f\n", e, g_aim_px.load(), g_aim_py.load(), want, g_hero_heading, get<std::int32_t>(e + 40) / 65536.0f, get<std::int32_t>(e + 48) / 65536.0f);
    }
}


bool is_shot_step(std::uint32_t pc) {
    for (std::uint32_t at : kShotSteps)
        if (pc == at) return true;
    return false;
}

bool known(std::uint32_t pc) {
    return is_shot_step(pc) || pc == kFactoryTest || pc == kFactoryTalk || pc == kFactoryNoTalk || pc == kOddShoots || pc == kOddShot || pc == kLockPick || pc == kLockPicked || pc == kLockFront || pc == kListSize5 || pc == kHoloCamera || pc == kSightMoved || pc == kCharacterPlace || pc == kPointerRead || pc == kCheatCheck || pc == kPlayFilm || pc == kCameraStart || pc == kCameraDone || pc == kVideoSound || pc == kLogic || pc == kFilmDecoded || pc == kFilmSent || pc == kChoose || pc == kDirection || pc == kMissions;
}

void put_back_skip() {
    if (g_skip_at) put<std::uint32_t>(g_skip_at, g_skip_was), g_skip_at = 0;
}

void hook(Cpu &c, std::uint32_t pc) {
    if (pc == kLogic || pc == kCameraStart) g_frames_seen.fetch_add(1);  // the game's frames go on (loading_still)
    // LYO_POKE=addr=value,...: words written at each of the game's frames (tests: points to spend, a place's state)
    // the supercomputer's map with the mouse, as on Wii: seen from further (0x5F0DBC, the camera's distance, 16.16: 15 there), so that
    // every territory shows; put back when the mouse lets go of it
    if (pc == kLogic && place() == 8) {
        static bool far = false;
        const bool want = g_holo_far.load();
        if (want && holomap_sheet()) {  // a territory gone into: the game's own distance (its sphere seen big, at the left)
            if (far) put<std::uint32_t>(0x5F0DBC, 0xF0000), far = false;
        } else if (want) put<std::uint32_t>(0x5F0DBC, 0x170000), far = true;  // 23
        else if (far) put<std::uint32_t>(0x5F0DBC, 0xF0000), far = false;
    }
    if (pc == kLogic) {
        static const char *poke = std::getenv("LYO_POKE");
        for (const char *p = poke; p && *p;) {
            char *end = nullptr;
            const std::uint32_t a = static_cast<std::uint32_t>(std::strtoul(p, &end, 16));
            if (!end || *end != '=') break;
            const std::uint32_t v = static_cast<std::uint32_t>(std::strtoul(end + 1, &end, 0));
            if (a >= 0x100000 && a < 0x2000000 - 4) put<std::uint32_t>(a, v);
            p = end && *end == ',' ? end + 1 : nullptr;
        }
    }
    static std::uint32_t hidden_place = 0;
    if (pc == kFactoryTest) {
        if (get<std::uint32_t>(0x5F0C60) == 16 && g_from != 1) {  // back from Lyoko (or elsewhere), not from the school
            hidden_place = 16, put<std::uint32_t>(0x5F0C60, 0);
            if (ps2::dbg::debug) std::fprintf(stderr, "[factory] in from place %u: no way in, no talk of Jeremy\n", g_from);
        }
        return;
    }
    if (pc == kFactoryTalk || pc == kFactoryNoTalk) {
        if (hidden_place) put<std::uint32_t>(0x5F0C60, hidden_place), hidden_place = 0;
        return;
    }
    if (pc == kOddShoots) {  // Odd's pose shoots: while the mouse aims, only when the left button says so
        put_back_skip();
        const bool let_go = !g_hero_aim.load() && g_frame < g_aim_off_until.load();  // (just let go: no shot from that)
        if ((!g_hero_aim.load() && !let_go) || g_in_vehicle.load() || hero_kind() != 1) return;
        if (g_fire_held.load() || g_frame < g_fire_until.load()) {
            g_fire_until = 0;
            return;
        }
        const std::uint32_t a = c.r[4].w[0];
        if (a < 0x100000 || a >= 0x2000000) return;
        const std::uint32_t b = get<std::uint32_t>(a + 20);
        if (b < 0x100000 || b >= 0x2000000) return;
        const std::uint32_t d = get<std::uint32_t>(b + 68);
        if (d < 0x100000 || d >= 0x2000000 - 412) return;
        g_skip_at = d + 408, g_skip_was = get<std::uint32_t>(g_skip_at);
        put<std::uint32_t>(g_skip_at, g_skip_was | 16u);
        return;
    }
    if (pc == kOddShot) {
        put_back_skip();
        return;
    }
    if (is_shot_step(pc)) {
        step_shot(c);
        return;
    }
    if (pc == kHoloCamera) {
        if (ps2::dbg::holomap) {
            static std::uint32_t seen = 9;
            if (seen != get<std::uint32_t>(0x5F0CD0)) seen = get<std::uint32_t>(0x5F0CD0), std::fprintf(stderr, "[holomap] view %u\n", seen);
        }
        // with the mouse the map is seen as on Wii: from further (holomap_far), and aimed at the middle of the whole map, its
        // rings from the lowest to the highest, not at the ring of the territory picked: the camera keeps its way of looking,
        // its height is the one that puts that middle in the middle of the picture
        static bool held = false;
        static double yaw = 0;
        if (!g_holo_far.load()) {
            held = false;
            return;
        }
        if (holomap_sheet()) return;  // a territory's levels: the game's own camera, close to it (ours again after, where it was)
        const auto in_ram = [](std::uint32_t a) { return a >= 0x100000 && a < 0x2000000 - 256; };
        float low = 1e9f, high = -1e9f;
        for (int i = 1; i < 32; ++i) {
            const std::uint32_t t = get<std::uint32_t>(0x61A740 + 4 * i);
            if (!in_ram(t) || !in_ram(get<std::uint32_t>(t + 0x14))) break;
            const std::uint32_t node = get<std::uint32_t>(get<std::uint32_t>(t + 0x14) + 4);
            if (!in_ram(node)) break;
            const float y = get<std::int32_t>(node + 0x2c) / 65536.0f;
            low = std::min(low, y), high = std::max(high, y);
        }
        if (low > high) return;
        Camera cam = read_camera();
        // the same height, slope and distance whatever is picked (the game's camera rises or dips to the ring of the one picked):
        // those it has for the territories of the middle ring, aimed a little above the middle (the map a little lower, as on Wii)
        // (a little nearer than at first, the map bigger; the pointer at the top or the bottom raises or lowers the camera, within
        // the map's lowest and highest rings)
        constexpr double kPitch = -0.318, across = 23.0;
        static double lift = 0;
        const double y = (low + high) / 2 + 3.0 + std::tan(-kPitch) * across + lift;
        // the map stays where it is when a territory is picked, as on Wii (the game's camera goes round the map to face the picked
        // one): our own way round, from where the game's was when the mouse took the map; it goes round slowly by itself
        // (holomap_spin: the stick, the pointer at a side), not while the pointer is on a territory
        static std::chrono::steady_clock::time_point last;
        const auto now = std::chrono::steady_clock::now();
        if (!held) yaw = yaw_of(cam), held = true, last = now;
        const double dt = std::min(0.1, std::chrono::duration<double>(now - last).count());
        last = now;
        yaw = turn(yaw + dt * (g_holo_spin.load() + (g_holo_still.load() ? 0.0 : kHoloDrift)));
        lift = std::clamp(lift + dt * g_holo_rise.load(), -(high - low) / 3.0, (high - low) / 3.0);
        cam = facing(yaw, kPitch, V{across * std::sin(yaw), y, across * std::cos(yaw)});
        write_camera(cam);
        if (ps2::dbg::holomap) {
            static std::uint64_t n = 0;
            if (n++ % 60 == 0) std::fprintf(stderr, "[holomap] camera %.2f %.2f %.2f -> height %.2f (map %.2f .. %.2f)\n", cam.at.x, cam.at.y, cam.at.z, y, low, high);
        }
        return;
    }
    if (pc == kListSize5) {
        if (c.r[5].w[0] < kListSize5Bytes) {
            std::fprintf(stderr, "[lyoko] drawing list 5: %u KB instead of %u (it overflowed)\n", kListSize5Bytes / 1024, c.r[5].w[0] / 1024);
            c.r[5].sd[0] = static_cast<std::int32_t>(kListSize5Bytes);
        }
        return;
    }
    if (pc == kSightMoved) {
        if (!g_sight_on.load()) return;
        const std::uint32_t at = c.r[17].w[0];
        if (at < 0x100000 || at >= 0x2000000 - 8) return;
        put<float>(at, g_sight_x.load()), put<float>(at + 4, g_sight_y.load());
        return;
    }
    if (pc == kLockFront) {
        if (!g_hero_aim.load()) return;
        const float wide = 1e9f;
        std::memcpy(&c.f[0], &wide, 4), std::memcpy(&c.f[1], &wide, 4);
        return;
    }
    if (pc == kLockPick) {
        // The point the game keeps from the last frame is let go when it is not under the pointer, and the game looks again. When a
        // point is under the pointer, the game's own look (the loop to kLockPicked) is made to find that one: it keeps the point
        // with the lowest rank (+12), so for the look that one has the lowest and the others the highest. The game works out there
        // which part of its thing a shot at it hits (0x438520, kept at +8 and +10 of the point): a point put in its place after the
        // look would have the part of another (a row of switches that are one thing: the shot at the middle one lit the left one).
        g_lock_kept = -1;
        g_ranks_saved = 0;
        if (!g_hero_aim.load()) return;
        const std::int32_t kept = c.r[19].sw[0], count = std::min<std::int32_t>(get<std::int32_t>(c.r[28].w[0] - 30412u), 64);
        std::int32_t list[64];
        const int n = points_under(count, list);
        g_under_count = n;
        for (int k = 0; k < n; ++k) g_under[k] = list[k];
        if (kept >= 0 && (n == 0 || kept != list[0])) g_lock_kept = kept, c.r[19].sd[0] = -1;
        if (n > 0 && c.r[19].sw[0] < 0) {  // (those under the pointer ranked by nearness: the nearest the game accepts is kept)
            for (std::int32_t i = 0; i < count; ++i) g_ranks[i] = get<std::uint32_t>(kLockPoints + 64 * i + 12), put<std::uint32_t>(kLockPoints + 64 * i + 12, 0xFFFFFFFFu);
            for (int k = 0; k < n; ++k) put<std::uint32_t>(kLockPoints + 64 * list[k] + 12, static_cast<std::uint32_t>(k));
            g_ranks_saved = count;
        }
        return;
    }
    if (pc == kLockPicked) {  // while the mouse aims, the game keeps the point it picked only when it is under the pointer
        for (std::int32_t i = 0; i < g_ranks_saved; ++i) put<std::uint32_t>(kLockPoints + 64 * i + 12, g_ranks[i]);  // (the ranks back)
        g_ranks_saved = 0;
        if (!g_hero_aim.load()) return;
        std::int32_t picked = c.r[19].sw[0];
        // as on Wii, what the pointer is on is what is picked, wherever it is, above the hero or below (the game alone looks
        // only around his front): the nearest to the pointer of the points it can lock, if one is under it (the game's look found
        // it, see kLockPick; if it did not, it is put in its place)
        {
            const std::int32_t count = std::min<std::int32_t>(get<std::int32_t>(c.r[28].w[0] - 30412u), 64);
            // (when the game's look did not keep the point under the pointer, the game will not lock it: behind a wall, out of its
            // reach; as on Wii it is not locked)
            bool among = false;
            for (int k = 0; k < g_under_count; ++k) among = among || g_under[k] == picked;
            const std::int32_t best = among ? picked : -1;
            if (!among) picked = -1, c.r[19].sd[0] = -1;
            if (ps2::dbg::debug) {
                static int k = 0;
                if (k++ % 30 == 0) {
                    std::fprintf(stderr, "[lock] %d points, under the pointer %d:", count, best);
                    for (std::int32_t i = 0; i < count; ++i) {
                        const std::uint32_t at = kLockPoints + 64 * i;
                        float px = -1, py = -1;
                        const bool seen = get<std::uint32_t>(at) != 0 && on_picture(at + 24, px, py);
                        std::fprintf(stderr, " %d:%x %.2f,%.2f%s", i, get<std::uint32_t>(at), px, py, seen ? "" : "(off)");
                    }
                    std::fprintf(stderr, "\n");
                }
            }
        }
        float x = -1, y = -1;
        if (picked >= 0 && picked < 64) on_picture(kLockPoints + 64 * picked + 24, x, y);
        const bool under = under_pointer(picked);
        g_aim_hit = under;
        if (under)  // the point aimed at is then that target
            for (int j = 0; j < 3; ++j) g_aim_target[j] = get<std::int32_t>(kLockPoints + 64 * picked + 24 + 4 * j) / 65536.0f, g_aim_target_frame = g_frame;
        // nothing new under it: none, but while the shot is held (Yumi's fans gathering their targets) the one it had stays
        // only what the pointer has been on is ever locked (the game would pick the nearest to the hero's front, another enemy
        // among many): the one under it, and while the shot is held (Yumi's fans gathering their targets) those it went over
        const auto point_at = [](std::int32_t i) {
            std::array<float, 3> p{};
            for (int j = 0; j < 3; ++j) p[j] = get<std::int32_t>(kLockPoints + 64 * i + 24 + 4 * j) / 65536.0f;
            return p;
        };
        const auto apart = [](const std::array<float, 3> &a, const std::array<float, 3> &b) { return std::hypot(a[0] - b[0], a[1] - b[1], a[2] - b[2]); };
        if (!g_aim_holding.load()) g_chosen.clear();
        {  // each one chosen follows its enemy: the nearest point now, if one is near (else it is gone)
            const std::int32_t count = std::min<std::int32_t>(get<std::int32_t>(c.r[28].w[0] - 30412u), 64);
            for (auto it = g_chosen.begin(); it != g_chosen.end();) {
                float best = 2.0f;
                std::array<float, 3> to{};
                for (std::int32_t i = 0; i < count; ++i)
                    if (get<std::uint32_t>(kLockPoints + 64 * i) != 0)
                        if (const float d = apart(point_at(i), *it); d < best) best = d, to = point_at(i);
                if (best < 2.0f) *it++ = to;
                else it = g_chosen.erase(it);
            }
        }
        if (under && picked >= 0 && picked < 64) {
            const auto p = point_at(picked);
            bool known = false;
            for (const auto &q : g_chosen)
                if (apart(p, q) < 1.0f) known = true;
            if (!known && g_chosen.size() < 16) g_chosen.push_back(p);
        }
        bool chosen = false;
        if (g_lock_kept >= 0 && g_lock_kept < 64)
            for (const auto &q : g_chosen)
                if (apart(point_at(g_lock_kept), q) < 1.0f) chosen = true;
        if (!under) c.r[19].sd[0] = g_aim_holding.load() && chosen ? g_lock_kept : -1;
        if (ps2::dbg::debug) {
            static int k = 0;
            if (k++ % 10 == 0) std::fprintf(stderr, "[lock] picked %d at %.2f %.2f, pointer %.2f %.2f: %s\n", picked, x, y, g_aim_px.load(), g_aim_py.load(), under ? "kept" : "none");
        }
        return;
    }
    if (pc == kCharacterPlace) {  // a character about to be placed (r4): the hero, while the mouse aims, faces where it points
        const std::uint32_t e = c.r[4].w[0];
        put_back_skip();
        turn_hero(e);
        return;
    }
    if (pc == kPointerRead) {
        if (ps2::dbg::debug) {
            static std::uint64_t n = 0;
            if (n++ % 120 == 0) std::fprintf(stderr, "[pointer] the game reads its pointer (place %u, object 0x%x) 5E6728=%x 60056C=%x 5F0C58=%x 5F0020=%x 5BC010=%x 5E6640=%x\n", get<std::uint32_t>(0x5F0C60), get<std::uint32_t>(c.r[28].w[0] - 31468u), get<std::uint32_t>(0x5E6728), get<std::uint8_t>(0x60056C), get<std::uint32_t>(0x5F0C58), get<std::uint32_t>(0x5F0020), get<std::uint32_t>(0x5BC010), get<std::uint32_t>(0x5E6640));
        }
        if (g_pointer_on.load()) {
            const std::uint32_t object = get<std::uint32_t>(c.r[28].w[0] - 31468u);
            if (object >= 0x100000 && object < 0x2000000 - 256) {
                put<float>(object + 204, g_pointer_x.load() * 2.0f - 1.0f);
                put<float>(object + 208, g_pointer_y.load() * 2.0f - 1.0f);
            }
        }
        return;
    }
    if (g_cheat_once.load() && (pc == kCheatCheck || pc == kLogic)) cheats_now(c);
    if (pc == kCheatCheck) return;
    if (pc == kPlayFilm) {
        const int number = static_cast<int>(c.r[5].sw[0]);
        if (ps2::dbg::debug) std::fprintf(stderr, "[film] the game plays %d (place %u, next %u, frame %llu)\n", number, get<std::uint32_t>(0x5F0C60), get<std::uint32_t>(0x5F0C64), static_cast<unsigned long long>(frame_count()));
        if ((number == 4 || number == 8) && number != g_skip_film) {
            // going in: only from the school, once (from elsewhere, as in a XANA attack, the attack's own film says it all)
            if (g_from != 1 || g_entry_shown) c.r[5].sd[0] = 0x63;
            g_entry_shown = true;
        } else if (number == g_skip_film) {
            c.r[5].sd[0] = 0x63;  // a number the game plays no film for
            g_skip_film = -1;
        } else if ((number == 5 || number == 9) && !g_film_over && film::overlay_start(transition(number))) {
            c.r[5].sd[0] = 0x63;  // going out: shown over the loading that comes next
            g_film_over = true;
        }
        return;
    }
    if (pc == kVideoSound) {
        // Every call in the game asks for track 0, English, though the films carry French as track 1 and the game knows which voices are
        // set (0x5EFFD4: 0 English, 1 French). So the French of the films was never heard on a PlayStation 2.
        const std::uint32_t voices = get<std::uint32_t>(0x5EFFD4);
        std::fprintf(stderr, "[lyoko] film: sound track %u (the game asked for %u)\n", voices == 1 ? 1u : c.r[6].w[0], c.r[6].w[0]);
        if (voices == 1) c.r[6].d[0] = 1;
        return;
    }
    if (pc == kFilmDecoded) return film::decoded();
    if (pc == kFilmSent) return film::sent();
    // With the camera around the character the stick's directions go by the camera shown, so that one stays until the camera's turn comes.
    if (pc == kLogic && !g_was_free) return;
    if (pc == kLogic || pc == kCameraStart) {
        // The game goes on from its own camera, not from the one shown: objects far from the camera are put back to where they begin, and
        // the camera shown can be anywhere.
        if (g_have_saved) {
            std::memcpy(g_ram + kCamera, g_saved, kSize);
            std::memcpy(g_ram + kView, g_saved_view, kViewSize);
        }
        g_have_saved = false;
        if (pc == kLogic) return;
        // in a vehicle: several characters riding where the camera's point is; in the digital sea that point stays at 0, 0, 0
        // (in some of its missions that point keeps what was there before, and no character is placed at it: for a while, as when a
        // level starts, before the hero is)
        static int no_hero = 0;
        no_hero = g_near_hero == 0 ? std::min(no_hero + 1, 1000) : 0;
        g_near_hero = 0;
        g_no_hero = no_hero >= 30;
        const bool sea = (get<std::int32_t>(kHero) == 0 && get<std::int32_t>(kHero + 4) == 0 && get<std::int32_t>(kHero + 8) == 0) || g_no_hero.load();
        g_in_vehicle = g_at_hero > 1 || sea, g_in_sea = sea, g_at_hero = 0;
        ++g_frame;
        release_camera();
        hold_camera();
    } else if (pc == kChoose) {
        // The direction reaches the wheel only, never the character's legs
        if (g_hold > 0 && g_hold_direction) c.r[4].sd[0] = static_cast<std::int32_t>((c.r[4].w[0] | 8u) & ~4u);
    } else if (pc == kDirection) {
        if (g_hold > 0 && g_hold_direction) c.r[4].sd[0] = static_cast<std::int32_t>((c.r[4].w[0] & ~0xF000u) | g_hold_direction);
    } else if (pc == kMissions) {
        // Left or right looks for the next mission that is open. With none open the game looks for ever: it hangs, on the console too.
        const std::uint32_t count = get<std::uint32_t>(0x57EE38), list = get<std::uint32_t>(0x57EE44) & 0x1FFFFFF;
        bool any = false;
        for (std::uint32_t i = 0; i < count && i < 16; ++i) any = any || get<std::uint32_t>(list + 0x14 + 12 * i) != 0;
        if (!any) c.r[3].sd[0] = static_cast<std::int32_t>(c.r[3].w[0] & ~0xA000u);
    } else if (pc == kCameraDone) {
        release_camera();
        std::memcpy(g_saved, g_ram + kCamera, kSize);
        std::memcpy(g_saved_view, g_ram + kView, kViewSize);
        g_have_saved = true;
        apply();
        // The layers that look through the same camera follow it: where it is, where it looks, and what the 16:9 picture shows
        for (std::uint32_t i = 1; i < kLayers; ++i) {
            const std::uint32_t from = kCamera + i * kCameraStep, view = kView + i * kViewStep;
            if (std::memcmp(g_saved + i * kCameraStep + 8, g_saved + 8, 12) || std::memcmp(g_saved + i * kCameraStep + 0x28, g_saved + 0x28, 0x12) ||
                std::memcmp(g_saved + i * kCameraStep + 0x58, g_saved + 0x58, 4))
                continue;
            std::memcpy(g_ram + from + 8, g_ram + kCamera + 8, 0x5C - 8);
            std::memcpy(g_ram + view + 0xC, g_ram + kView + 0xC, 12);
        }
        static const bool debug = ps2::dbg::debug;
        if (debug) {
            std::fprintf(stderr, "[time] world %.3f\n", get<float>(0x5E6684));
            const Camera k = read_camera();
            const V hero = fixed3(kHero), own = fixed3(kOffset);
            std::fprintf(stderr, "[cam] lv %d mine %d fol %x cb %x cam %.3f %.3f %.3f dir %.4f %.4f %.4f hero %.3f %.3f %.3f own %.3f %.3f %.3f yaw %.3f pitch %.3f dist %.3f rx %.2f ry %.2f\n", g_level, g_mine,
                         get<std::uint32_t>(0x5DE090), get<std::uint32_t>(0x5DE0A8), k.at.x, k.at.y, k.at.z, k.back.x, k.back.y, k.back.z, hero.x, hero.y, hero.z, own.x, own.y, own.z, g_yaw, g_pitch, g_far_from, g_rx, g_ry);
        }
    }
}

void pad(std::uint16_t &buttons, std::uint8_t (&axes)[4]) {
    films_over_loading();
    if (static bool asked = false; !asked) {  // LYO_CHEAT=4,5: the cheat page's rows, for a test without the window
        asked = true;
        if (const char *e = std::getenv("LYO_CHEAT"))
            for (const char *p = e; *p;) {
                cheat(std::atoi(p));
                while (*p && *p != ',') ++p;
                if (*p) ++p;
            }
    }
    {
        const std::uint32_t bits = get<std::uint32_t>(kCheatBits);
        const std::uint32_t want = (bits & ~kLasting) | (static_cast<std::uint32_t>(g_settings.cheats.load()) & kLasting);
        if (want != bits) put<std::uint32_t>(kCheatBits, want);
        const int layout = g_layout.exchange(-1);
        if (layout >= 0) put<std::uint32_t>(kLayout, static_cast<std::uint32_t>(layout));
    }
    const bool both = (buttons & (kL3 | kR3)) == (kL3 | kR3);
    if (both && !g_toggle_down && g_level && g_settings.free_camera_key.load()) g_settings.free_camera = !g_settings.free_camera.load();
    g_toggle_down = both;
    if ((buttons & kR3) && !both && g_mine && !g_back) g_back = 20;  // R3: back to the game's camera
    g_rx = stick(axes[0]);
    g_ry = stick(axes[1]);
    g_lx = stick(axes[2]);
    g_ly = stick(axes[3]);
    if (!g_level) {
        g_hold = 0;
        return;
    }
    if (g_settings.free_camera.load()) {
        g_lift = ((buttons & kR2) ? 1 : 0) - ((buttons & kL2) ? 1 : 0);
        g_fast = buttons & kR1;
        buttons &= static_cast<std::uint16_t>(1u << 3);  // the character stands still; Start still pauses
        for (std::uint8_t &a : axes) a = 0x80;
        return;
    }
    if (g_settings.dpad_heroes.load()) {
        // The original: hold R1 (the wheel opens), then a direction. One press of the D-pad does both, long enough for the wheel to open.
        if (buttons & kDpad) {
            g_hold = 24;
            // the game's own numbers for the directions
            g_hold_direction = static_cast<std::uint16_t>(buttons & kRight ? 0x2000 : buttons & kUp ? 0x1000 : buttons & kLeft ? 0x8000 : 0x4000);
        }
        buttons &= static_cast<std::uint16_t>(~kDpad);
        if (g_hold > 0) {
            --g_hold;
            buttons = static_cast<std::uint16_t>((buttons | kR1) & ~kL1);
        }
    }
}

void load(const std::string &path) {
    g_path = path;
    std::FILE *f = os::open(path, "rb");
    if (!f) return;
    char line[128], name[64];
    int v;
    while (std::fgets(line, sizeof line, f)) {
        if (std::sscanf(line, " %63[a-z0-9_] = %d", name, &v) != 2) continue;
        const std::string n = name;
        if (n == "stick_camera") g_settings.stick_camera = v != 0;
        if (n == "camera_libre") g_settings.free_camera_key = v != 0;
        if (n == "invert_y") g_settings.invert_y = v != 0;
        if (n == "speed") g_settings.speed = std::clamp(v, 1, 10);
        if (n == "dpad_heroes") g_settings.dpad_heroes = v != 0;
        if (n == "vsync") g_settings.vsync = v != 0;
        if (n == "manette") g_settings.pad = std::clamp(v, 0, 5);
        if (n == "passer_film") g_settings.skip_hold = 0;  // the hold to skip a film was taken away: a press skips, as on the console
        if (n == "films16") g_settings.films16 = std::clamp(v, 0, 2);
        if (n == "volume") g_settings.volume = std::clamp(v, 0, 10);
        if (n == "cheats") g_settings.cheats = v & static_cast<int>(kLasting);
        if (n == "view") g_settings.view = std::clamp(v, 0, 3);
    }
    std::fclose(f);
    std::fprintf(stderr, "[lyoko] settings from lyoko.ini\n");
}

void cheat(int row) {
    static constexpr int kLastingRows[3] = {0x1, 0x80, 0x100};
    static constexpr std::uint32_t kOnce[4] = {0x2, 0x10, 0x8, 0x4};
    if (row >= 0 && row < 3) {
        g_settings.cheats = g_settings.cheats.load() ^ kLastingRows[row];
        save();
    } else if (row == 3) {
        g_layout = config_b() ? 0 : 1;
    } else if (row >= 4 && row < 8) {
        g_cheat_once = g_cheat_once.load() | kOnce[row - 4];
    }
}

bool config_b() {
    const int layout = g_layout.load();
    return layout >= 0 ? layout == 1 : get<std::uint32_t>(kLayout) == 1;
}

bool cheat_waiting() { return g_cheat_once.load() != 0; }

void save() {
    if (g_path.empty()) return;
    std::FILE *f = os::open(g_path, "wb");
    if (!f) return;
    std::fprintf(f, "# Code Lyoko: reglages du menu\nstick_camera = %d\ninvert_y = %d\nspeed = %d\ndpad_heroes = %d\nview = %d\nvsync = %d\ncheats = %d\nfilms16 = %d\nmanette = %d\npasser_film = %d\ncamera_libre = %d\nvolume = %d\n", g_settings.stick_camera.load(),
                 g_settings.invert_y.load(), g_settings.speed.load(), g_settings.dpad_heroes.load(), g_settings.view.load(), g_settings.vsync.load(), g_settings.cheats.load(), g_settings.films16.load(), g_settings.pad.load(), g_settings.skip_hold.load(), g_settings.free_camera_key.load(), g_settings.volume.load());
    std::fclose(f);
}

}  // namespace ps2::lyoko
