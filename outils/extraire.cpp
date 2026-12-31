// Code Lyoko (PS2, SLES-55172): pulls the textures, the 2D backgrounds and the films off the disc, without running the game.
//   extraire textures <disc.iso> <Textures/SLES-55172 folder>
//   extraire videos   <disc.iso> <Cinematiques folder> <ffmpeg> [50]
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <map>
#include <set>
#include <string>
#include <vector>

#include "zlib_secours.hpp"
#include "commande.hpp"

#define XXH_INLINE_ALL
#include "xxhash.h"

namespace fs = std::filesystem;
using Bytes = std::vector<std::uint8_t>;

namespace {

std::uint32_t le32(const std::uint8_t *p) { return p[0] | p[1] << 8 | p[2] << 16 | static_cast<std::uint32_t>(p[3]) << 24; }
std::uint64_t hash(const void *p, std::size_t n) { return XXH3_64bits(p, n); }
std::string hex16(std::uint64_t v) {
    char t[20];
    std::snprintf(t, sizeof t, "%016llx", static_cast<unsigned long long>(v));
    return t;
}

struct Disc {
    std::FILE *f = nullptr;
    std::map<std::string, std::pair<std::uint32_t, std::uint32_t>> files;
    Bytes read(std::uint64_t at, std::size_t n) {
        Bytes b(n);
#ifdef _WIN32
        _fseeki64(f, static_cast<long long>(at), SEEK_SET);
#else
        fseeko(f, static_cast<off_t>(at), SEEK_SET);
#endif
        b.resize(std::fread(b.data(), 1, n, f));
        return b;
    }
    void walk(std::uint32_t lba, std::uint32_t size, const std::string &path) {
        const Bytes d = read(std::uint64_t{lba} * 2048, size);
        for (std::size_t i = 0; i + 33 < d.size();) {
            const unsigned k = d[i];
            if (!k) { i = (i / 2048 + 1) * 2048; continue; }
            if (i + k > d.size()) break;
            std::string name(reinterpret_cast<const char *>(&d[i + 33]), d[i + 32]);
            const std::uint32_t l = le32(&d[i + 2]), s = le32(&d[i + 10]);
            if (name.size() > 1 || static_cast<unsigned char>(name[0]) > 1) {
                name = name.substr(0, name.find(';'));
                if (d[i + 25] & 2) walk(l, s, path + name + "/");
                else files[path + name] = {l, s};
            }
            i += k;
        }
    }
    bool open(const char *p) {
        f = std::fopen(p, "rb");
        if (!f) return false;
        const Bytes v = read(16 * 2048, 2048);
        if (v.size() < 2048 || std::memcmp(&v[1], "CD001", 5)) return false;
        walk(le32(&v[156 + 2]), le32(&v[156 + 10]), "");
        return !files.empty();
    }
    Bytes get(const std::string &n) {
        const auto it = files.find(n);
        return it == files.end() ? Bytes{} : read(std::uint64_t{it->second.first} * 2048, it->second.second);
    }
};

// Game files: 8 bytes (packed size or 0, real size), then LZSS (4096-byte window, starting at 0xFEE).
Bytes unpack(const Bytes &raw) {
    if (raw.size() < 8) return {};
    const std::size_t packed = le32(&raw[0]), size = le32(&raw[4]);
    if (!packed) return Bytes(raw.begin() + 8, raw.end());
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

// ---- GS memory: a 256-byte block holds 8 x 8 32-bit pixels, or 16 x 16 8-bit ones
constexpr std::uint8_t kColumn32[2][8] = {{0, 1, 4, 5, 8, 9, 12, 13}, {2, 3, 6, 7, 10, 11, 14, 15}};
constexpr std::uint8_t kColumn8[8][16] = {
    {0, 4, 16, 20, 32, 36, 48, 52, 2, 6, 18, 22, 34, 38, 50, 54}, {8, 12, 24, 28, 40, 44, 56, 60, 10, 14, 26, 30, 42, 46, 58, 62},
    {33, 37, 49, 53, 1, 5, 17, 21, 35, 39, 51, 55, 3, 7, 19, 23}, {41, 45, 57, 61, 9, 13, 25, 29, 43, 47, 59, 63, 11, 15, 27, 31},
    {96, 100, 112, 116, 64, 68, 80, 84, 98, 102, 114, 118, 66, 70, 82, 86}, {104, 108, 120, 124, 72, 76, 88, 92, 106, 110, 122, 126, 74, 78, 90, 94},
    {65, 69, 81, 85, 97, 101, 113, 117, 67, 71, 83, 87, 99, 103, 115, 119}, {73, 77, 89, 93, 105, 109, 121, 125, 75, 79, 91, 95, 107, 111, 123, 127}};

// w x h 32-bit pixels -> blocks, row by row
Bytes blocks32(const std::uint8_t *px, unsigned w, unsigned h) {
    Bytes out(std::size_t{w} * h * 4);
    std::uint8_t *o = out.data();
    for (unsigned by = 0; by < h; by += 8)
        for (unsigned bx = 0; bx < w; bx += 8, o += 256)
            for (unsigned y = 0; y < 8; ++y)
                for (unsigned x = 0; x < 8; ++x) std::memcpy(o + 4 * (kColumn32[y & 1][x] + 16 * (y >> 1)), px + 4 * (std::size_t{by + y} * w + bx + x), 4);
    return out;
}
Bytes indices8(const Bytes &blocks, unsigned w, unsigned h) {
    Bytes out(std::size_t{w} * h);
    const std::uint8_t *b = blocks.data();
    for (unsigned by = 0; by < h; by += 16)
        for (unsigned bx = 0; bx < w; bx += 16, b += 256)
            for (unsigned y = 0; y < 16; ++y)
                for (unsigned x = 0; x < 16; ++x) out[std::size_t{by + y} * w + bx + x] = b[kColumn8[y & 7][x] + (y >= 8 ? 128 : 0)];
    return out;
}

bool png(const fs::path &path, unsigned w, unsigned h, const std::uint8_t *rgba, unsigned channels) {
    Bytes raw;
    raw.reserve((std::size_t{w} * channels + 1) * h);
    for (unsigned y = 0; y < h; ++y) {
        raw.push_back(0);
        raw.insert(raw.end(), rgba + std::size_t{y} * w * channels, rgba + std::size_t{y + 1} * w * channels);
    }
    uLongf n = compressBound(raw.size());
    Bytes z(n);
    if (compress2(z.data(), &n, raw.data(), raw.size(), 6) != Z_OK) return false;
    std::FILE *f = std::fopen(path.string().c_str(), "wb");
    if (!f) return false;
    const auto be = [](std::uint8_t *p, std::uint32_t v) { p[0] = v >> 24; p[1] = v >> 16; p[2] = v >> 8; p[3] = v; };
    const auto chunk = [&](const char *name, const std::uint8_t *d, std::uint32_t len) {
        std::uint8_t t[8];
        be(t, len);
        std::memcpy(t + 4, name, 4);
        std::fwrite(t, 1, 8, f);
        std::fwrite(d, 1, len, f);
        uLong sum = crc32(0, t + 4, 4);
        if (len) sum = crc32(sum, d, len);
        be(t, static_cast<std::uint32_t>(sum));
        std::fwrite(t, 1, 4, f);
    };
    std::fwrite("\x89PNG\r\n\x1a\n", 1, 8, f);
    std::uint8_t head[13] = {};
    be(head, w);
    be(head + 4, h);
    head[8] = 8;
    head[9] = channels == 4 ? 6 : 2;
    chunk("IHDR", head, 13);
    chunk("IDAT", z.data(), static_cast<std::uint32_t>(n));
    chunk("IEND", nullptr, 0);
    return std::fclose(f) == 0;
}

int log2i(unsigned v) { int n = 0; while (v >>= 1) ++n; return n; }

struct Texture {
    unsigned width = 0;
    bool direct = false;
    Bytes data;
    std::set<std::string> zones;
    std::string first;
};

int textures(Disc &disc, const fs::path &out) {
    std::map<std::string, std::string> names;  // L14 -> 5TERRITOIRE1
    {
        const Bytes cfg = disc.get("LEVELS.CFG");
        std::string line;
        for (std::uint8_t c : cfg) {
            if (c != '\n' && c != '\r') { line += static_cast<char>(c); continue; }
            unsigned n;
            char name[96];
            if (std::sscanf(line.c_str(), "L%u_%90[A-Za-z0-9_]", &n, name) == 2) {
                std::string s = name;
                if (!s.compare(0, 6, "LEVEL_")) s = s.substr(6);
                names["L" + std::to_string(n)] = s;
            }
            line.clear();
        }
    }
    std::map<std::uint64_t, Texture> all;
    for (const auto &[path, where] : disc.files) {
        if (path.size() < 7 || path.compare(path.size() - 6, 6, "TIN.PC")) continue;
        const Bytes tin = unpack(disc.get(path)), gfx = unpack(disc.get(path.substr(0, path.size() - 6) + "GFX.PC"));
        const std::size_t slash = path.rfind('/');
        const std::string level = path.substr(slash + 1, path.size() - slash - 7);
        const std::string zone = names.count(level) ? level + "_" + names[level] : level;
        unsigned number = static_cast<unsigned>(tin.size() / 16);
        std::vector<const std::uint8_t *> entries;
        for (std::size_t at = tin.size(); at >= 16 + 28 && le32(&tin[at - 16]) >> 28 == 8; at -= 16) entries.insert(entries.begin(), &tin[at - 16]);
        number = 0;
        for (const std::uint8_t *e : entries) {
            const unsigned flags = le32(e), size = le32(e + 4), w = le32(e + 8), at = le32(e + 12), index = number++;
            const bool direct = flags & 4;
            if (at == 0xFFFFFFFFu || std::uint64_t{at} + size > gfx.size() || w < 16 || w > 1024 || (w & (w - 1)) || size < (direct ? w * w * 4 : 1024 + w * w)) continue;
            Bytes data(gfx.begin() + at, gfx.begin() + at + size);
            Texture &t = all[hash(data.data(), data.size())];
            if (t.data.empty()) {
                t.width = w;
                t.direct = direct;
                t.data = std::move(data);
                t.first = level + "_" + (index < 10 ? "00" : index < 100 ? "0" : "") + std::to_string(index);
            }
            t.zones.insert(zone);
        }
    }
    const fs::path pictures = out / "originales";
    std::error_code ec;
    fs::create_directories(pictures, ec);
    fs::create_directories(out / "replacements", ec);
    std::FILE *list = std::fopen((out / "noms.txt").string().c_str(), "wb");
    if (!list) { std::fprintf(stderr, "Impossible d'ecrire dans %s\n", out.string().c_str()); return 1; }
    std::fprintf(list, "# fichier du jeu, ne pas modifier: image, niveau de detail, nom de la texture, palette, format\n");
    unsigned written = 0;
    for (const auto &[id, t] : all) {
        const unsigned w = t.width;
        const fs::path folder = pictures / (t.zones.size() > 1 ? std::string("Commun") : *t.zones.begin());
        fs::create_directories(folder, ec);
        Bytes rgba(std::size_t{w} * w * 4);
        if (t.direct) {
            std::copy_n(t.data.begin(), rgba.size(), rgba.begin());
            const Bytes b = blocks32(t.data.data(), w, w);
            std::fprintf(list, "%s 0 %llx 0 %08x\n", hex16(id).c_str(), static_cast<unsigned long long>(hash(b.data(), b.size())), log2i(w) << 6 | log2i(w) << 10);
        } else {
            std::uint32_t palette[256];
            for (unsigned i = 0; i < 256; ++i) palette[i] = le32(&t.data[4 * ((i & ~0x18u) | (i & 8) << 1 | (i & 16) >> 1)]);
            const std::uint64_t colours = hash(palette, sizeof palette);
            std::vector<Bytes> levels;
            std::size_t at = 1024;
            for (unsigned lw = w; lw >= 8 && at + std::max(256u, lw * lw) <= t.data.size(); lw /= 2) {
                if (lw < 16) levels.emplace_back(t.data.begin() + at, t.data.begin() + at + lw * lw);
                else levels.push_back(blocks32(&t.data[at], lw / 2, lw / 2));
                at += std::max(256u, lw * lw);
            }
            const Bytes index = indices8(levels[0], w, w);
            for (std::size_t i = 0; i < index.size(); ++i) std::memcpy(&rgba[4 * i], &palette[index[i]], 4);
            for (std::size_t i = 0; i < levels.size(); ++i) {
                Bytes run;
                const unsigned l = log2i(w) - static_cast<unsigned>(i);
                for (std::size_t j = i; j < levels.size(); ++j) {
                    run.insert(run.end(), levels[j].begin(), levels[j].end());
                    std::fprintf(list, "%s %zu %llx %llx %08x\n", hex16(id).c_str(), i, static_cast<unsigned long long>(hash(run.data(), run.size())),
                                 static_cast<unsigned long long>(colours), 0x13u | l << 6 | l << 10);
                }
            }
        }
        bool clear = false;
        for (std::size_t i = 3; i < rgba.size(); i += 4) {
            rgba[i] = static_cast<std::uint8_t>(std::min(rgba[i] * 2, 255));
            clear = clear || rgba[i] < 254;
        }
        if (!clear) {  // no transparency: easier for upscaling tools
            Bytes rgb(std::size_t{w} * w * 3);
            for (std::size_t i = 0; i < std::size_t{w} * w; ++i) std::memcpy(&rgb[3 * i], &rgba[4 * i], 3);
            written += png(folder / (t.first + "_lyoko-" + hex16(id) + ".png"), w, w, rgb.data(), 3);
        } else
            written += png(folder / (t.first + "_lyoko-" + hex16(id) + ".png"), w, w, rgba.data(), 4);
    }
    std::fclose(list);
    unsigned backs = 0;
    std::set<std::uint64_t> seen;
    fs::create_directories(pictures / "Decors 2D", ec);
    for (const auto &[path, where] : disc.files) {
        if (path.size() < 4 || path.compare(path.size() - 4, 4, ".BKG")) continue;
        const Bytes d = disc.get(path);
        if (d.size() < 18 + 512 * 384 * 3 || d[2] != 2 || d[16] != 24) continue;
        const unsigned w = d[12] | d[13] << 8, h = d[14] | d[15] << 8;
        if (w != 512 || h != 384) continue;
        Bytes rgb(std::size_t{w} * h * 3);
        for (unsigned y = 0; y < h; ++y) {
            const std::uint8_t *s = &d[18 + std::size_t{d[17] & 0x20 ? y : h - 1 - y} * w * 3];
            for (unsigned x = 0; x < w; ++x)
                for (int c = 0; c < 3; ++c) rgb[(std::size_t{y} * w + x) * 3 + c] = s[3 * x + 2 - c];
        }
        const std::uint64_t id = hash(rgb.data(), std::size_t{w} * (h - 1) * 3);  // without the last row, which the game does not always upload
        if (!seen.insert(id).second) continue;
        std::string name = path.substr(5, path.size() - 9);
        std::replace(name.begin(), name.end(), '/', '_');
        backs += png(pictures / "Decors 2D" / (name + "_decor-" + hex16(id) + ".png"), w, h, rgb.data(), 3);
    }
    std::printf("%u textures et %u decors 2D ecrits.\n", written, backs);
    return 0;
}

// A film: MPEG-2 512 x 384 and two PCM tracks (0 English, 1 French) in a program stream.
bool split(const Bytes &d, const fs::path &video, const fs::path &sound, int track) {
    std::FILE *v = std::fopen(video.string().c_str(), "wb");
    if (!v) return false;
    Bytes pcm;
    unsigned rate = 48000, channels = 2, interleave = 512;
    bool head = false;
    std::size_t pictures = 0;
    for (std::size_t i = 0; i + 14 <= d.size();) {
        if (d[i] || d[i + 1] || d[i + 2] != 1) { ++i; continue; }
        const std::uint8_t s = d[i + 3];
        if (s == 0xBA) { i += 14 + (d[i + 13] & 7); continue; }
        if (s == 0xB9) break;
        const std::size_t n = d[i + 4] << 8 | d[i + 5], end = std::min(d.size(), i + 6 + n), body = i + 9 + d[i + 8];
        if (s == 0xE0 && body < end) {
            std::fwrite(&d[body], 1, end - body, v);
            ++pictures;
        } else if (s == 0xBD && body + 4 < end && d[body] == 0xFF && d[body + 1] == 0xA0 && d[body + 3] == track) {
            std::size_t at = body + 4;
            if (!head && at + 40 <= end && !std::memcmp(&d[at], "SShd", 4)) {
                rate = le32(&d[at + 12]);
                channels = le32(&d[at + 16]);
                interleave = le32(&d[at + 20]);
                at += 40;
                head = true;
            }
            pcm.insert(pcm.end(), d.begin() + static_cast<std::ptrdiff_t>(at), d.begin() + static_cast<std::ptrdiff_t>(end));
        }
        i = end;
    }
    std::fclose(v);
    std::FILE *f = std::fopen(sound.string().c_str(), "wb");
    if (!f) return false;
    if (channels == 2 && interleave) {  // one packet left, one packet right -> interleaved samples
        Bytes out;
        out.reserve(pcm.size());
        for (std::size_t b = 0; b + 2 * interleave <= pcm.size(); b += 2 * interleave)
            for (unsigned k = 0; k + 1 < interleave; k += 2)
                for (unsigned c = 0; c < 2; ++c) { out.push_back(pcm[b + c * interleave + k]); out.push_back(pcm[b + c * interleave + k + 1]); }
        pcm.swap(out);
    }
    std::uint8_t h[44];
    const auto put = [&](int at, std::uint32_t x, int n) { for (int k = 0; k < n; ++k) h[at + k] = static_cast<std::uint8_t>(x >> 8 * k); };
    std::memcpy(h, "RIFF....WAVEfmt ", 16);
    std::memcpy(h + 36, "data", 4);
    put(4, static_cast<std::uint32_t>(pcm.size() + 36), 4);
    put(16, 16, 4); put(20, 1, 2); put(22, channels, 2); put(24, rate, 4); put(28, rate * channels * 2, 4); put(32, channels * 2, 2); put(34, 16, 2);
    put(40, static_cast<std::uint32_t>(pcm.size()), 4);
    std::fwrite(h, 1, 44, f);
    std::fwrite(pcm.data(), 1, pcm.size(), f);
    return std::fclose(f) == 0 && pictures;
}

std::string quoted(const std::string &s) {
    std::string q = "'";
    for (char c : s) q += c == '\'' ? std::string("'\\''") : std::string(1, c);
    return q + "'";
}

int videos(Disc &disc, const fs::path &out, const std::string &ffmpeg, bool pal, const std::string &only) {
    std::error_code ec;
    const fs::path from = out / "originales", to = out / "upscalees", work = out / ".travail";
    fs::create_directories(from, ec);
    fs::create_directories(to, ec);
    fs::create_directories(work, ec);
    std::vector<std::string> list;
    for (const auto &[path, where] : disc.files) {
        if (path.size() < 5 || path.compare(path.size() - 4, 4, ".PSS")) continue;
        const std::string stem = fs::path(path).stem().string();
        if ((stem.find("_PAL") != std::string::npos) != pal || !stem.compare(0, 3, "OLD")) continue;
        if (only.empty() || stem == only) list.push_back(path);
    }
    unsigned done = 0, failed = 0, k = 0;
    for (const std::string &path : list) {
        const std::string stem = fs::path(path).stem().string();
        const fs::path mp4 = from / (stem + ".mp4"), part = work / (stem + ".mp4"), m2v = work / (stem + ".m2v"), wav = work / (stem + ".wav");
        std::printf("[%u/%zu] %s\n", ++k, list.size(), stem.c_str());
        std::fflush(stdout);
        if (fs::exists(mp4)) { ++done; continue; }  // already done: the tool can be run again without starting over
        if (!split(disc.get(path), m2v, wav, 1)) { ++failed; continue; }
        const std::string command = quoted(ffmpeg) + " -nostdin -v error -y -r " + (pal ? "25" : "30000/1001") + " -i " + quoted(m2v.string()) + " -i " + quoted(wav.string()) +
                                    " -c:v libx264 -preset medium -crf 10 -pix_fmt yuv420p -c:a aac -b:a 256k -movflags +faststart " + quoted(part.string());
        if (commande::run(command) == 0 && fs::exists(part)) {
            fs::rename(part, mp4, ec);
            ++done;
        } else
            ++failed;
        // keep the work folder small; where nothing can be deleted, files are emptied instead
        for (const fs::path &p : {m2v, wav}) if (!fs::remove(p, ec)) if (std::FILE *f = std::fopen(p.string().c_str(), "wb")) std::fclose(f);
    }
    std::printf("%u cinematiques en mp4, %u en echec.\n", done, failed);
    return failed ? 1 : 0;
}

}  // namespace

int main(int argc, char **argv) {
    const std::string what = argc > 1 ? argv[1] : "";
    if (argc < 4 || (what != "textures" && what != "videos") || (what == "videos" && argc < 5)) {
        std::fprintf(stderr, "extraire textures <iso> <dossier>\nextraire videos <iso> <dossier> <ffmpeg> [60|50] [V19]\n");
        return 2;
    }
    Disc disc;
    if (!disc.open(argv[2])) { std::fprintf(stderr, "%s: pas une image de disque lisible\n", argv[2]); return 1; }
    if (what == "textures") return textures(disc, argv[3]);
    return videos(disc, argv[3], argv[4], argc > 5 && std::string(argv[5]) == "50", argc > 6 ? argv[6] : "");
}
