#include "ps2/film.hpp"
#include "ps2/disc.hpp"
#include "ps2/system.hpp"
#include "ps2/lyoko.hpp"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <filesystem>
#include <memory>
#include <mutex>
#include <thread>
#include <vector>

namespace ps2::film {
namespace {

namespace fs = std::filesystem;
using Picture = std::vector<std::uint8_t>;

// One film being read: a thread fills a short queue
struct Reader {
    std::string file, rate;
    unsigned scale = 1;
    bool pillars = false;  // a 4:3 film in a 16:9 picture: drawn narrower, with black at the sides, so that the widened picture shows it right
    std::mutex m;
    std::condition_variable changed;
    std::deque<Picture> queue;
    bool end = false, stop = false;
    std::thread thread;

    static std::string quoted(const std::string &s) {
        std::string q = "'";
        for (char c : s) q += c == '\'' ? std::string("'\\''") : std::string(1, c);
        return q + "'";
    }
    static std::string ffmpeg() {
        if (const char *own = std::getenv("LYO_FFMPEG"); own && *own) return own;
        std::error_code ec;
        for (const char *p : {"/opt/homebrew/bin/ffmpeg", "/usr/local/bin/ffmpeg", "/usr/bin/ffmpeg"})
            if (fs::exists(p, ec)) return p;
        return "ffmpeg";
    }
    void run() {
#ifndef _WIN32
        const std::string size = std::to_string(512 * scale) + ":" + std::to_string(384 * scale);
        const std::string fit = pillars ? std::to_string(384 * scale) + ":" + std::to_string(384 * scale) + ":flags=bicubic:out_range=pc,pad=" + size + ":" +
                                              std::to_string(64 * scale) + ":0:black"
                                        : size + ":flags=bicubic:out_range=pc";
        const std::string command = quoted(ffmpeg()) + " -nostdin -v error -i " + quoted(file) + " -an -sn -vf 'fps=" + rate + ",scale=" + fit +
                                    ",format=rgba' -f rawvideo - 2>/dev/null";
        std::FILE *f = popen(command.c_str(), "r");
        const std::size_t bytes = std::size_t{512} * 384 * 4 * scale * scale;
        while (f) {
            Picture p(bytes);
            std::size_t n = 0;
            while (n < bytes) {
                const std::size_t k = std::fread(p.data() + n, 1, bytes - n, f);
                if (!k) break;
                n += k;
            }
            if (n < bytes) break;
            for (std::size_t i = 3; i < bytes; i += 4) p[i] = 128;
            std::unique_lock lock(m);
            changed.wait(lock, [&] { return stop || queue.size() < 6; });
            if (stop) break;
            queue.push_back(std::move(p));
            changed.notify_all();
        }
        if (f) pclose(f);
#endif
        std::lock_guard lock(m);
        end = true;
        changed.notify_all();
    }
    Reader(std::string f, std::string r, unsigned s, bool p) : file(std::move(f)), rate(std::move(r)), scale(s), pillars(p), thread([this] { run(); }) {}
    ~Reader() {
        {
            std::lock_guard lock(m);
            stop = true;
            changed.notify_all();
        }
        thread.join();
    }
};

std::mutex g_lock;
std::string g_name;                 // the film the game plays (V19), empty: none
unsigned g_decoded = 0;             // pictures of it the game has decoded
std::deque<unsigned> g_sent;        // ... and which one each sending on its way to the graphics thread is
bool g_fresh = false;               // ... and no picture of it came yet
std::unique_ptr<Reader> g_reader;   // graphics thread
Picture g_shown;                    // graphics thread
std::mutex g_shown_lock;            // (g_shown changes under it: last_picture copies it from another thread)
unsigned g_shown_w = 0, g_shown_h = 0;
unsigned g_taken = 0, g_wanted = 0; // pictures read, pictures the game showed

std::string upper(std::string s) {
    for (char &c : s) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
    return s;
}

// The player's file for a film: its name begins with the film's (V1 is not V19); the other speed's (V19 for V19_PAL) will do.
std::string look_up_in(const char *folder, const std::string &film);

// In 16:9 the menu's choice (lyoko::Settings::films16): 2 the films widened (LYO_FILMS_WIDE), 1 cut to 16:9 (LYO_FILMS_169,
// outils/recadrer.cpp), else, or when the film has none, the 4:3 one with black at the sides (`pillars`). The originals (LYO_FILMS_43)
// stand in for a film that was not upscaled, so that it is not stretched. In 4:3 nothing changes.
std::string look_up(const std::string &film, bool &pillars) {
    pillars = false;
    if (ps2::widescreen_wanted()) {
        const int mode = ps2::lyoko::g_settings.films16.load();
        for (const char *env : {mode >= 2 ? "LYO_FILMS_WIDE" : nullptr, mode >= 1 ? "LYO_FILMS_169" : nullptr})
            if (env) {
                std::string file = look_up_in(std::getenv(env), film);
                if (!file.empty()) return file;
            }
        pillars = true;
        std::string file = look_up_in(std::getenv("LYO_FILMS"), film);
        if (file.empty()) file = look_up_in(std::getenv("LYO_FILMS_43"), film);
        return file;
    }
    return look_up_in(std::getenv("LYO_FILMS"), film);
}

std::string look_up_in(const char *folder, const std::string &film) {
    if (!folder || !*folder) return {};
    const std::size_t pal = film.find("_PAL");
    const std::string plain = pal == std::string::npos ? film : film.substr(0, pal), other = pal == std::string::npos ? film + "_PAL" : plain;
    std::string second;
    std::error_code ec;
    for (fs::recursive_directory_iterator it(folder, fs::directory_options::skip_permission_denied, ec), last; !ec && it != last; it.increment(ec)) {
        const std::string name = upper(it->path().stem().string()), type = upper(it->path().extension().string());
        if (name.empty() || name[0] == '.' || (type != ".MP4" && type != ".MOV" && type != ".MKV" && type != ".M4V" && type != ".AVI" && type != ".WEBM")) continue;
        const auto is = [&](const std::string &wanted) {
            if (name.compare(0, wanted.size(), wanted)) return false;
            return name.size() == wanted.size() || !std::isalnum(static_cast<unsigned char>(name[wanted.size()]));
        };
        const bool its_pal = name.find("_PAL") != std::string::npos;
        if (is(film) && its_pal == (pal != std::string::npos)) return it->path().string();
        if (is(other) && its_pal == (pal == std::string::npos)) second = it->path().string();
    }
    return second;
}

}  // namespace

void opened(const std::string &disc_path) {
    const std::string p = upper(disc_path);
    const std::size_t dot = p.find(".PSS");
    if (dot == std::string::npos) return;
    const std::size_t from = p.find_last_of("\\/:", dot);
    std::lock_guard lock(g_lock);
    g_name = p.substr(from == std::string::npos ? 0 : from + 1, dot - (from == std::string::npos ? 0 : from + 1));
    g_fresh = true;
    g_decoded = 0;
    g_sent.clear();
}

std::atomic<long long> g_last_decoded_ms{0};
long long now_ms() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
}
bool playing() { return now_ms() - g_last_decoded_ms.load() < 500; }
long long ms_since_picture() { return now_ms() - g_last_decoded_ms.load(); }

