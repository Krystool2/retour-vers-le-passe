#pragma once
// The buttons' pictures (launcher/boutons: Mr. Breakfast's Free Prompts, CC0): the game's icons, the films' "skip" prompt and the
// quick menu show the button of the player's controller. Folder: PS2_PAD_ICON_DIR, else launcher/boutons from the current folder.
#include <cstdint>
#include <vector>

namespace ps2::pad_icons {

// style: 2 Xbox, 3 PlayStation, 4 Nintendo, 5 Steam Deck; role: 0 cross, 1 circle, 2 square, 3 triangle (the game's buttons; on a
// Nintendo controller cross is A, circle B, square Y, triangle X). RGBA (red first), `size` x `size`, straight alpha; empty: none.
std::vector<std::uint32_t> picture(int style, int role, int size);

}  // namespace ps2::pad_icons
