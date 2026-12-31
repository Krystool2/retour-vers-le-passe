// Code Lyoko: crops the 4:3 films to 16:9, shot by shot.
//   recadrer <upscaled films folder> <originals folder> <16-9 folder> <ffmpeg>
//   recadrer <upscaled films folder> <originals folder> <extended folder> <ffmpeg> etendre
// "etendre": the whole picture in the middle, with the same picture widened, blurred and darkened on the sides (nothing is invented).
// For each film (the upscaled one if there is one, else the original): finds the shot changes, keeps in each shot the band of
// three quarters of the height with the most going on (edges, motion), and writes to the 16-9 folder:
//   V19.mp4         the cropped film (the game plays it in 16:9)
//   V19.txt         the shots and their framing, editable by hand: 0 = keep the top, 50 = the middle, 100 = the bottom
//   V19_plans.png   one numbered picture per shot, the cut part darkened, to check at a glance
// It can be run again: a film is only redone when its .txt changed (or when it is not done yet).
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <map>
#include <string>
#include <vector>

#include "zlib_secours.hpp"
#include "commande.hpp"

namespace fs = std::filesystem;
using Bytes = std::vector<std::uint8_t>;

namespace {

constexpr int kW = 160, kH = 120;           // the analysis picture
constexpr int kKeep = kH * 3 / 4;           // 90 rows kept out of 120
constexpr int kSlack = kH - kKeep;          // 30 rows of play
constexpr int kAim = 12;                    // with nothing better, a little above the middle (heads)

std::string quoted(const std::string &s) {
    std::string o = "'";
    for (char c : s) {
        if (c == '\'') o += "'\\''";
        else o += c;
    }
    return o + "'";
}

bool png(const fs::path &path, unsigned w, unsigned h, const std::uint8_t *rgb) {
    Bytes raw;
    raw.reserve((std::size_t{w} * 3 + 1) * h);
    for (unsigned y = 0; y < h; ++y) {
        raw.push_back(0);
        raw.insert(raw.end(), rgb + std::size_t{y} * w * 3, rgb + std::size_t{y + 1} * w * 3);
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
        if (len) std::fwrite(d, 1, len, f);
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
    head[9] = 2;
    chunk("IHDR", head, 13);
    chunk("IDAT", z.data(), static_cast<std::uint32_t>(n));
    chunk("IEND", nullptr, 0);
    return std::fclose(f) == 0;
}

// 3 x 5 digits, to number the shots
constexpr const char *kDigits[10] = {"###.#.#.#.#.###", "..#..#..#..#..#", "###..#####..###", "###..####..####", "#.##.####..#..#",
                                     "####..###..####", "####..####.####", "###..#..#..#..#", "####.#####.####", "####.####..####"};

struct Shot {
    double start = 0, end = 0;
    int position = 50;      // 0 top, 100 bottom
    int middle = 0;         // the middle frame (for the contact sheet)
};

struct Film {
    double fps = 30;
    int frames = 0;
    std::vector<Shot> shots;
    std::vector<Bytes> middles;  // one kW x kH (RGB) frame per shot
};

double rate(const std::string &ffprobe, const fs::path &file) {
    const std::string cmd = quoted(ffprobe) + " -v error -select_streams v:0 -show_entries stream=avg_frame_rate -of csv=p=0 " + quoted(file.string());
    double fps = 0;
    commande::Pipe pipe;
    if (std::FILE *p = commande::open(cmd, pipe)) {
        unsigned a = 0, b = 1;
        if (std::fscanf(p, "%u/%u", &a, &b) == 2 && b) fps = static_cast<double>(a) / b;
    }
    commande::close(pipe);
    return fps > 1 ? fps : 30;
}

// The shots and, for each, the busiest band.
bool analyse(const std::string &ffmpeg, const std::string &ffprobe, const fs::path &file, Film &film) {
    film.fps = rate(ffprobe, file);
    const std::string cmd = quoted(ffmpeg) + " -nostdin -v error -i " + quoted(file.string()) + " -an -sn -vf scale=" + std::to_string(kW) + ":" +
                            std::to_string(kH) + ":flags=area,format=rgb24 -f rawvideo - 2>/dev/null";
    commande::Pipe pipe;
    std::FILE *p = commande::open(cmd, pipe);
    if (!p) return false;
    Bytes rgb(kW * kH * 3), gray(kW * kH), last(kW * kH);
    std::vector<double> rows(kH, 0.0);       // what there is, row by row, in the current shot
    std::vector<Bytes> frames_of_shot;       // to keep the middle frame
    int shot_first = 0, frame = 0;
    double recent = 8;                       // the usual difference from one frame to the next
    const auto close_shot = [&](int end_frame) {
        if (end_frame <= shot_first) return;
        // the 90-row band with the most going on, pulled a little towards the middle
        double total = 0;
        for (double r : rows) total += r;
        int best = kAim;
        double best_score = -1e300;
        for (int top = 0; top <= kSlack; ++top) {
            double s = 0;
            for (int y = top; y < top + kKeep; ++y) s += rows[y];
            s -= total * 0.0015 * std::abs(top - kAim);
            if (s > best_score) best_score = s, best = top;
        }
        Shot sh;
        sh.start = shot_first / film.fps;
        sh.end = end_frame / film.fps;
        sh.position = std::clamp(static_cast<int>(std::lround(best * 100.0 / kSlack / 5.0) * 5), 0, 100);
        sh.middle = (shot_first + end_frame) / 2;
        film.shots.push_back(sh);
        film.middles.push_back(frames_of_shot.empty() ? Bytes(kW * kH * 3, 0) : frames_of_shot[frames_of_shot.size() / 2]);
        frames_of_shot.clear();
        std::fill(rows.begin(), rows.end(), 0.0);
        shot_first = end_frame;
    };
    while (std::fread(rgb.data(), 1, rgb.size(), p) == rgb.size()) {
        for (int i = 0; i < kW * kH; ++i) gray[i] = static_cast<std::uint8_t>((rgb[3 * i] * 30 + rgb[3 * i + 1] * 59 + rgb[3 * i + 2] * 11) / 100);
        double diff = 0;
        if (frame) {
            for (int i = 0; i < kW * kH; ++i) diff += std::abs(gray[i] - last[i]);
            diff /= kW * kH;
        }
        // a shot change: a clear jump compared to usual, and at least a third of a second since the last one
        if (frame && diff > std::max(18.0, recent * 4) && frame - shot_first >= film.fps / 3) close_shot(frame);
        recent = recent * 0.9 + std::min(diff, 40.0) * 0.1;
        for (int y = 1; y < kH - 1; ++y) {
            double r = 0;
            for (int x = 1; x < kW - 1; ++x) {
                const int i = y * kW + x;
                r += std::abs(gray[i + 1] - gray[i - 1]) + std::abs(gray[i + kW] - gray[i - kW]);  // edges
                if (frame) r += 2 * std::abs(gray[i] - last[i]);                                    // motion
            }
            rows[y] += r;
        }
        if (frames_of_shot.size() < 600) frames_of_shot.push_back(rgb);
        last = gray;
        ++frame;
    }
    commande::close(pipe);
    close_shot(frame);
    film.frames = frame;
    return frame > 0;
}

bool write_plan(const fs::path &txt, const fs::path &source, const Film &film) {
    std::FILE *f = std::fopen(txt.string().c_str(), "w");
    if (!f) return false;
    std::fprintf(f, "# %s : les plans et leur cadrage en 16:9\n", source.filename().string().c_str());
    std::fprintf(f, "# Change le dernier nombre d'un plan : 0 = garder le haut, 50 = le milieu, 100 = le bas.\n");
    std::fprintf(f, "# Puis relance l'outil : seuls les films dont le .txt a change sont refaits.\n");
    std::fprintf(f, "source = %s\n", source.string().c_str());
    for (std::size_t i = 0; i < film.shots.size(); ++i)
        std::fprintf(f, "plan %zu : %.3f -> %.3f : %d\n", i + 1, film.shots[i].start, film.shots[i].end, film.shots[i].position);
    return std::fclose(f) == 0;
}

bool read_plan(const fs::path &txt, std::vector<Shot> &shots) {
    std::FILE *f = std::fopen(txt.string().c_str(), "r");
    if (!f) return false;
    char line[512];
    while (std::fgets(line, sizeof line, f)) {
        Shot s;
        unsigned n = 0;
        if (std::sscanf(line, " plan %u : %lf -> %lf : %d", &n, &s.start, &s.end, &s.position) == 4) {
            s.position = std::clamp(s.position, 0, 100);
            shots.push_back(s);
        }
    }
    std::fclose(f);
    return !shots.empty();
}

void sheet(const fs::path &out, const Film &film) {
    const int n = static_cast<int>(film.middles.size()), cols = 6, rows = (n + cols - 1) / cols, gap = 4;
    const int w = cols * (kW + gap) + gap, h = rows * (kH + gap) + gap;
    Bytes img(static_cast<std::size_t>(w) * h * 3, 40);
    for (int k = 0; k < n; ++k) {
        const int ox = gap + (k % cols) * (kW + gap), oy = gap + (k / cols) * (kH + gap);
        const int top = film.shots[k].position * kSlack / 100;
        for (int y = 0; y < kH; ++y)
            for (int x = 0; x < kW; ++x) {
                const bool kept = y >= top && y < top + kKeep;
                for (int c = 0; c < 3; ++c) {
                    int v = film.middles[k][(y * kW + x) * 3 + c];
                    if (!kept) v /= 4;
                    if (kept && (y == top || y == top + kKeep - 1)) v = c == 0 ? 255 : 200;  // the frame's edge, in yellow
                    img[(static_cast<std::size_t>(oy + y) * w + ox + x) * 3 + c] = static_cast<std::uint8_t>(v);
                }
            }
        // the shot number, white on black, top left
        const std::string num = std::to_string(k + 1);
        const int s = 2;
        for (int y = 0; y < 5 * s + 4; ++y)
            for (int x = 0; x < static_cast<int>(num.size()) * 4 * s + 3; ++x)
                for (int c = 0; c < 3; ++c) img[(static_cast<std::size_t>(oy + y) * w + ox + x) * 3 + c] = 0;
        for (std::size_t d = 0; d < num.size(); ++d)
            for (int gy = 0; gy < 5; ++gy)
                for (int gx = 0; gx < 3; ++gx)
                    if (kDigits[num[d] - '0'][gy * 3 + gx] == '#')
                        for (int yy = 0; yy < s; ++yy)
                            for (int xx = 0; xx < s; ++xx)
                                for (int c = 0; c < 3; ++c)
                                    img[(static_cast<std::size_t>(oy + 2 + gy * s + yy) * w + ox + 2 + static_cast<int>(d) * 4 * s + gx * s + xx) * 3 + c] = 255;
    }
    png(out, w, h, img.data());
}

bool encode(const std::string &ffmpeg, const fs::path &source, const std::vector<Shot> &shots, const fs::path &out) {
    // crop y, shot by shot: (height - 3/4 height) * position / 100. A flat sum (the first shot, then at each
    // shot change the difference to the next): ffmpeg refuses more than about a hundred nested parentheses.
    std::string pos = std::to_string(shots.empty() ? 50 : shots.front().position);
    for (std::size_t i = 0; i + 1 < shots.size(); ++i) {
        const int step = shots[i + 1].position - shots[i].position;
        if (step) pos += (step > 0 ? "+" : "-") + std::to_string(std::abs(step)) + "*gte(t," + std::to_string(shots[i].end) + ")";
    }
    const std::string filter = "crop=w=iw:h=trunc(ih*3/8)*2:x=0:y='trunc((ih-oh)*(" + pos + ")/200)*2'";
    const fs::path part = out.string() + ".part.mp4";
    const std::string cmd = quoted(ffmpeg) + " -nostdin -v error -y -i " + quoted(source.string()) + " -map 0:v:0 -map 0:a? -vf " + quoted(filter) +
                            " -c:v libx264 -preset veryfast -crf 16 -pix_fmt yuv420p -c:a copy -movflags +faststart " + quoted(part.string());
    if (commande::run(cmd) != 0) {
        std::error_code ec;
        fs::remove(part, ec);
        return false;
    }
    std::error_code ec;
    fs::rename(part, out, ec);
    return !ec;
}

bool widen(const std::string &ffmpeg, const fs::path &source, const fs::path &out) {
    const std::string filter = "[0:v]split[a][b];[a]scale=w=trunc(iw*2/3)*2:h=ih,boxblur=luma_radius=min(h\\,w)/24:luma_power=3,eq=brightness=-0.10:saturation=0.85[bg];"
                               "[bg][b]overlay=x=(W-w)/2:y=0,format=yuv420p[v]";
    const fs::path part = out.string() + ".part.mp4";
    const std::string cmd = quoted(ffmpeg) + " -nostdin -v error -y -i " + quoted(source.string()) + " -filter_complex " + quoted(filter) +
                            " -map '[v]' -map 0:a? -c:v libx264 -preset veryfast -crf 16 -c:a copy -movflags +faststart " + quoted(part.string());
    std::error_code ec;
    if (commande::run(cmd) != 0) {
        fs::remove(part, ec);
        return false;
    }
    fs::rename(part, out, ec);
    return !ec;
}

bool is_video(const fs::path &p) {
    std::string e = p.extension().string();
    for (char &c : e) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return e == ".mp4" || e == ".mov" || e == ".mkv" || e == ".m4v" || e == ".avi" || e == ".webm";
}

// "V19_topaz" -> "V19", "V19_PAL_x4" -> "V19_PAL"
std::string film_name(const fs::path &p) {
    std::string s = p.stem().string(), up = s;
    for (char &c : up) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
    std::size_t n = 0;
    if (n < up.size() && up[n] == 'V') ++n;
    while (n < up.size() && std::isdigit(static_cast<unsigned char>(up[n]))) ++n;
    if (up.compare(n, 4, "_PAL") == 0) n += 4;
    return n > 1 ? up.substr(0, n) : s;
}

}  // namespace

int main(int argc, char **argv) {
    if (argc < 5) {
        std::fprintf(stderr, "recadrer <videos agrandies> <originales> <dossier 16-9> <ffmpeg>\n");
        return 2;
    }
    const fs::path upscaled = argv[1], originals = argv[2], target = argv[3];
    const std::string ffmpeg = argv[4];
    std::string ffprobe = (fs::path(ffmpeg).parent_path() / "ffprobe").string();
    if (!fs::exists(ffprobe)) ffprobe = "ffprobe";
    std::error_code ec;
    fs::create_directories(target, ec);
    // the films: the upscaled one wins over the original of the same name
    std::map<std::string, fs::path> films;
    for (const fs::path &folder : {originals, upscaled}) {
        if (!fs::is_directory(folder)) continue;
        for (const auto &e : fs::directory_iterator(folder, ec))
            if (e.is_regular_file() && is_video(e.path()) && e.path().filename().string()[0] != '.') films[film_name(e.path())] = e.path();
    }
    if (films.empty()) {
        std::fprintf(stderr, "Aucune video dans %s ni dans %s.\n", upscaled.string().c_str(), originals.string().c_str());
        return 1;
    }
    int done = 0, kept = 0, failed = 0, k = 0;
    if (argc > 5 && std::string(argv[5]) == "etendre") {
        for (const auto &[name, source] : films) {
            ++k;
            const fs::path out = target / (name + ".mp4");
            if (fs::exists(out) && fs::last_write_time(out, ec) >= fs::last_write_time(source, ec)) {
                ++kept;
                continue;
            }
            std::printf("[%d/%zu] %s : bords flous...\n", k, films.size(), name.c_str());
            std::fflush(stdout);
            if (widen(ffmpeg, source, out)) ++done;
            else {
                std::printf("    %s a echoue\n", name.c_str());
                ++failed;
            }
        }
        std::printf("\n%d film(s) etendu(s), %d deja a jour, %d echec(s).\n", done, kept, failed);
        return failed ? 1 : 0;
    }
    for (const auto &[name, source] : films) {
        ++k;
        const fs::path txt = target / (name + ".txt"), out = target / (name + ".mp4"), board = target / (name + "_plans.png");
        std::vector<Shot> shots;
        bool fresh_plan = false;
        if (!read_plan(txt, shots)) {
            Film film;
            std::printf("[%d/%zu] %s : analyse des plans...\n", k, films.size(), name.c_str());
            std::fflush(stdout);
            if (!analyse(ffmpeg, ffprobe, source, film)) {
                std::printf("    impossible de lire %s\n", source.string().c_str());
                ++failed;
                continue;
            }
            write_plan(txt, source, film);
            sheet(board, film);
            shots = film.shots;
            fresh_plan = true;
        }
        if (!fresh_plan && fs::exists(out) && fs::last_write_time(out, ec) >= fs::last_write_time(txt, ec) &&
            fs::last_write_time(out, ec) >= fs::last_write_time(source, ec)) {
            ++kept;
            continue;
        }
        if (!fresh_plan) {
            // the .txt was edited: the contact sheet follows
            Film film;
            if (analyse(ffmpeg, ffprobe, source, film) && film.shots.size() == shots.size()) {
                for (std::size_t i = 0; i < shots.size(); ++i) film.shots[i].position = shots[i].position;
                sheet(board, film);
            }
        }
        std::printf("[%d/%zu] %s : %zu plans, recadrage...\n", k, films.size(), name.c_str(), shots.size());
        std::fflush(stdout);
        if (encode(ffmpeg, source, shots, out)) ++done;
        else {
            std::printf("    le recadrage de %s a echoue\n", name.c_str());
            ++failed;
        }
    }
    std::printf("\n%d film(s) recadre(s), %d deja a jour, %d echec(s).\n", done, kept, failed);
    return failed ? 1 : 0;
}
