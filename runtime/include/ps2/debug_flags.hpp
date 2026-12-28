#pragma once
// The debugging switches (environment variables), read once at start: they are looked at in the paths every frame or every draw
// takes, where a getenv each time costs (it walks the whole environment).
#include <cstdlib>

namespace ps2::dbg {
inline const bool debug = std::getenv("LYO_DEBUG") != nullptr;      // what the hooks and the window see
inline const bool debug2 = std::getenv("LYO_DEBUG2") != nullptr;    // more of it
inline const bool debug3 = std::getenv("LYO_DEBUG3") != nullptr;    // every draw
inline const bool holomap = std::getenv("LYO_HOLODBG") != nullptr;  // the supercomputer's map
inline const bool camera = std::getenv("LYO_CAMDBG") != nullptr;    // the camera while the mouse aims
inline const bool squeeze = std::getenv("LYO_SQDBG") != nullptr;    // 16:9 out of the levels: the pictures drawn
}  // namespace ps2::dbg