void decoded() {
    g_last_decoded_ms = now_ms();
    std::lock_guard lock(g_lock);
    ++g_decoded;
}

void sent() {
    std::lock_guard lock(g_lock);
    g_sent.push_back(g_decoded);
    if (g_sent.size() > 8) g_sent.pop_front();  // nobody asks (the other renderer draws)
}

const std::uint8_t *next_picture(unsigned most, unsigned &width, unsigned &height) {
    {
        std::lock_guard lock(g_lock);
        if (!g_sent.empty()) {
            g_wanted = g_sent.front();
            g_sent.pop_front();
        }
        if (g_fresh) {
            g_fresh = false;
            g_reader.reset();
            {
                std::lock_guard shown(g_shown_lock);
                g_shown.clear();
            }
            g_taken = 0;
            bool pillars = false;
            const std::string file = look_up(g_name, pillars);
            std::fprintf(stderr, "[film] %s: %s\n", g_name.c_str(), file.empty() ? "the disc's" : file.c_str());
            if (!file.empty()) {
                g_reader = std::make_unique<Reader>(file, g_name.find("_PAL") == std::string::npos ? "30000/1001" : "25", std::clamp(most, 1u, 4u), pillars);
            }
        }
    }
    if (!g_reader) return nullptr;
    {
        std::unique_lock lock(g_reader->m);
        while (g_taken < g_wanted) {
            // the first picture waits for ffmpeg to start; later a slow reader holds the game a moment at most, then the picture before stays
            if (g_reader->queue.empty() && !g_reader->end)
                g_reader->changed.wait_for(lock, std::chrono::milliseconds(g_taken ? 60 : 3000), [&] { return !g_reader->queue.empty() || g_reader->end; });
            if (g_reader->queue.empty()) break;
            {
                std::lock_guard shown(g_shown_lock);
                g_shown = std::move(g_reader->queue.front());
                g_shown_w = 512 * g_reader->scale, g_shown_h = 384 * g_reader->scale;
            }
            g_reader->queue.pop_front();
            ++g_taken;
            g_reader->changed.notify_all();
        }
    }
    if (g_shown.empty()) return nullptr;
    width = 512 * g_reader->scale;
    height = 384 * g_reader->scale;
    return g_shown.data();
}

