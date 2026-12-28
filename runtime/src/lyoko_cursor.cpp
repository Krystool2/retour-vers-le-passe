#include "ps2/lyoko_cursor.hpp"

#include "ps2/disc.hpp"

#include <algorithm>
#include <cstdlib>
#include <filesystem>
#include <cstdio>
#include <cstring>
#include <map>
#include <mutex>
#include <optional>
#include <string>

#define STB_IMAGE_IMPLEMENTATION
#define STB_IMAGE_STATIC
#define STBI_ONLY_PNG
#include "../../third_party/stb/stb_image.h"

namespace ps2::lyoko::cursor {
namespace {

using Bytes = std::vector<std::uint8_t>;

std::uint32_t le32(const std::uint8_t *p) { return p[0] | p[1] << 8 | p[2] << 16 | static_cast<std::uint32_t>(p[3]) << 24; }

Bytes file(const std::string &path) {
    const std::optional<disc::Entry> e = disc::find(path);
    if (!e || e->directory) return {};
    Bytes b((e->size + disc::kSector - 1) / disc::kSector * disc::kSector);
    if (b.empty() || !disc::read(e->sector, static_cast<std::uint32_t>(b.size() / disc::kSector), b.data())) return {};
    b.resize(e->size);
    return b;
}

// the game's files: 8 bytes (packed size or 0, real size), then LZSS (a window of 4096, starting at 0xFEE)
Bytes unpack(const Bytes &raw) {
    if (raw.size() < 8) return {};
    const std::size_t packed = le32(&raw[0]), size = le32(&raw[4]);
    if (!packed) return Bytes(raw.begin() + 8, raw.begin() + std::min(raw.size(), size + 8));
    std::uint8_t window[4096] = {};
    unsigned at = 0xFEE;
    Bytes out;
    out.reserve(size);
    const std::size_t end = std::min(raw.size(), packed + 8);
    const auto put = [&](std::uint8_t v) { out.push_back(v); window[at] = v; at = (at + 1) & 4095; };
    for (std::size_t i = 8; i < end;) {
        const unsigned flags = raw[i++];
        for (int bit = 0; bit < 8 && i < end; ++bit) {
            if (flags >> bit & 1) { put(raw[i++]); continue; }
            if (i + 1 >= end) { i = end; break; }
            unsigned pos = raw[i] | (raw[i + 1] & 0xF0) << 4;
            const unsigned n = (raw[i + 1] & 15) + 3;
            i += 2;
            for (unsigned k = 0; k < n; ++k) put(window[pos++ & 4095]);
        }
    }
    if (out.size() > size) out.resize(size);
    return out;
}

// one 256 x 256 page of 32-bit pixels (PS2 alpha, 0x80 opaque), checked against the FNV-1a of its bytes
struct Page {
    const char *folder, *level;
    unsigned entry;
    std::uint64_t check;
    const char *name;  // the texture's name in a texture pack (Textures/<serial>/replacements, any size): the pack's drawing wins
};
constexpr Page kAimPage = {"DATA/COMMON/L254/", "L254", 61, 0x7D0B12A7D82C5346ull, "63e2cc984edeed87"};
constexpr Page kEyePage = {"DATA/COMMON/L254/", "L254", 30, 0x8E1B8D12F668366Eull, "a1d51384f8851cb3"};

// the player's texture pack: its picture of that page (a bigger one is sharper), RGBA straight alpha, square
struct Picture {
    int size = 0;
    std::vector<std::uint32_t> px;
};
const Picture &from_pack(const Page &p) {
    static std::map<std::string, Picture> found;
    auto it = found.find(p.name);
    if (it != found.end()) return it->second;
    Picture pic;
    if (const char *root = std::getenv("PS2_GS_TEXTURES"); root && *root) {
        std::error_code ec;
        for (auto e = std::filesystem::recursive_directory_iterator(root, ec); !ec && e != std::filesystem::recursive_directory_iterator(); e.increment(ec)) {
            const std::filesystem::path &path = e->path();
            const std::string file = path.filename().string();
            if (path.parent_path().string().find("replacements") == std::string::npos || file.find(p.name) == std::string::npos || path.extension() != ".png") continue;
            int w = 0, h = 0, n = 0;
            if (unsigned char *d = stbi_load(path.string().c_str(), &w, &h, &n, 4)) {
                if (w == h && w >= 256) {
                    pic.size = w;
                    pic.px.resize(static_cast<std::size_t>(w) * h);
                    std::memcpy(pic.px.data(), d, pic.px.size() * 4);
                    std::fprintf(stderr, "[cursor] %s: the texture pack's picture (%d x %d)\n", p.name, w, h);
                }
                stbi_image_free(d);
            }
            break;
        }
    }
    return found.emplace(p.name, std::move(pic)).first->second;
}

const Bytes &page(const Page &p) {
    static std::map<std::string, Bytes> pages;
    const std::string key = std::string(p.level) + "/" + std::to_string(p.entry);
    auto it = pages.find(key);
    if (it != pages.end()) return it->second;
    Bytes out;
    const Bytes tin = unpack(file(std::string(p.folder) + p.level + "TIN.PC")), gfx = unpack(file(std::string(p.folder) + p.level + "GFX.PC"));
    std::vector<const std::uint8_t *> entries;
    for (std::size_t at = tin.size(); at >= 16 + 28 && le32(&tin[at - 16]) >> 28 == 8; at -= 16) entries.insert(entries.begin(), &tin[at - 16]);
    if (p.entry < entries.size()) {
        const std::uint8_t *e = entries[p.entry];
        const std::uint32_t flags = le32(e), size = le32(e + 4), w = le32(e + 8), at = le32(e + 12);
        if ((flags & 4) && w == 256 && size == 256 * 256 * 4 && std::uint64_t{at} + size <= gfx.size()) {
            std::uint64_t h = 0xCBF29CE484222325ull;
            for (std::uint32_t k = 0; k < size; ++k) h = (h ^ gfx[at + k]) * 0x100000001B3ull;
            if (h == p.check) out.assign(gfx.begin() + at, gfx.begin() + at + size);
        }
    }
    std::fprintf(stderr, "[cursor] %s page %u: %s\n", p.level, p.entry, out.empty() ? "not found on this disc" : "read from the disc");
    return pages.emplace(key, std::move(out)).first->second;
}

Sprite cut(const Page &p, int x0, int y0, int x1, int y1) {
    Sprite s;
    if (const Picture &pack = from_pack(p); pack.size) {  // the same place, at the pack's size
        const int k = pack.size / 256;
        s.width = (x1 - x0) * k;
        s.height = (y1 - y0) * k;
        s.rgba.resize(static_cast<std::size_t>(s.width) * s.height);
        for (int y = 0; y < s.height; ++y)
            std::memcpy(&s.rgba[static_cast<std::size_t>(y) * s.width], &pack.px[static_cast<std::size_t>(y0 * k + y) * pack.size + x0 * k], s.width * 4);
        return s;
    }
    const Bytes &px = page(p);
    if (px.empty()) return s;
    s.width = x1 - x0;
    s.height = y1 - y0;
    s.rgba.resize(static_cast<std::size_t>(s.width) * s.height);
    for (int y = 0; y < s.height; ++y)
        for (int x = 0; x < s.width; ++x) {
            const std::uint8_t *q = &px[4 * (static_cast<std::size_t>(y0 + y) * 256 + x0 + x)];
            const std::uint32_t a = std::min(255, q[3] * 2);
            s.rgba[static_cast<std::size_t>(y) * s.width + x] = q[0] | q[1] << 8 | q[2] << 16 | a << 24;
        }
    return s;
}

}  // namespace

const Sprite &get(Which which) {
    static std::mutex lock;
    static std::map<int, Sprite> sprites;
    std::lock_guard guard(lock);
    auto it = sprites.find(which);
    if (it != sprites.end()) return it->second;
    Sprite s;
    switch (which) {
    case kAim: s = cut(kAimPage, 5, 13, 58, 52); break;            // the white brackets around a small ring
    case kAimLocked: s = cut(kAimPage, 67, 13, 124, 52); break;    // the red brackets, turning on an enemy
    case kAimLockedMiddle: s = cut(kAimPage, 84, 80, 108, 108); break;
    case kEye: s = cut(kEyePage, 143, 142, 189, 207); break;       // the white eye, at the school and the factory
    case kMenuFrame: s = cut(kEyePage, 1, 1, 192, 138); break;     // the menus' glass panel
    case kMenuBar: s = cut(kEyePage, 3, 200, 160, 239); break;     // a menu line
    }
    return sprites.emplace(which, std::move(s)).first->second;
}

Sprite pack_backdrop(const std::string &stem) {
    Sprite out;
    const char *root = std::getenv("PS2_GS_TEXTURES");
    if (!root || !*root) return out;
    const std::string want = stem + "_decor-";
    std::error_code ec;
    for (auto e = std::filesystem::recursive_directory_iterator(root, ec); !ec && e != std::filesystem::recursive_directory_iterator(); e.increment(ec)) {
        const std::filesystem::path &path = e->path();
        const std::string file = path.filename().string();
        if (file.compare(0, want.size(), want) || path.extension() != ".png" || path.parent_path().string().find("replacements") == std::string::npos) continue;
        int w = 0, h = 0, n = 0;
        if (unsigned char *d = stbi_load(path.string().c_str(), &w, &h, &n, 4)) {
            out.width = w, out.height = h;
            out.rgba.resize(static_cast<std::size_t>(w) * h);
            std::memcpy(out.rgba.data(), d, out.rgba.size() * 4);
            stbi_image_free(d);
            std::fprintf(stderr, "[loading] %s: the texture pack's picture (%d x %d)\n", stem.c_str(), w, h);
        }
        break;
    }
    return out;
}

}  // namespace ps2::lyoko::cursor
