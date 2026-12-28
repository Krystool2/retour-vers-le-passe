#pragma once
// Code Lyoko: the Wii version's pointer pictures, which the PS2 disc still carries but never shows. They are read from the player's
// own disc (two texture pages), or from their texture pack when it has them, never kept in this code: it holds only where they are (file, entry, a check of the page, rectangles).
#include <cstdint>
#include <string>
#include <vector>

namespace ps2::lyoko::cursor {

enum Which { kAim = 0, kAimLocked = 1, kAimLockedMiddle = 2, kEye = 3, kMenuFrame = 4, kMenuBar = 5 };  // the last two: the game's menu frame and bar

struct Sprite {
    int width = 0, height = 0;
    std::vector<std::uint32_t> rgba;  // straight alpha, 0..255; empty when the disc does not have it
};

const Sprite &get(Which which);

// The texture pack's picture for one of the game's 2D backdrops (outils/extraire.cpp names them <stem>_decor-<check>.png, in
// "Decors 2D"), its larger one; empty when the pack has none. stem: as LOADING_NAV_SKID (DATA/LOADING/NAV_SKID.BKG).
Sprite pack_backdrop(const std::string &stem);

}  // namespace ps2::lyoko::cursor
