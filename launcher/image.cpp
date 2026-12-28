// Retour vers le Passe : the buttons' pictures (launcher/boutons, CC0) for the launcher's bottom bar.
#include <cmath>
#include <cstdint>
#include <map>
#include <string>
#include <vector>

#define STB_IMAGE_IMPLEMENTATION
#define STB_IMAGE_STATIC
#define STBI_ONLY_PNG
#include "../third_party/stb/stb_image.h"

namespace launcher_images {

// the picture `name` from `folder`, `size` pixels square (area average), RGBA straight alpha; empty when missing
std::vector<std::uint32_t> button(const std::string &folder, const std::string &name, int size) {
    static std::map<std::string, std::pair<int, std::vector<std::uint32_t>>> files;
    auto it = files.find(name);
    if (it == files.end()) {
        int w = 0, h = 0, n = 0;
        std::vector<std::uint32_t> px;
        if (unsigned char *d = stbi_load((folder + "/" + name + ".png").c_str(), &w, &h, &n, 4)) {
            if (w == h) {
                px.resize(static_cast<std::size_t>(w) * h);
                for (std::size_t i = 0; i < px.size(); ++i) px[i] = d[i * 4] | d[i * 4 + 1] << 8 | d[i * 4 + 2] << 16 | static_cast<std::uint32_t>(d[i * 4 + 3]) << 24;
            }
            stbi_image_free(d);
        }
        it = files.emplace(name, std::make_pair(px.empty() ? 0 : w, std::move(px))).first;
    }
    const int src = it->second.first;
    const std::vector<std::uint32_t> &img = it->second.second;
    if (!src || size <= 0) return {};
    std::vector<std::uint32_t> out(static_cast<std::size_t>(size) * size);
    const double k = static_cast<double>(src) / size;
    for (int y = 0; y < size; ++y)
        for (int x = 0; x < size; ++x) {
            double s[3] = {}, a = 0, cnt = 0;
            for (int j = static_cast<int>(y * k); j < std::max(static_cast<int>(y * k) + 1, static_cast<int>((y + 1) * k)) && j < src; ++j)
                for (int i = static_cast<int>(x * k); i < std::max(static_cast<int>(x * k) + 1, static_cast<int>((x + 1) * k)) && i < src; ++i) {
                    const std::uint32_t p = img[static_cast<std::size_t>(j) * src + i];
                    const double pa = (p >> 24) / 255.0;
                    for (int c = 0; c < 3; ++c) s[c] += (p >> (8 * c) & 255) * pa;
                    a += pa, cnt += 1;
                }
            std::uint32_t v = static_cast<std::uint32_t>(std::lround(cnt ? a / cnt * 255 : 0)) << 24;
            if (a > 0)
                for (int c = 0; c < 3; ++c) v |= static_cast<std::uint32_t>(std::lround(s[c] / a)) << (8 * c);
            out[static_cast<std::size_t>(y) * size + x] = v;
        }
    return out;
}

}  // namespace launcher_images