bool last_picture(std::vector<std::uint32_t> &rgba, unsigned &width, unsigned &height) {
    std::lock_guard shown(g_shown_lock);
    if (g_shown.empty() || g_shown.size() < static_cast<std::size_t>(g_shown_w) * g_shown_h * 4) return false;
    width = g_shown_w, height = g_shown_h;
    rgba.resize(static_cast<std::size_t>(width) * height);
    std::memcpy(rgba.data(), g_shown.data(), rgba.size() * 4);
    for (auto &v : rgba) v |= 0xFF000000u;  // (alpha 128 for the GS: whole here)
    return true;
}

namespace {

struct Overlay {
    std::mutex m;
    std::condition_variable changed;
    std::deque<Picture> queue;
    Picture shown;
    unsigned width = 0, height = 0, index = 0;
    bool end = false, stop = false, started = false;
    std::chrono::steady_clock::time_point start;
    std::string video, sound;
    std::thread thread;
    ~Overlay() {
        {
            std::lock_guard lock(m);
            stop = true;
            changed.notify_all();
        }
        if (thread.joinable()) thread.join();
    }
};

std::mutex g_overlay_lock;
std::unique_ptr<Overlay> g_overlay;    // the film being shown
std::string g_overlay_film;            // asked for by the emulation thread, not yet begun by the window thread
std::atomic<bool> g_overlay_on{false}, g_overlay_hold{false}, g_overlay_window{false};
constexpr double kOverlayRate = 30.0;

std::uint32_t le32(const std::uint8_t *p) { return p[0] | p[1] << 8 | p[2] << 16 | static_cast<std::uint32_t>(p[3]) << 24; }

// The film's MPEG-2 pictures and its sound (16-bit PCM, track 0) out of the disc's PSS, as outils/extraire.cpp splits them.
bool split(const std::vector<std::uint8_t> &d, const std::string &video, const std::string &sound) {
    std::FILE *v = std::fopen(video.c_str(), "wb");
    if (!v) return false;
    std::vector<std::uint8_t> pcm;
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
        } else if (s == 0xBD && body + 4 < end && d[body] == 0xFF && d[body + 1] == 0xA0 && d[body + 3] == 0) {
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
    if (channels == 2 && interleave) {
        std::vector<std::uint8_t> out;
        out.reserve(pcm.size());
        for (std::size_t b = 0; b + 2 * interleave <= pcm.size(); b += 2 * interleave)
            for (unsigned k = 0; k + 1 < interleave; k += 2)
                for (unsigned c = 0; c < 2; ++c) { out.push_back(pcm[b + c * interleave + k]); out.push_back(pcm[b + c * interleave + k + 1]); }
        pcm.swap(out);
    }
    std::FILE *f = std::fopen(sound.c_str(), "wb");
    if (!f) return false;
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

void overlay_read(Overlay &o) {
#ifndef _WIN32
    const std::string command = Reader::quoted(Reader::ffmpeg()) + " -nostdin -v error -i " + Reader::quoted(o.video) + " -an -sn -vf 'fps=30,scale=" +
                                std::to_string(o.width) + ":" + std::to_string(o.height) + ":flags=bicubic:out_range=pc,format=rgba' -f rawvideo - 2>/dev/null";
    std::FILE *f = popen(command.c_str(), "r");
    const std::size_t bytes = std::size_t{o.width} * o.height * 4;
    while (f) {
        Picture p(bytes);
        std::size_t n = 0;
        while (n < bytes) {
            const std::size_t k = std::fread(p.data() + n, 1, bytes - n, f);
            if (!k) break;
            n += k;
        }
        if (n < bytes) break;
        for (std::size_t i = 3; i < bytes; i += 4) p[i] = 255;
        std::unique_lock lock(o.m);
        o.changed.wait(lock, [&] { return o.stop || o.queue.size() < 4; });
        if (o.stop) break;
        o.queue.push_back(std::move(p));
        o.changed.notify_all();
    }
    if (f) pclose(f);
#endif
    std::lock_guard lock(o.m);
    o.end = true;
    o.changed.notify_all();
}

}  // namespace

void overlay_window(bool shown) { g_overlay_window = shown; }

bool overlay_start(const std::string &disc_path) {
    std::lock_guard lock(g_overlay_lock);
    if (g_overlay_on.load() || !g_overlay_window.load()) return false;
    g_overlay_film = disc_path;
    g_overlay_on = true;
    std::fprintf(stderr, "[film] %s over the loading\n", disc_path.c_str());
    return true;
}

bool overlay_playing() { return g_overlay_on.load(); }
bool overlay_holding() { return g_overlay_hold.load(); }

void overlay_wait() {
    if (!g_overlay_on.load()) return;
    g_overlay_hold = true;
    const auto since = std::chrono::steady_clock::now();
    while (g_overlay_on.load() && std::chrono::steady_clock::now() - since < std::chrono::seconds(20)) std::this_thread::sleep_for(std::chrono::milliseconds(2));
    g_overlay_hold = false;
}

bool overlay_frame(unsigned w, unsigned h, const std::uint32_t *&rgba, unsigned &width, unsigned &height, bool &changed) {
    changed = false;
    std::lock_guard lock(g_overlay_lock);
    if (!g_overlay_on.load()) return false;
    if (!g_overlay_film.empty()) {  // begin it here: the size is the window's
        const std::string name = g_overlay_film;
        g_overlay_film.clear();
        g_overlay.reset();
        std::vector<std::uint8_t> data;
        std::string path = name;
        for (char &c : path) if (c == '\\') c = '/';
        if (const auto e = ps2::disc::find(path)) {
            data.resize((static_cast<std::size_t>(e->size) + ps2::disc::kSector - 1) / ps2::disc::kSector * ps2::disc::kSector);
            if (!ps2::disc::read(e->sector, static_cast<std::uint32_t>(data.size() / ps2::disc::kSector), data.data())) data.clear();
            data.resize(e->size);
        }
        auto o = std::make_unique<Overlay>();
        std::error_code ec;
        const fs::path dir = fs::temp_directory_path(ec);
        o->video = (dir / "lyoko_film.m2v").string();
        o->sound = (dir / "lyoko_film.wav").string();
        // the player's film for it, as the advanced options choose for the films (look_up): upscaled, cut to 16:9 or widened; else
        // the disc's, in 4:3
        std::string file;
        bool pillars = true;
        {
            const std::size_t from = path.find_last_of('/'), dot = path.find_last_of('.');
            const std::size_t at = from == std::string::npos ? 0 : from + 1;
            const std::string stem = upper(path.substr(at, dot == std::string::npos || dot < at ? std::string::npos : dot - at));
            file = look_up(stem, pillars);
            if (!file.empty()) std::fprintf(stderr, "[film] %s: the player's %s%s\n", stem.c_str(), file.c_str(), pillars ? " (4:3)" : "");
        }
        const bool wide = !file.empty() && !pillars && ps2::widescreen_wanted();
        o->height = std::max(2u, h) & ~1u;
        o->width = std::min(std::max(2u, w), wide ? o->height * 16 / 9 : o->height * 4 / 3) & ~1u;
        if (data.empty() || !split(data, o->video, o->sound)) {
            std::fprintf(stderr, "[film] %s: cannot read it from the disc\n", name.c_str());
            g_overlay_on = false;
            return false;
        }
        if (!file.empty()) o->video = file;
        Overlay *raw = o.get();
        o->thread = std::thread([raw] { overlay_read(*raw); });
        g_overlay = std::move(o);
    }
    if (!g_overlay) {
        g_overlay_on = false;
        return false;
    }
    Overlay &o = *g_overlay;
    std::unique_lock lock2(o.m);
    if (!o.started) {  // the first picture: the clock and the sound begin with it
        o.changed.wait_for(lock2, std::chrono::milliseconds(3000), [&] { return !o.queue.empty() || o.end; });
        if (o.queue.empty()) {
            lock2.unlock();
            g_overlay.reset();
            g_overlay_on = false;
            return false;
        }
        o.started = true;
        o.start = std::chrono::steady_clock::now();
#ifdef __APPLE__
        std::system(("/usr/bin/afplay " + Reader::quoted(o.sound) + " >/dev/null 2>&1 &").c_str());
#endif
    }
    const double t = std::chrono::duration<double>(std::chrono::steady_clock::now() - o.start).count();
    const unsigned want = static_cast<unsigned>(t * kOverlayRate) + 1;
    while (o.index < want && !o.queue.empty()) {
        o.shown = std::move(o.queue.front());
        o.queue.pop_front();
        ++o.index;
        changed = true;
        o.changed.notify_all();
    }
    if (o.index < want && o.queue.empty() && o.end) {  // the last picture has had its time
        lock2.unlock();
        g_overlay.reset();
        g_overlay_on = false;
        return false;
    }
    if (o.shown.empty()) return false;
    rgba = reinterpret_cast<const std::uint32_t *>(o.shown.data());
    width = o.width;
    height = o.height;
    return true;
}

}  // namespace ps2::film
