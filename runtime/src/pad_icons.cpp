#include "ps2/pad_icons.hpp"
#include "ps2/lyoko.hpp"

#include <cmath>
#include <cstdlib>
#include <map>
#include <mutex>
#include <string>
#include <tuple>

#define STB_IMAGE_IMPLEMENTATION
#define STB_IMAGE_STATIC
#define STBI_ONLY_PNG
#include "../../third_party/stb/stb_image.h"

namespace ps2::pad_icons {
namespace {

std::string file_for(int style, int role) {
    static const char *const kPlay[] = {"ps5_cross_noir", "ps5_circle_noir", "ps5_square_noir", "ps5_triangle_noir"};
    static const char *const kXbox[] = {"xbox_a_couleur", "xbox_b_couleur", "xbox_x_couleur", "xbox_y_couleur"};  // white, coloured letters
    static const char *const kDeck[] = {"a_light", "b_light", "x_light", "y_light"};
    static const char *const kNintendo[] = {"a_light", "b_light", "y_light", "x_light"};  // A jumps (the game's cross), B is back
    // L1 and R1 (roles 4, 5): the pack's shoulder buttons (its PlayStation files are named the other way round: its "l2" draws L1; drawn black here, as its face buttons)
    static const char *const kPlayShoulders[] = {"ps5_l1_noir", "ps5_r1_noir"};
    static const char *const kXboxShoulders[] = {"lb_light", "rb_light"};
    static const char *const kDeckShoulders[] = {"steamdeck_l1_light", "steamdeck_r1_light"};
    static const char *const kNintendoShoulders[] = {"l_light", "r_light"};
    if (role < 0 || role > 5) return "";
    if (role >= 4 && style != 1)
        return style == 2 ? kXboxShoulders[role - 4] : style == 3 ? kPlayShoulders[role - 4] : style == 5 ? kDeckShoulders[role - 4] : style == 4 ? kNintendoShoulders[role - 4] : "";
    switch (style) {
    case 3: return kPlay[role];
    case 2: return kXbox[role];
    case 5: return kDeck[role];
    case 1: {  // the keyboard: the key the player set for that button
        std::string files;
        {
            std::lock_guard guard(ps2::lyoko::g_pad_keys_lock);
            files = ps2::lyoko::g_pad_key_files;
        }
        std::size_t from = 0;
        for (int i = 0; i < role && from != std::string::npos; ++i) from = files.find('|', from) == std::string::npos ? std::string::npos : files.find('|', from) + 1;
        if (from == std::string::npos) return "";
        const std::string key = files.substr(from, files.find('|', from) - from);
        return key.empty() ? "" : "clavier/" + key;
    }
    case 4: return kNintendo[role];
    default: return "";
    }
}

struct Image {
    int w = 0, h = 0;
    std::vector<std::uint32_t> px;
};

const Image *load(const std::string &name) {
    static std::mutex lock;
    static std::map<std::string, Image> cache;
    std::lock_guard guard(lock);
    auto it = cache.find(name);
    if (it != cache.end()) return it->second.w ? &it->second : nullptr;
    Image img;
    const char *dir = std::getenv("PS2_PAD_ICON_DIR");
    const std::string path = std::string(dir && *dir ? dir : "launcher/boutons") + "/" + name + ".png";
    int n = 0;
    if (unsigned char *data = stbi_load(path.c_str(), &img.w, &img.h, &n, 4)) {
        img.px.resize(static_cast<std::size_t>(img.w) * img.h);
        for (std::size_t i = 0; i < img.px.size(); ++i)
            img.px[i] = data[i * 4] | data[i * 4 + 1] << 8 | data[i * 4 + 2] << 16 | static_cast<std::uint32_t>(data[i * 4 + 3]) << 24;
        stbi_image_free(data);
    } else
        img = {};
    return cache.emplace(name, std::move(img)).first->second.w ? &cache[name] : nullptr;
}

}  // namespace

std::vector<std::uint32_t> picture(int style, int role, int size) {
    const std::string name = file_for(style, role);
    const Image *img = name.empty() ? nullptr : load(name);
    if (!img || size <= 0) return {};
    // an area average (the pictures are 128 pixels: going down to 14 or 28 must not lose the thin lines)
    std::vector<std::uint32_t> out(static_cast<std::size_t>(size) * size);
    // a picture that is not square keeps its shape, in the middle of the square
    const int side = std::max(img->w, img->h), ox = (side - img->w) / 2, oy = (side - img->h) / 2;
    const double k = static_cast<double>(side) / size;
    for (int y = 0; y < size; ++y)
        for (int x = 0; x < size; ++x) {
            double sum[4] = {}, wsum = 0;
            const int x0 = static_cast<int>(x * k), x1 = std::max(x0 + 1, static_cast<int>((x + 1) * k));
            const int y0 = static_cast<int>(y * k), y1 = std::max(y0 + 1, static_cast<int>((y + 1) * k));
            for (int j = y0; j < y1 && j < side; ++j)
                for (int i = x0; i < x1 && i < side; ++i) {
                    const int pi = i - ox, pj = j - oy;
                    const std::uint32_t p = pi >= 0 && pj >= 0 && pi < img->w && pj < img->h ? img->px[static_cast<std::size_t>(pj) * img->w + pi] : 0u;
                    const double a = (p >> 24) / 255.0;
                    for (int c = 0; c < 3; ++c) sum[c] += (p >> (8 * c) & 255) * a;
                    sum[3] += a;
                    wsum += 1;
                }
            const double a = wsum ? sum[3] / wsum : 0;
            std::uint32_t v = static_cast<std::uint32_t>(std::lround(a * 255)) << 24;
            if (sum[3] > 0)
                for (int c = 0; c < 3; ++c) v |= static_cast<std::uint32_t>(std::lround(sum[c] / sum[3])) << (8 * c);
            out[static_cast<std::size_t>(y) * size + x] = v;
        }
    return out;
}

}  // namespace ps2::pad_icons
