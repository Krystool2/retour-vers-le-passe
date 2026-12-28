#pragma once

#include <cstdint>
#include <string>
#include <vector>

// The player's own copies of the game's films (larger ones, made from the disc's): LYO_FILMS is a folder of video files named after
// the game's (V19.mp4, V19_x4.mov ...). While the game plays one, its pictures are shown in place of the game's, one for one: the sound,
// the subtitles and the timing stay the game's. ffmpeg reads the files.
namespace ps2::film {

void opened(const std::string &disc_path);  // the game looks up a file on the disc (any thread)
// The game has decoded its next picture; it sends the last one to the graphics memory, up to several times each (emulation thread)
void decoded();
bool playing();  // the game decoded a film picture in the last half second
long long ms_since_picture();  // since the last film picture was decoded (milliseconds)
void sent();
// The game has put its next film picture in the graphics memory (graphics thread, once for each sent()): the same one of the player's film, RGBA with alpha
// 128, `width` x `height` = 512 x 384 times a whole number up to `most`; null: the game's own is shown.
const std::uint8_t *next_picture(unsigned most, unsigned &width, unsigned &height);
// The last picture shown of the player's film (RGBA, whole alpha; 512 x 384 times its scale): after a film, while the game still has
// its own last picture of it (at the disc's size) on the screen, this one is shown in its place. False: none.
bool last_picture(std::vector<std::uint32_t> &rgba, unsigned &width, unsigned &height);

// A transition film the player shows itself, over the window, while the game loads (on Wii these films hide the loading; the PlayStation 2
// showed a black screen and played them after). The disc's own film: pictures by ffmpeg, the sound by the system's player.
void overlay_window(bool shown);                   // window thread: a window that can show it is there
bool overlay_start(const std::string &disc_path);  // emulation thread, e.g. "VIDEO\\TRANS\\V97.PSS"; false: not possible here
bool overlay_playing();
void overlay_wait();                               // emulation thread: until the film has ended (the window thread shows it meanwhile)
bool overlay_holding();                            // the emulation thread waits in overlay_wait
// Window thread: the picture to show now, for a window of w x h pixels (4:3, as high as the window); false: no film (any more).
// `changed`: another picture than the last call's.
bool overlay_frame(unsigned w, unsigned h, const std::uint32_t *&rgba, unsigned &width, unsigned &height, bool &changed);

}  // namespace ps2::film
