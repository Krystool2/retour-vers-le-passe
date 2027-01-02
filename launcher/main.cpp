// Retour vers le Passe : the launcher. The player picks their own disc image of Code Lyoko : Plongez vers l'infini (PS2, SLES-55172),
// the launcher builds the game from it on their computer (nothing from the game comes with the launcher), and a button plays it.
// Mouse, keyboard and game controllers; the buttons are drawn as the controller labels them.
#include <SDL.h>

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <fstream>
#include <functional>
#include <map>
#include <memory>
#include <sstream>
#include <string>
#include <vector>

#include "buttons.hpp"
#include "disc.hpp"
#include "draw.hpp"
#include "platform.hpp"
#include "ttf.hpp"
#include <cmath>
#include <cstdlib>

namespace launcher_images {
std::vector<std::uint32_t> button(const std::string &folder, const std::string &name, int size);
}

namespace fs = std::filesystem;
using pads::Face;
using pads::Style;

namespace {

constexpr const char *kAppName = "RETOUR VERS LE PASSE";
constexpr const char *kSerial = "SLES-55172";
constexpr const char *kVersion = "1.0";
// where the updates come from (the button Mettre à jour): the project's GitHub repository, its main branch
constexpr const char *kRepository = "Krystool2/retour-vers-le-passe";

// --- the settings (launcher.ini in the data folder) ---
struct Settings {
    std::string iso;
    int hz = 60;          // 60 or 50
    int language = 2;     // PS2_LANGUAGE: 1 English, 2 French, 3 Spanish, 4 German, 5 Italian
    std::string pad = "auto";  // auto, clavier, xbox, playstation, nintendo
    bool fullscreen = false;
    std::string api = "auto";  // Windows, PCSX2's renderer: auto, d3d11, d3d12, vulkan (PS2_GS_API)
};
Settings g_set;
fs::path g_data;

fs::path settings_file() { return g_data / "launcher.ini"; }

void load_settings() {
    std::ifstream in(settings_file());
    std::string line;
    while (std::getline(in, line)) {
        const std::size_t eq = line.find('=');
        if (eq == std::string::npos) continue;
        const std::string k = line.substr(0, eq), v = line.substr(eq + 1);
        if (k == "iso") g_set.iso = v;
        if (k == "hz") g_set.hz = v == "50" ? 50 : 60;
        if (k == "langue") g_set.language = std::clamp(std::atoi(v.c_str()), 1, 5) == 4 ? 1 : std::clamp(std::atoi(v.c_str()), 1, 5);
        if (k == "manette") g_set.pad = v;
        if (k == "plein_ecran") g_set.fullscreen = v == "1";
        if (k == "rendu" && (v == "auto" || v == "d3d11" || v == "d3d12" || v == "vulkan")) g_set.api = v;
    }
}

void save_settings() {
    std::ofstream out(settings_file());
    out << "iso=" << g_set.iso << "\nhz=" << g_set.hz << "\nlangue=" << g_set.language << "\nmanette=" << g_set.pad
        << "\nplein_ecran=" << (g_set.fullscreen ? 1 : 0) << "\nrendu=" << g_set.api << "\n";
}

// --- where things are ---
fs::path engine() { return g_data / "moteur"; }  // the engine's sources, copied here so that they can be built
std::string build_name() { return g_set.hz == 50 ? "lyoko" : "lyoko60"; }
fs::path game_program() {
    const fs::path p = engine() / "build" / ("native-" + build_name()) / "ps2run";
    return platform::system_name() == "windows" ? fs::path(p.string() + ".exe") : p;
}
bool built() { return fs::exists(game_program()); }
fs::path saves() { return g_data / "sauvegardes"; }

// Copies the engine shipped with the launcher into the data folder, the first time and after the launcher is updated (the game's
// own files, built ones, saves and logs are not touched: they are in folders that the copy does not have).
bool copy_engine(std::string &error) {
    const fs::path from = platform::shipped_folder() / "moteur";
    if (!fs::exists(from / "scripts" / "port.sh")) {
        error = "Le moteur livre avec l'application est introuvable (" + from.u8string() + ").";
        return false;
    }
    std::string shipped, here;
    std::ifstream(from / "VERSION") >> shipped;
    std::ifstream(engine() / "VERSION") >> here;
    if (!here.empty() && here == shipped) return true;
    // an update from GitHub (MISE_A_JOUR) stays, as long as the application holds the same engine as when it was made
    {
        std::ifstream update(engine() / "MISE_A_JOUR");
        std::string line;
        while (std::getline(update, line))
            if (line == "livre=" + shipped) return true;
    }
    // file by file: a whole-folder copy over a folder that is already there fails on Windows ("File exists")
    std::error_code ec;
    fs::create_directories(engine(), ec);
    for (fs::recursive_directory_iterator it(from, ec), end; !ec && it != end; it.increment(ec)) {
        const fs::path to = engine() / fs::relative(it->path(), from, ec);
        if (ec) break;
        if (it->is_directory(ec)) fs::create_directories(to, ec);
        else if (it->is_regular_file(ec)) {  // the old file goes first: on Windows a copy over it is skipped without a word
            std::error_code gone;
            fs::remove(to, gone);
            fs::copy_file(it->path(), to, ec);
        }
    }
    if (ec) {
        error = "La copie du moteur a echoue : " + ec.message();
        return false;
    }
    std::string now;
    std::ifstream(engine() / "VERSION") >> now;
    if (now != shipped) {
        error = "La copie du moteur est incomplete (" + now + " au lieu de " + shipped + ") dans " + engine().u8string() + ".";
        return false;
    }
    return true;
}

// --- what is on the screen ---
enum class Page { home, settings, tools, drives, job, message };

struct Item {
    std::string text;
    std::function<void(int)> act;  // 0 chosen, -1 / +1 left / right
    bool usable = true;
    bool big = false;
};

struct State {
    Page page = Page::home;
    int selected = 0;
    std::vector<Item> items;
    std::unique_ptr<platform::Job> job;
    Page after_job = Page::home;
    std::string message_title, message, message_command;
    std::string notice;  // one line under the title of the home page
    std::vector<platform::Drive> drives;  // the disc drives found (the page to pick one, when there are several)
    disc::Info disc_info;
    bool disc_checked = false;
    bool tools_tried = false;  // the launcher has just installed the tools (Windows, macOS), the build comes next
    Style controller = Style::keyboard;  // the last controller the player used
    std::string controller_name;
    bool quit = false;
};
State g;

Style shown_style() { return g.controller; }  // the controller is chosen in the game's own settings; here, the last one used

std::string pictures_folder() { return (platform::shipped_folder() / "moteur" / "launcher" / "boutons").u8string(); }

Style style_of(SDL_GameController *pad) {
    if (const char *name = SDL_GameControllerName(pad); name && std::string(name).find("Steam Deck") != std::string::npos) return Style::steamdeck;
    switch (SDL_GameControllerGetType(pad)) {
    case SDL_CONTROLLER_TYPE_PS3:
    case SDL_CONTROLLER_TYPE_PS4:
    case SDL_CONTROLLER_TYPE_PS5: return Style::playstation;
    case SDL_CONTROLLER_TYPE_NINTENDO_SWITCH_PRO:
#if SDL_VERSION_ATLEAST(2, 24, 0)
    case SDL_CONTROLLER_TYPE_NINTENDO_SWITCH_JOYCON_LEFT:
    case SDL_CONTROLLER_TYPE_NINTENDO_SWITCH_JOYCON_RIGHT:
    case SDL_CONTROLLER_TYPE_NINTENDO_SWITCH_JOYCON_PAIR:
#endif
        return Style::nintendo;
    default: return Style::xbox;
    }
}

void show_message(const std::string &title, const std::string &text, const std::string &command = "") {
    g.message_title = title;
    g.message = text;
    g.message_command = command;
    g.page = Page::message;
    g.selected = 0;
}

bool is_chd(const std::string &path) {
    std::string ext = fs::u8path(path).extension().u8string();
    for (char &c : ext) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return ext == ".chd";
}
std::string build_name();
// the disc image the game and the tools read: a .chd is unpacked by the build into the game's folder
std::string disc_path() {
    if (is_chd(g_set.iso)) {
        const fs::path unpacked = engine() / "games" / build_name() / "disc.iso";
        if (fs::exists(unpacked)) return unpacked.u8string();
    }
    return g_set.iso;
}

void check_disc() {
    g.disc_info = g_set.iso.empty() ? disc::Info{} : disc::look(fs::u8path(g_set.iso));
    // a .chd (compressed image): read at the build, which unpacks it into the game's folder (scripts/port.sh)
    if (!g_set.iso.empty() && is_chd(g_set.iso) && fs::exists(fs::u8path(g_set.iso))) {
        g.disc_info.readable = true;
        if (const fs::path unpacked = engine() / "games" / build_name() / "disc.iso"; fs::exists(unpacked)) {
            const disc::Info inside = disc::look(unpacked);
            if (inside.readable) g.disc_info = inside;
        }
    }
    g.disc_checked = true;
}

// --- the build ---
std::string missing_tools_help() {
    const std::string sys = platform::system_name();
    if (sys == "macos")
        return "Il faut les outils de developpement d'Apple et Homebrew (une seule fois). Dans le Terminal :\n"
               "  xcode-select --install\n"
               "puis installe Homebrew depuis brew.sh, puis :\n";
    if (sys == "linux") return "Il faut quelques paquets (une seule fois). Dans un terminal :\n";
    if (sys == "windows")
        return "Il faut quelques outils (une seule fois). Ouvre PowerShell et colle cette ligne, puis redemarre l'ordinateur :\n";
    return "";
}

std::string install_command() {
    const std::string sys = platform::system_name();
    if (sys == "macos") return "brew install bash cmake ninja python sdl2 molten-vk shaderc ffmpeg";
    if (sys == "windows")  // the tools of the original project's scripts/bootstrap.ps1, with winget
        return "foreach ($id in 'MartinStorsjo.LLVM-MinGW.UCRT','Kitware.CMake','Ninja-build.Ninja','Python.Python.3.12','Git.Git','Gyan.FFmpeg') "
               "{ winget install --id $id -e --accept-package-agreements --accept-source-agreements }";
    if (!platform::find_program("apt-get").empty())
        return "sudo apt install git curl python3 cmake ninja-build unzip clang libsdl2-dev libvulkan-dev glslc ffmpeg zlib1g-dev";
    if (!platform::find_program("dnf").empty())
        return "sudo dnf install git curl python3 cmake ninja-build unzip clang SDL2-devel vulkan-loader-devel glslc ffmpeg zlib-devel";
    if (!platform::find_program("pacman").empty())
        return "sudo pacman -S --needed git curl python cmake ninja unzip clang sdl2 vulkan-icd-loader shaderc ffmpeg zlib";
    return "";
}

// macOS: Homebrew, where this Mac's kind keeps it ("" when it is not there)
std::string mac_brew() {
#if defined(__aarch64__) || defined(__arm64__)
    const char *const places[] = {"/opt/homebrew/bin/brew"};
#else
    const char *const places[] = {"/usr/local/bin/brew", "/opt/homebrew/bin/brew"};
#endif
    for (const char *b : places)
        if (fs::exists(b)) return b;
    return "";
}

// macOS: the Homebrew packages the build needs that are not there yet
std::vector<std::string> missing_mac_tools(const std::string &brew) {
    const fs::path prefix = fs::path(brew).parent_path().parent_path();
    std::vector<std::string> names;
    const auto need = [&](const char *file, const char *package) {
        if (!fs::exists(prefix / file)) names.push_back(package);
    };
    need("bin/bash", "bash");
    need("bin/cmake", "cmake");
    need("bin/ninja", "ninja");
    need("bin/python3", "python");
    need("bin/sdl2-config", "sdl2");
    need("lib/libMoltenVK.dylib", "molten-vk");
    need("bin/glslc", "shaderc");
    need("bin/ffmpeg", "ffmpeg");
    return names;
}

// Windows: the tools the build needs, as winget names them, that are not there yet (those of the original project's bootstrap.ps1).
std::vector<std::string> missing_windows_tools() {
    std::vector<std::string> ids;
    if (platform::bash().empty()) ids.push_back("Git.Git");
    if (platform::find_program("cmake").empty()) ids.push_back("Kitware.CMake");
    if (platform::find_program("ninja").empty()) ids.push_back("Ninja-build.Ninja");
    if (platform::find_program("python").empty()) ids.push_back("Python.Python.3.12");
    if (platform::find_program("clang++").empty()) ids.push_back("MartinStorsjo.LLVM-MinGW.UCRT");
    if (platform::find_program("ffmpeg").empty()) ids.push_back("Gyan.FFmpeg");
    return ids;
}

// On macOS the build needs Homebrew's bash (4 or newer) and tools; their folders go first on the PATH. On Windows, the PATH as it
// is now in the registry (tools the launcher has just installed).
std::map<std::string, std::string> build_env() {
    std::map<std::string, std::string> env;
    std::string path = platform::system_name() == "windows" ? platform::windows_path() : std::getenv("PATH") ? std::getenv("PATH") : "";
    if (platform::system_name() == "macos") path = "/opt/homebrew/bin:/usr/local/bin:" + path;
#ifdef _WIN32
    const fs::path tools = g_data / "outils";
    path = (tools / "git" / "bin").u8string() + ";" + (tools / "git" / "usr" / "bin").u8string() + ";" + path;
    // Git for Windows as winget installs it: its bash is not on the PATH by itself
    for (const char *base : {"C:\\Program Files\\Git", "C:\\Program Files (x86)\\Git"})
        if (fs::exists(fs::path(base) / "bin" / "bash.exe"))
            path = (fs::path(base) / "bin").u8string() + ";" + (fs::path(base) / "usr" / "bin").u8string() + ";" + path;
#endif
    env["PATH"] = path;
    env["PS2_GS_PCSX2"] = "1";
    env["LC_ALL"] = "C";
    return env;
}

void start_job(const std::string &title, const std::string &command, Page after) {
    g.job = std::make_unique<platform::Job>(title, command, engine(), build_env());
    g.after_job = after;
    g.page = Page::job;
    g.selected = 0;
}

void build() {
    if (g_set.iso.empty() || !g.disc_info.readable) {
        show_message("Pas de disque", "Choisis d'abord l'image de ton disque (un fichier .iso ou .chd), ou copie le disque depuis ton lecteur.");
        return;
    }
    std::string error;
    if (!copy_engine(error)) {
        show_message("Impossible de préparer le moteur", error);
        return;
    }
    if (platform::system_name() == "windows") {  // the tools first, installed by the launcher itself (once), then the build follows
        const std::vector<std::string> missing = missing_windows_tools();
        if (!missing.empty()) {
            if (g.tools_tried) {
                g.tools_tried = false;
                std::string names;
                for (const std::string &id : missing) names += (names.empty() ? "" : ", ") + id;
                show_message("Outils manquants", "Ces outils n'ont pas pu s'installer : " + names +
                                                     ". Relance le launcher en administrateur (clic droit, Exécuter en tant qu'administrateur) puis "
                                                     "reconstruis. Le journal est outil.log, dans le dossier des données.");
                return;
            }
            if (platform::find_program("winget").empty()) {
                show_message("Installeur de Windows introuvable",
                             "Il faut le « Programme d'installation d'application » de Microsoft (gratuit). La page du Microsoft Store va "
                             "s'ouvrir : installe-le, puis relance la construction.");
                platform::open_url("ms-windows-store://pdp/?ProductId=9NBLGGH4NNS1");
                return;
            }
            std::string list;
            for (const std::string &id : missing) list += (list.empty() ? "'" : ",'") + id + "'";
            const std::string script =
                "powershell:$ProgressPreference='SilentlyContinue'; $failed = 0; foreach ($id in @(" + list + ")) { "
                "Write-Output \"== Installation de $id\"; "
                "winget install --id $id -e --silent --accept-package-agreements --accept-source-agreements --disable-interactivity 2>&1 | "
                "ForEach-Object { \"$_\" }; if ($LASTEXITCODE -ne 0 -and $LASTEXITCODE -ne -1978335189) { $failed = 1 } }; "
                "Write-Output '== Outils installes'; exit $failed";
            g.tools_tried = true;
            start_job("Installation des outils", script, Page::home);
            return;
        }
        g.tools_tried = false;
    }
    if (platform::system_name() == "macos") {  // the same on a Mac: Apple's tools, Homebrew, then its packages, installed for the player
        if (std::system("xcode-select -p >/dev/null 2>&1") != 0) {
            (void)!std::system("xcode-select --install >/dev/null 2>&1 &");
            show_message("Outils d'Apple", "Une fenêtre d'Apple propose d'installer les outils de développement : clique sur Installer, "
                                           "attends la fin (quelques minutes), puis relance la construction.");
            return;
        }
        const std::string brew = mac_brew();
        if (brew.empty()) {
            // Homebrew's own installer asks for the session's password, typed by the player in the Terminal it opens
            const fs::path script = g_data / "installer_homebrew.command";
            {
                std::ofstream out(script);
                out << "#!/bin/bash\n"
                       "echo \"Installation de Homebrew (les outils dont le jeu a besoin pour se construire).\"\n"
                       "echo \"Le mot de passe demande est celui de ta session sur ce Mac (rien ne s'affiche pendant la frappe).\"\n"
                       "/bin/bash -c \"$(curl -fsSL https://raw.githubusercontent.com/Homebrew/install/HEAD/install.sh)\"\n"
                       "echo; echo \"Termine : tu peux fermer cette fenetre et relancer la construction dans le launcher.\"\n";
            }
            std::error_code ec;
            fs::permissions(script, fs::perms::owner_all, fs::perm_options::add, ec);
            (void)!std::system(("open '" + script.u8string() + "'").c_str());
            show_message("Homebrew", "Une fenêtre du Terminal s'ouvre pour installer Homebrew : suis-la (elle demande le mot de passe de ta "
                                     "session et la touche Entrée), puis relance la construction.");
            return;
        }
        const std::vector<std::string> missing = missing_mac_tools(brew);
        if (!missing.empty()) {
            std::string names;
            for (const std::string &n : missing) names += (names.empty() ? "" : " ") + n;
            if (g.tools_tried) {
                g.tools_tried = false;
                show_message("Outils manquants", "Ces outils n'ont pas pu s'installer : " + names + ". Le journal est outil.log, dans le dossier des données.",
                             "brew install " + names);
                return;
            }
            g.tools_tried = true;
            start_job("Installation des outils", "export HOMEBREW_NO_AUTO_UPDATE=1 HOMEBREW_NO_ENV_HINTS=1; echo '== Installation de " + names + "'; '" + brew +
                                                     "' install " + names + " 2>&1; echo '== Outils installes'",
                      Page::home);
            return;
        }
        g.tools_tried = false;
    }
    const std::string bash_ok = platform::system_name() == "macos" ? "/opt/homebrew/bin/bash" : "bash";
    // first what the build needs (setup.sh names what is missing and stops), then the game, then the tools for the films and textures
    const std::string iso = g_set.iso;
    auto q = [](const std::string &s) {
        std::string o = "'";
        for (char c : s) o += c == '\'' ? std::string("'\\''") : std::string(1, c);
        return o + "'";
    };
    std::string cmd = "set -e; B=$(command -v bash); [ -x /opt/homebrew/bin/bash ] && B=/opt/homebrew/bin/bash; [ -x /usr/local/bin/bash ] && [ ! -x /opt/homebrew/bin/bash ] && B=/usr/local/bin/bash; ";
    cmd += "echo '== [0/6] outils de construction'; \"$B\" scripts/setup.sh --native-only < /dev/null; ";
    cmd += "echo '== Jeu en " + std::to_string(g_set.hz) + " Hz'; \"$B\" scripts/port.sh " + build_name() + " " + q(iso) +
           " --native-only --rounds 12 --pnach corrections/" + std::to_string(g_set.hz) + "hz.pnach; ";
    // zlib where the system has it (macOS, Linux); on Windows the tools carry what they need of it (outils/zlib_secours.hpp)
    const std::string z = platform::system_name() == "windows" ? "" : " -lz";
    cmd += "echo '== Outils des films et des textures'; CXX=$(command -v clang++ || command -v c++ || command -v g++); "
           "\"$CXX\" -std=c++20 -O2 -Ipcsx2-gs/3rdparty/include outils/extraire.cpp" + z + " -o outils/extraire; "
           "\"$CXX\" -std=c++20 -O2 outils/recadrer.cpp" + z + " -o outils/recadrer; echo '== Termine'";
    (void)bash_ok;
    start_job("Construction du jeu", cmd, Page::home);
}

void play() {
    if (!built()) {
        build();
        return;
    }
    std::error_code ec;
    fs::create_directories(saves(), ec);
    {  // PCSX2's renderer by default: keys.ini gets its line once, and the game's quick menu (F1) can change it afterwards
        const fs::path keys = saves() / "keys.ini";
        std::ifstream in(keys);
        std::string line;
        bool said = false;
        while (std::getline(in, line)) {
            const std::size_t at = line.find_first_not_of(" \t");
            if (at != std::string::npos && line.compare(at, 8, "renderer") == 0 && line.find('=') != std::string::npos) said = true;
        }
        in.close();
        if (!said) std::ofstream(keys, std::ios::app) << "\nrenderer = pcsx2\n";
    }
    std::map<std::string, std::string> env;
    env["PS2_LANGUAGE"] = std::to_string(g_set.language);
    env["PS2_WINDOW_TITLE"] = "Code Lyoko (" + std::to_string(g_set.hz) + " Hz)";
    // PCSX2's renderer: Vulkan compiles its shaders with shaderc, which Windows does not have by itself (shaderc_shared.dll next
    // to the game, from the Vulkan SDK); Direct3D 12 needs nothing more there
    // on Windows the player can choose (Réglages, "Rendu graphique"): a PC on which one of them does not start takes another one
    env["PS2_GS_API"] = "vulkan";
    if (platform::system_name() == "windows") {
        const bool shaderc = fs::exists(game_program().parent_path() / "shaderc_shared.dll");
        env["PS2_GS_API"] = g_set.api == "auto" ? (shaderc ? "vulkan" : "d3d12") : g_set.api;
        if (g_set.api == "vulkan" && !shaderc)
            g.notice = "Vulkan demande shaderc_shared.dll (Vulkan SDK) à côté du jeu : choisis Direct3D dans les réglages s'il ne démarre pas.";
    }
    env["PS2_GS_TEXTURES"] = (g_data / "Textures").u8string();
    env["LYO_FILMS"] = (g_data / "Cinematiques" / "upscalees").u8string();
    env["LYO_FILMS_169"] = (g_data / "Cinematiques" / "16-9").u8string();
    env["LYO_FILMS_WIDE"] = (g_data / "Cinematiques" / "etendues").u8string();
    env["LYO_FILMS_43"] = (g_data / "Cinematiques" / "originales").u8string();
    env["PS2_HITCH_LOG"] = "40";
    if (platform::system_name() == "macos")  // Homebrew's SDL2 (sdl2-compat) loads SDL3 at start: tell macOS where Homebrew keeps it
        env["DYLD_FALLBACK_LIBRARY_PATH"] = std::string("/opt/homebrew/lib:/usr/local/lib:/usr/lib") +
                                            (std::getenv("DYLD_FALLBACK_LIBRARY_PATH") ? std::string(":") + std::getenv("DYLD_FALLBACK_LIBRARY_PATH") : "");
    env["PS2_PAD_ICON_DIR"] = (engine() / "launcher" / "boutons").u8string();
    const std::string ffmpeg = platform::find_program(platform::system_name() == "windows" ? "ffmpeg.exe" : "ffmpeg");
    if (!ffmpeg.empty()) env["LYO_FFMPEG"] = ffmpeg;
    const std::string name = build_name();
    std::vector<std::string> args = {game_program().u8string(), ("games/" + name + "/patched/SLES_551.72"), "--disc", disc_path(), "--window",
                                     "--game-dir", "games/" + name, "--patches", "games/" + name + "/patches.txt", "--memcard",
                                     (saves() / "lyoko.ps2").u8string()};
    if (g_set.fullscreen) args.push_back("--fullscreen");
    if (!platform::start(args, engine(), env, g_data / ("jeu_" + std::to_string(g_set.hz) + "hz.log")))
        show_message("Le jeu ne démarre pas", "Le programme du jeu n'a pas pu être lancé. Essaie de reconstruire le jeu.");
    else
        g.notice = "Le jeu est lancé. Son journal : jeu_" + std::to_string(g_set.hz) + "hz.log";
}

// --- the tools ---
void install_texture_pack() {
    const std::string folder = platform::choose_folder("Choisis le dossier du pack de textures");
    if (folder.empty()) return;
    // a pack is a folder of PNG files named by the textures' numbers; where they go is the game's folder in Textures
    const fs::path to = g_data / "Textures" / kSerial / "replacements";
    std::error_code ec;
    fs::create_directories(to, ec);
    fs::path from = fs::u8path(folder);
    if (fs::exists(from / kSerial / "replacements")) from = from / kSerial / "replacements";
    else if (fs::exists(from / "replacements")) from = from / "replacements";
    std::size_t n = 0;
    for (const auto &e : fs::recursive_directory_iterator(from, ec)) {
        if (!e.is_regular_file()) continue;
        std::string ext = e.path().extension().string();
        std::transform(ext.begin(), ext.end(), ext.begin(), ::tolower);
        if (ext != ".png" && ext != ".dds" && ext != ".jpg") continue;
        const fs::path dest = to / fs::relative(e.path(), from, ec);
        fs::create_directories(dest.parent_path(), ec);
        fs::copy_file(e.path(), dest, fs::copy_options::overwrite_existing, ec);
        if (!ec) ++n;
    }
    show_message("Pack de textures", n ? std::to_string(n) + " textures installées. Elles servent au prochain lancement du jeu."
                                       : "Aucune image (PNG, DDS ou JPG) dans ce dossier.");
}

// The disc itself, read from a drive into an image in the data folder, which then is the disc chosen
const char *const kCopyTitle = "Copie du disque";
fs::path copied_disc() { return g_data / "Disque" / (std::string(kSerial) + ".iso"); }
void copy_disc(const platform::Drive &drive) {
    g.job = std::make_unique<platform::Job>(kCopyTitle, [drive](platform::Job &job) {
        job.say("Lecture du disque du lecteur " + drive.device + (drive.disc.empty() ? "" : " (" + drive.disc + ")") + " : quelques minutes.");
        const int result = platform::copy_disc(drive, copied_disc(), job);
        job.say(result == 0 ? "Copie terminée : " + copied_disc().u8string() : result == 130 ? "Copie arrêtée." : "La copie a échoué.");
        return result;
    });
    g.after_job = Page::home;
    g.page = Page::job;
    g.selected = 0;
}
void pick_drive() {
    g.drives = platform::disc_drives();
    if (g.drives.empty()) show_message("Aucun lecteur", "Aucun lecteur de CD ou de DVD n'est branché. Branche-le, mets le disque du jeu dedans, puis réessaie.");
    else if (g.drives.size() == 1) copy_disc(g.drives[0]);
    else g.page = Page::drives, g.selected = 0;
}

void tool(const std::string &title, const std::string &command) {
    std::string error;
    if (!built() && !copy_engine(error)) {
        show_message("Impossible", error);
        return;
    }
    // the film and texture tools are built at the end of the game's build; one that is missing (that step failed, or the game
    // was built before it existed) is built here first, with the compiler the build found (clang++ from llvm-mingw on Windows)
    const std::string z = platform::system_name() == "windows" ? "" : " -lz";
    const std::string make =
        "CXX=$(command -v clang++ || command -v c++ || command -v g++); [ -n \"$CXX\" ] || { echo 'Aucun compilateur C++ : lance d abord Construire le jeu.'; exit 1; }; "
        "for t in extraire recadrer; do if [ ! -f outils/$t ] && [ ! -f outils/$t.exe ]; then echo \"== Fabrication de l outil $t (une seule fois)\"; "
        "\"$CXX\" -std=c++20 -O2 -Ipcsx2-gs/3rdparty/include outils/$t.cpp" + z + " -o outils/$t || exit 1; fi; done; ";
    start_job(title, make + command, Page::tools);
}

std::string q(const fs::path &p) {
    std::string s = p.generic_u8string(), o = "'";
    for (char c : s) o += c == '\'' ? std::string("'\\''") : std::string(1, c);
    return o + "'";
}

// The engine's sources brought up to date from GitHub (main branch), then the game built again. A private repository answers
// only someone signed in with GitHub's own tool (gh auth login).
// The launcher replaces itself with the one of GitHub's latest release, when that one is newer than its own (the version
// written into its package). Windows: the running program and SDL2.dll can be renamed but not overwritten, so they are set
// aside (removed at the next start). macOS: the .app is swapped. Linux: the .AppImage file is swapped. A launcher built by
// hand (no version) is left alone. "relancer" in the data folder tells the launcher to start the new one.
std::string launcher_update_step() {
    const std::string os = platform::system_name();
    const std::string asset = "RetourVersLePasse-" + std::string(os == "windows" ? "windows.zip" : os == "macos" ? "macos.dmg" : "linux.AppImage");
    const std::string mine = platform::launcher_version();
    const fs::path where = platform::launcher_location();
    std::string s = "L_MINE=" + q(mine) + "; L_WHERE=" + q(where) + "; L_DATA=" + q(g_data) + "; rm -f \"$L_DATA/relancer\"; "
        "REL=$(curl -fsSL \"${H[@]}\" \"$API/releases/latest\" 2>/dev/null || true); "
        "L_TAG=$(printf '%s\n' \"$REL\" | sed -n 's/^ *\"tag_name\": *\"\\([^\"]*\\)\".*/\\1/p' | head -n 1); "
        "L_URL=$(printf '%s\n' \"$REL\" | grep -o 'https://[^\"]*/" + asset + "' | head -n 1); "
        "if [ -z \"$L_MINE\" ] || [ -z \"$L_WHERE\" ]; then echo 'Lanceur : construit à la main, il ne se met pas à jour tout seul.'; "
        "elif [ -z \"$L_TAG\" ] || [ -z \"$L_URL\" ]; then echo 'Lanceur : pas de version publiée trouvée sur GitHub.'; "
        "elif [ \"$L_TAG\" = \"$L_MINE\" ]; then echo \"Lanceur déjà à jour ($L_MINE).\"; "
        "else echo \"Nouveau lanceur $L_TAG (tu as $L_MINE) : téléchargement...\"; LT=$(mktemp -d); "
        "curl -fL --retry 3 -o \"$LT/" + asset + "\" \"$L_URL\"; ";
    if (os == "windows")
        s += "mkdir -p \"$LT/x\"; mv \"$LT/" + asset + "\" \"$LT/x/l.zip\"; here=$PWD; . ./scripts/fetch_lib.sh; fetch_unzip \"$LT/x\" l.zip; "
             "N=\"$LT/x/RetourVersLePasse\"; [ -f \"$N/RetourVersLePasse.exe\" ] || { echo 'Le paquet téléchargé est incomplet.'; exit 1; }; "
             "D=$(cygpath -u \"$L_WHERE\" 2>/dev/null || printf %s \"$L_WHERE\"); "
             "for f in RetourVersLePasse.exe SDL2.dll; do rm -f \"$D/$f.ancien\" 2>/dev/null; [ -f \"$D/$f\" ] && mv -f \"$D/$f\" \"$D/$f.ancien\"; done; "
             "rm -rf \"$D/moteur\"; cp -R \"$N\"/. \"$D\"/; ";
    else if (os == "macos")
        s += "M=$(hdiutil attach -nobrowse -readonly -noverify \"$LT/" + asset + "\" | tail -n 1 | cut -f3-); "
             "A=$(find \"$M\" -maxdepth 1 -name '*.app' | head -n 1); [ -n \"$A\" ] || { hdiutil detach \"$M\" -quiet; echo 'Le paquet téléchargé est incomplet.'; exit 1; }; "
             "P=$(dirname \"$L_WHERE\"); rm -rf \"$P/.rvlp-nouveau.app\"; "
             "cp -R \"$A\" \"$P/.rvlp-nouveau.app\" || { hdiutil detach \"$M\" -quiet; echo \"Impossible d'écrire dans $P : glisse le lanceur dans Applications, puis recommence.\"; exit 1; }; "
             "hdiutil detach \"$M\" -quiet; xattr -dr com.apple.quarantine \"$P/.rvlp-nouveau.app\" 2>/dev/null || true; "
             "mv \"$L_WHERE\" \"$LT/ancien.app\" && mv \"$P/.rvlp-nouveau.app\" \"$L_WHERE\"; ";
    else
        s += "chmod +x \"$LT/" + asset + "\"; cp \"$LT/" + asset + "\" \"$L_WHERE.nouveau\" && mv -f \"$L_WHERE.nouveau\" \"$L_WHERE\"; ";
    s += "rm -rf \"$LT\"; touch \"$L_DATA/relancer\"; echo \"Lanceur mis à jour ($L_TAG) : il va redémarrer.\"; fi; ";
    return s;
}

// At start, a quiet look at GitHub (in the background, the window does not wait): a newer release of the launcher, or newer
// commits of the engine than the ones installed. The answer (verif_maj.txt: lanceur=<tag> and/or moteur=1) puts
// "Installer la mise à jour" first on the home page, with a line that says what is new. No internet: nothing is said.
struct UpdateCheck {
    bool started = false, read = false;
    std::string launcher_tag;  // a newer release, empty when none
    bool engine = false;       // newer commits of the engine
    bool any() const { return !launcher_tag.empty() || engine; }
} g_check;

void start_update_check() {
    const std::string sh = platform::bash();
    if (sh.empty()) return;
    std::error_code ec;
    fs::remove(g_data / "verif_maj.txt", ec);
    const std::string script = std::string("API=https://api.github.com/repos/") + kRepository + "; OUT=" + q(g_data / "verif_maj.txt") +
        "; MINE=" + q(platform::launcher_version()) + "; "
        "sha() { curl -fsSL -m 10 \"$API/commits/$1\" 2>/dev/null | sed -n 's/^  \"sha\": \"\\([0-9a-f]*\\)\".*/\\1/p' | head -n 1; }; "
        "TAG=$(curl -fsSL -m 10 \"$API/releases/latest\" 2>/dev/null | sed -n 's/^ *\"tag_name\": *\"\\([^\"]*\\)\".*/\\1/p' | head -n 1); "
        "MAIN=$(sha main); HERE=$(sed -n 's/^version=//p' " + q(engine() / "MISE_A_JOUR") + " 2>/dev/null); "
        "[ -n \"$HERE\" ] || { [ -n \"$MINE\" ] && HERE=$(sha \"$MINE\"); }; "
        "{ [ -n \"$MINE\" ] && [ -n \"$TAG\" ] && [ \"$TAG\" != \"$MINE\" ] && echo \"lanceur=$TAG\"; "
        "[ -n \"$MAIN\" ] && [ -n \"$HERE\" ] && [ \"$MAIN\" != \"$HERE\" ] && echo moteur=1; true; } > \"$OUT.part\" && mv -f \"$OUT.part\" \"$OUT\"";
    // the script goes in a file that bash reads: on Windows a command line cannot carry its quotes as they are
    const fs::path file = g_data / "verif_maj.sh";
    std::ofstream(file, std::ios::binary) << script << "\n";
    g_check.started = platform::start({sh, file.u8string()}, g_data, {}, g_data / "verif_maj.log");
}

// called in the main loop: reads the answer once it is there
void read_update_check() {
    if (!g_check.started || g_check.read) return;
    std::ifstream f(g_data / "verif_maj.txt");
    if (!f) return;
    g_check.read = true;
    for (std::string line; std::getline(f, line);) {
        if (line.rfind("lanceur=", 0) == 0) g_check.launcher_tag = line.substr(8);
        if (line == "moteur=1") g_check.engine = true;
    }
    if (!g_check.any() || g.job) return;
    g.notice = !g_check.launcher_tag.empty() ? "Mise à jour disponible : nouveau lanceur " + g_check.launcher_tag + "."
                                             : "Mise à jour disponible : nouvelles corrections du jeu.";
    if (g.page == Page::home) g.selected = 0;
}

const char *const kUpdateTitle = "Mise à jour";
void update() {
    std::string error;
    if (!copy_engine(error)) {
        show_message("Impossible", error);
        return;
    }
    std::string shipped;
    std::ifstream(platform::shipped_folder() / "moteur" / "VERSION") >> shipped;
    const std::string script = std::string("set -e; API=https://api.github.com/repos/") + kRepository + "; H=(); "
        "if command -v gh >/dev/null 2>&1 && gh auth status >/dev/null 2>&1; then H=(-H \"Authorization: Bearer $(gh auth token)\"); fi; "
        "echo 'Recherche de la dernière version...'; " + launcher_update_step() + 
        "SHA=$(curl -fsSL \"${H[@]}\" \"$API/commits/main\" 2>/dev/null | sed -n 's/^  \"sha\": \"\\([0-9a-f]*\\)\".*/\\1/p' | head -n 1) || true; "
        "if [ -z \"$SHA\" ]; then echo 'GitHub ne répond pas : pas d internet, ou le dépôt est encore privé (il faut alors être invité et connecté avec gh auth login).'; exit 2; fi; "
        "HERE=$(sed -n 's/^version=//p' MISE_A_JOUR 2>/dev/null || true); "
        "if [ \"$SHA\" = \"$HERE\" ]; then echo \"Déjà à jour (version ${SHA:0:7}).\"; exit 0; fi; "
        "T=$(mktemp -d); echo \"Téléchargement de la version ${SHA:0:7}...\"; curl -fsSL \"${H[@]}\" -o \"$T/m.tgz\" \"$API/tarball/$SHA\"; "
        "tar -xzf \"$T/m.tgz\" -C \"$T\"; D=$(find \"$T\" -mindepth 1 -maxdepth 1 -type d | head -n 1); cp -R \"$D\"/. ./; rm -rf \"$T\"; "
        "printf 'livre=%s\\nversion=%s\\n' " + q(shipped) + " \"$SHA\" > MISE_A_JOUR; echo \"Mise à jour installée (version ${SHA:0:7}).\"";
    start_job(kUpdateTitle, script, Page::home);
}

// --- the pages ---
void fill_items() {
    g.items.clear();
    const bool have_disc = !g_set.iso.empty() && g.disc_info.readable;
    switch (g.page) {
    case Page::home:
        if (g_check.any() && !g.job)
            g.items.push_back({"INSTALLER LA MISE À JOUR", [](int d) {
                                   if (d) return;
                                   g_check = UpdateCheck{true, true, "", false};  // asked once: the line goes away
                                   update();
                               }, true, true});
        g.items.push_back({built() ? "JOUER" : "CONSTRUIRE LE JEU", [](int d) {
                               if (d == 0) play();
                           }, have_disc, true});
        g.items.push_back({have_disc ? "Changer de disque" : "Choisir mon disque (.iso ou .chd)", [](int d) {
                               if (d) return;
                               const std::string f = platform::choose_file("Choisis l'image de ton disque Code Lyoko", {"iso", "chd"});
                               if (f.empty()) return;
                               g_set.iso = f;
                               save_settings();
                               check_disc();
                               if (!g.disc_info.readable) show_message("Disque illisible", "Ce fichier n'est pas une image de disque PS2 lisible.");
                               else if (g.disc_info.serial != kSerial)
                                   show_message("Ce n'est pas le bon disque", "Ce disque est " + g.disc_info.serial + ". Il faut Code Lyoko : Plongez vers l'infini, version européenne (" +
                                                                               kSerial + ").");
                           }});
        g.items.push_back({"Copier mon disque depuis le lecteur", [](int d) { if (!d) pick_drive(); }});
        g.items.push_back({built() ? "Reconstruire le jeu" : "Réglages", [](int d) {
                               if (d) return;
                               if (built()) build();
                               else g.page = Page::settings, g.selected = 0;
                           }, !built() || have_disc});
        if (built()) g.items.push_back({"Réglages", [](int d) { if (!d) g.page = Page::settings, g.selected = 0; }});
        g.items.push_back({"Mettre à jour", [](int d) { if (!d) update(); }});
        g.items.push_back({"Outils : textures et films", [](int d) { if (!d) g.page = Page::tools, g.selected = 0; }});
        g.items.push_back({"Ouvrir le dossier des données", [](int d) { if (!d) platform::open_in_file_browser(g_data); }});
        g.items.push_back({"Quitter", [](int d) { if (!d) g.quit = true; }});
        break;
    case Page::settings: {
        static const char *const kLang[] = {"", "anglais", "français", "espagnol", "allemand", "italien"};
        g.items.push_back({"Fréquence :  < " + std::to_string(g_set.hz) + " Hz" + (g_set.hz == 60 ? " (conseillé) >" : " (version d'origine) >"), [](int) {
                               g_set.hz = g_set.hz == 60 ? 50 : 60;
                               save_settings();
                           }});
        g.items.push_back({std::string("Langue :  < ") + kLang[g_set.language] + " >", [](int d) {
                               // the disc's languages: English, French, Spanish, Italian (it has no German)
                               static const int kOrder[] = {1, 2, 3, 5};
                               int at = 0;
                               while (at < 3 && kOrder[at] != g_set.language) ++at;
                               g_set.language = kOrder[(at + (d < 0 ? 3 : 1)) % 4];
                               save_settings();
                           }});
        g.items.push_back({std::string("Plein écran au démarrage :  < ") + (g_set.fullscreen ? "oui" : "non") + " >", [](int) {
                               g_set.fullscreen = !g_set.fullscreen;
                               save_settings();
                           }});
        if (platform::system_name() == "windows") {
            // which of Windows' ways of drawing the game uses: one that does not work on this PC (the game's window stays black, or
            // it closes at once) is changed here; automatic is Vulkan when it can compile its shaders, else Direct3D 12
            static const char *const kApi[] = {"auto", "d3d11", "d3d12", "vulkan"};
            static const char *const kApiName[] = {"automatique", "Direct3D 11", "Direct3D 12", "Vulkan"};
            int at = 0;
            while (at < 3 && g_set.api != kApi[at]) ++at;
            g.items.push_back({std::string("Rendu graphique :  < ") + kApiName[at] + " >", [at](int d) {
                                   g_set.api = kApi[(at + (d < 0 ? 3 : 1)) % 4];
                                   save_settings();
                               }});
        }
        // any way of choosing it goes back: a click on a setting line counts as left or right (see the mouse below)
        g.items.push_back({"Retour", [](int) { g.page = Page::home, g.selected = 0; }});
        break;
    }
    case Page::tools: {
        const fs::path films = g_data / "Cinematiques";
        g.items.push_back({"Installer un pack de textures", [](int d) { if (!d) install_texture_pack(); }});
        g.items.push_back({"Extraire les textures du disque", [](int d) {
                               if (!d) tool("Extraction des textures", "outils/extraire textures " + q(fs::u8path(disc_path())) + " " + q(g_data / "Textures" / kSerial));
                           }, built()});
        // x2, x3 or x4, chosen with left and right like a setting; choosing the line starts it
        static int tex_scale = 2, film_scale = 2;
        auto step = [](int &v, int d) { v = 2 + ((v - 2 + (d < 0 ? 2 : 1)) % 3); };
        g.items.push_back({"Agrandir les textures (Real-CUGAN) :  < x" + std::to_string(tex_scale) + " >", [step](int d) {
                               if (d) return step(tex_scale, d);
                               tool("Agrandissement des textures", "bash outils/agrandir_textures.sh " + q(g_data / "Textures" / kSerial) + " " + std::to_string(tex_scale));
                           }, built()});
        g.items.push_back({"Extraire les films du disque", [films](int d) {
                               if (!d) tool("Extraction des films", "outils/extraire videos " + q(fs::u8path(disc_path())) + " " + q(films) + " \"$(command -v ffmpeg)\" 60");
                           }, built()});
        g.items.push_back({"Agrandir les films (Real-CUGAN) :  < x" + std::to_string(film_scale) + " >", [films, step](int d) {
                               if (d) return step(film_scale, d);
                               tool("Agrandissement des films", "printf '" + std::to_string(film_scale) + "\\n\\n' | bash outils/agrandir.sh " + q(films));
                           }, built()});
        g.items.push_back({"Recadrer les films en 16:9", [films](int d) {
                               if (!d) tool("Recadrage des films", "outils/recadrer " + q(films / "upscalees") + " " + q(films / "originales") + " " + q(films / "16-9") +
                                                                     " \"$(command -v ffmpeg)\"");
                           }, built()});
        g.items.push_back({"Étendre les films en 16:9 (bords flous)", [films](int d) {
                               if (!d) tool("Bords flous", "outils/recadrer " + q(films / "upscalees") + " " + q(films / "originales") + " " + q(films / "etendues") +
                                                               " \"$(command -v ffmpeg)\" etendre");
                           }, built()});
        g.items.push_back({"Ouvrir le dossier des films", [films](int d) {
                               if (d) return;
                               std::error_code ec;
                               fs::create_directories(films, ec);
                               platform::open_in_file_browser(films);
                           }});
        g.items.push_back({"Retour", [](int d) { if (!d) g.page = Page::home, g.selected = 0; }});
        break;
    }
    case Page::drives:
        for (const platform::Drive &drive : g.drives)
            g.items.push_back({drive.device + "  " + (drive.disc.empty() ? "(pas de disque reconnu)" : drive.disc), [drive](int d) {
                                   if (!d) copy_disc(drive);
                               }});
        g.items.push_back({"Retour", [](int d) { if (!d) g.page = Page::home, g.selected = 0; }});
        break;
    case Page::job:
        g.items.push_back({g.job && g.job->running() ? "Arrêter" : "Retour", [](int d) {
                               if (d) return;
                               if (g.job && g.job->running()) g.job->stop();
                               else {
                                   const bool failed = g.job && g.job->result() != 0;
                                   if (g.job) {  // the whole output, kept for a report
                                       std::ofstream log(g_data / (g.job->title() == "Construction du jeu" ? "construction.log" : "outil.log"));
                                       for (const std::string &l : g.job->lines()) log << l << "\n";
                                   }
                                   const std::string title = g.job ? g.job->title() : "";
                                   const bool installed = g.job && g.job->last_line().rfind("Mise à jour installée", 0) == 0;
                                   g.job.reset();
                                   g.page = g.after_job;
                                   g.selected = 0;
                                   if (!failed && title == "Construction du jeu") g.notice = "Le jeu est construit : appuie sur JOUER.";
                                   if (!failed && title == kCopyTitle) {  // the copy is the disc now
                                       g_set.iso = copied_disc().u8string();
                                       save_settings();
                                       check_disc();
                                       if (g.disc_info.readable && g.disc_info.serial != kSerial)
                                           show_message("Ce n'est pas le bon disque", "Ce disque est " + g.disc_info.serial + ". Il faut Code Lyoko : Plongez vers l'infini, version européenne (" + kSerial + ").");
                                       else g.notice = "Disque copié : il est choisi.";
                                   }
                                   if (title == "Installation des outils") build();  // the build follows, with the tools found again
                                   std::error_code rec;
                                   if (!failed && title == kUpdateTitle && fs::exists(g_data / "relancer", rec)) {  // the launcher replaced itself
                                       fs::remove(g_data / "relancer", rec);
                                       if (installed) std::ofstream(g_data / "construire_au_demarrage") << "1";
                                       platform::relaunch();
                                       g.quit = true;
                                   } else
                                   if (!failed && title == kUpdateTitle && installed) {  // the new version is built (from the disc chosen)
                                       if (!g_set.iso.empty() && g.disc_info.readable) build();
                                       else g.notice = "Mise à jour installée : choisis ton disque pour construire le jeu.";
                                   }
                                   if (failed && title == "Construction du jeu")
                                       show_message("La construction a échoué",
                                                    "Si les lignes parlaient d'outils manquants (missing, not found) : " + missing_tools_help() +
                                                        "Ensuite, relance la construction. Sinon, envoie le journal construction.log (dossier des données).",
                                                    install_command());
                               }
                           }});
        break;
    case Page::message:
        if (!g.message_command.empty())
            g.items.push_back({"Copier la commande", [](int d) {
                                   if (d) return;
                                   SDL_SetClipboardText(g.message_command.c_str());
                                   g.notice = "Commande copiée : colle-la dans un terminal.";
                               }});
        g.items.push_back({"OK", [](int d) { if (!d) g.page = Page::home, g.selected = 0; }});
        break;
    }
    if (g.selected >= static_cast<int>(g.items.size())) g.selected = static_cast<int>(g.items.size()) - 1;
}

// a long line cut to the width
std::vector<std::string> wrap(const std::string &text, std::size_t width) {
    std::vector<std::string> out;
    std::stringstream lines(text);
    std::string line;
    while (std::getline(lines, line)) {
        while (line.size() > width) {
            std::size_t cut = line.rfind(' ', width);
            if (cut == std::string::npos || cut < width / 2) cut = width;
            out.push_back(line.substr(0, cut));
            line = line.substr(std::min(line.size(), cut + (line[cut] == ' ' ? 1 : 0)));
        }
        out.push_back(line);
    }
    return out;
}

// the build's steps ("== [3/6] ..."), for the bar
int build_step(const std::vector<std::string> &lines, std::string &what) {
    int step = 0;
    for (const std::string &l : lines)
        if (l.rfind("== [", 0) == 0 && l.size() > 7 && l[5] == '/' && l[4] >= '0' && l[4] <= '9') {
            step = l[4] - '0';
            what = l.substr(l.find(']') + 2);
        } else if (l.rfind("== ", 0) == 0) {
            what = l.substr(3);
        }
    return step;
}

// --- the look (Christophe's art direction): a deep blue night with a fine grid and scan lines, slow rings turning behind, a
// translucent blue panel with a cyan edge and a title notch, bevelled buttons, the chosen one orange, a side panel for the details.
// Our own drawing: no emblem or picture from the series or the game.
namespace look {
using namespace ui;
constexpr std::uint32_t kCyan = rgba(40, 220, 255), kCyanDim = rgba(40, 220, 255, 90), kPanelTop = rgba(6, 74, 122, 205),
                        kPanelLow = rgba(3, 35, 68, 215), kBtnTop = rgba(13, 99, 216), kBtnLow = rgba(4, 40, 116), kOrangeTop = rgba(255, 209, 92),
                        kOrangeLow = rgba(217, 93, 0), kInk = rgba(230, 249, 255), kAmber = rgba(255, 205, 110), kGreen = rgba(46, 255, 168),
                        kDark = rgba(2, 20, 42, 230), kRed = rgba(255, 110, 100);

std::vector<std::uint32_t> g_background;
int g_bw = 0, g_bh = 0;

void background(Canvas &c) {
    if (g_bw != c.width || g_bh != c.height) {
        g_bw = c.width, g_bh = c.height;
        g_background.assign(static_cast<std::size_t>(g_bw) * g_bh, 0);
        const float cx = g_bw * 0.5f, cy = g_bh * 0.35f, rr = std::max(g_bw, g_bh) * 0.75f;
        const int cell = std::max(24, g_bw / 46);
        for (int y = 0; y < g_bh; ++y)
            for (int x = 0; x < g_bw; ++x) {
                const float d = std::min(1.0f, std::hypot(x - cx, y - cy) / rr);
                const auto lerp = [](int a, int b, float t) { return static_cast<int>(a + (b - a) * t); };
                // from a soft blue in the middle to almost black at the edges
                float t1 = std::min(1.0f, d / 0.55f), t2 = std::max(0.0f, (d - 0.55f) / 0.45f);
                int r = lerp(lerp(0, 3, t1), 1, t2), g = lerp(lerp(70, 19, t1), 8, t2), b = lerp(lerp(110, 38, t1), 18, t2);
                if (x % cell == 0 || y % cell == 0) {  // the grid, fading out to the sides
                    const float k = 0.05f * (1.0f - d * 0.8f);
                    r += static_cast<int>(255 * k * 0.0f), g += static_cast<int>(229 * k), b += static_cast<int>(255 * k);
                }
                if (y % 3 == 0) r = r * 86 / 100, g = g * 86 / 100, b = b * 86 / 100;  // scan lines
                g_background[static_cast<std::size_t>(y) * g_bw + x] = rgba(std::min(r, 255), std::min(g, 255), std::min(b, 255));
            }
    }
    c.px = g_background;
}

// the rings turning slowly behind everything
void rings(Canvas &c, double t) {
    const int cx = c.width / 2, cy = c.height / 2, R = std::min(c.width, c.height) * 45 / 100;
    for (int k = 0; k < 3; ++k) {
        const int r = R - k * R * 22 / 100;
        const int dashes = k == 1 ? 0 : 36 + k * 12;
        const double turn = t * (k == 1 ? 0.0 : (k == 0 ? 0.08 : -0.12));
        const std::uint32_t col = k == 2 ? rgba(46, 255, 168, 26) : rgba(0, 229, 255, 26);
        for (int a = 0; a < 1440; ++a) {
            const double ang = a * 3.14159265 * 2 / 1440 + turn;
            if (dashes && (static_cast<int>((ang - turn) / (3.14159265 * 2) * dashes * 2) & 1)) continue;
            c.put(cx + static_cast<int>(std::cos(ang) * r), cy + static_cast<int>(std::sin(ang) * r), col);
        }
    }
}

struct Dot {
    float x, y, v, r, a;
    bool green;
};
std::vector<Dot> g_dots;
void particles(Canvas &c) {
    if (g_dots.size() != 42) {
        g_dots.clear();
        for (int i = 0; i < 42; ++i)
            g_dots.push_back({static_cast<float>(std::rand() % std::max(1, c.width)), static_cast<float>(std::rand() % std::max(1, c.height)),
                              0.12f + (std::rand() % 100) / 300.0f, 1.0f + (std::rand() % 100) / 60.0f, 0.12f + (std::rand() % 100) / 220.0f, std::rand() % 3 == 0});
    }
    for (Dot &d : g_dots) {
        d.y -= d.v * 2;
        if (d.y < -5) d.y = c.height + 5.0f, d.x = static_cast<float>(std::rand() % std::max(1, c.width));
        const int s = static_cast<int>(d.r * 1.4f) + 1;
        c.fill(static_cast<int>(d.x), static_cast<int>(d.y), s, s, d.green ? rgba(46, 255, 168, static_cast<int>(255 * d.a)) : rgba(0, 229, 255, static_cast<int>(255 * d.a)));
    }
}

// a bevelled shape: a long hexagon, points at the left and right ends (the art direction's buttons)
bool in_bevel(float px, float py, float w, float h, float cut) {
    if (py < 0 || py > h || px < 0 || px > w) return false;
    const float half = h / 2, dy = std::abs(py - half) / half;  // 0 in the middle, 1 at the top and bottom
    const float edge = cut * dy;
    return px >= edge && px <= w - edge;
}
void bevel(Canvas &c, int x, int y, int w, int h, int cut, std::uint32_t top, std::uint32_t low) {
    for (int j = 0; j < h; ++j) {
        const std::uint32_t col = mix(top, low, j, h - 1);
        for (int i = 0; i < w; ++i) {
            int cover = 0;
            for (int s = 0; s < 4; ++s) cover += in_bevel(i + (s & 1) * 0.5f + 0.25f, j + (s >> 1) * 0.5f + 0.25f, static_cast<float>(w), static_cast<float>(h), static_cast<float>(cut));
            if (cover) c.put(x + i, y + j, col, cover);
        }
    }
}
// a button: a light edge two pixels wide, the body inside, a glow when chosen
void button(Canvas &c, int x, int y, int w, int h, bool lit, bool usable, bool danger, const std::string &label, int px) {
    const int cut = h * 2 / 5, e = std::max(2, h / 22);
    if (lit)
        for (int g = 6; g >= 1; --g) bevel(c, x - g * 2, y - g, w + g * 4, h + g * 2, cut + g, rgba(255, danger ? 70 : 145, danger ? 70 : 25, 10), rgba(255, danger ? 70 : 145, danger ? 70 : 25, 10));
    const std::uint32_t edge_a = lit ? (danger ? rgba(255, 214, 214) : rgba(255, 241, 184)) : rgba(140, 245, 255), edge_b = lit ? (danger ? rgba(255, 107, 107) : rgba(255, 184, 77)) : rgba(0, 229, 255, 160);
    bevel(c, x, y, w, h, cut, edge_a, edge_b);
    std::uint32_t top = kBtnTop, low = kBtnLow;
    if (lit) top = danger ? rgba(255, 123, 92) : kOrangeTop, low = danger ? rgba(153, 17, 17) : kOrangeLow;
    if (!usable) top = rgba(10, 50, 90), low = rgba(4, 24, 52);
    bevel(c, x + e, y + e, w - 2 * e, h - 2 * e, cut - e / 2, top, low);
    const std::string text = ttf::upper(label);
    const int tw = ttf::width(ttf::Face::title, px, text);
    const std::uint32_t ink = lit ? (danger ? rgba(255, 255, 255) : rgba(22, 16, 5)) : usable ? kInk : rgba(120, 160, 190);
    if (!lit) ttf::draw(&c, ttf::Face::title, x + (w - tw) / 2 + 1, y + (h - px) / 2 + 1, px, text, rgba(0, 0, 0, 150), true);
    ttf::draw(&c, ttf::Face::title, x + (w - tw) / 2, y + (h - px) / 2, px, text, ink, true);
}
// a panel: translucent blue, a cyan edge with a second fine one inside, rounded
void panel(Canvas &c, int x, int y, int w, int h, int r) {
    for (int g = 5; g >= 1; --g) c.box(x - g * 2, y - g * 2, w + g * 4, h + g * 4, r + g * 2, rgba(0, 210, 255, 9), rgba(0, 210, 255, 9));
    c.box(x, y, w, h, r, kCyan, kCyan);
    c.box(x + 2, y + 2, w - 4, h - 4, r - 2, kPanelTop, kPanelLow);
    const int i = std::max(5, r / 3);
    // the fine inner line
    c.box(x + i, y + i, w - 2 * i, 1, 0, rgba(115, 238, 255, 90), rgba(115, 238, 255, 90));
    c.box(x + i, y + h - i, w - 2 * i, 1, 0, rgba(115, 238, 255, 90), rgba(115, 238, 255, 90));
    c.box(x + i, y + i, 1, h - 2 * i, 0, rgba(115, 238, 255, 90), rgba(115, 238, 255, 90));
    c.box(x + w - i, y + i, 1, h - 2 * i, 0, rgba(115, 238, 255, 90), rgba(115, 238, 255, 90));
}
// the notch under the panel's top edge, with its title
void notch(Canvas &c, int cx, int y, const std::string &title, int px) {
    const std::string t = ttf::upper(title);
    const int w = ttf::width(ttf::Face::title, px, t) + px * 4, h = px * 2;
    c.box(cx - w / 2 - 2, y - 6, w + 4, h + 8, px / 2 + 2, rgba(68, 229, 255), rgba(68, 229, 255));
    c.box(cx - w / 2, y - 6, w, h + 6, px / 2, rgba(16, 120, 184), rgba(5, 58, 102));
    ttf::draw(&c, ttf::Face::title, cx - (w - px * 4) / 2, y + (h - px) / 2, px, t, rgba(255, 255, 255), true);
}
}  // namespace look

std::vector<SDL_Rect> g_hit;  // where each item is, for the mouse
std::vector<std::string> g_activity = {"Interface prête.", "Choisis l'image .iso ou .chd de ton disque, ou copie le disque depuis ton lecteur, pour construire le jeu."};

void draw(ui::Canvas &c, double seconds) {
    using namespace ui;
    using namespace look;
    look::background(c);
    look::rings(c, seconds);
    look::particles(c);
    const int W = c.width, H = c.height;
    const int u = std::max(1, std::min(W / 110, H / 72));  // the unit: about 10 pixels in a 1100 x 720 window
    // the top bar
    c.box(0, 0, W, 3 * u, 0, rgba(2, 18, 38, 205), rgba(2, 18, 38, 205));
    c.box(0, 3 * u, W, 1, 0, kCyanDim, kCyanDim);
    const bool ready = built();
    c.disc(2 * u, 3 * u / 2, u / 3 + 1, ready ? kGreen : kAmber);
    ttf::draw(&c, ttf::Face::title, 3 * u, u / 2, u * 11 / 10, ready ? "JEU CONSTRUIT : PRÊT" : "JEU À CONSTRUIRE", ready ? kGreen : kAmber, true);
    const std::string version = std::string("LAUNCHER v") + kVersion;
    ttf::draw(&c, ttf::Face::title, W - 2 * u - ttf::width(ttf::Face::title, u * 11 / 10, version), u / 2, u * 11 / 10, version, rgba(160, 230, 255), true);

    // the main panel and the side one
    const bool wide = W > 95 * u;
    const int side_w = wide ? 30 * u : 0, gap = wide ? 2 * u : 0, main_w = std::min(W - 4 * u - side_w - gap, 62 * u);
    const int total = main_w + gap + side_w, mx = (W - total) / 2, my = 6 * u, mh = H - my - 6 * u;
    look::panel(c, mx, my, main_w, mh, 2 * u);
    std::string notch_title = "Menu principal";
    if (g.page == Page::settings) notch_title = "Réglages";
    else if (g.page == Page::tools) notch_title = "Outils : textures et films";
    else if (g.page == Page::drives) notch_title = "Choisir le lecteur";
    else if (g.page == Page::job && g.job) notch_title = g.job->title();
    else if (g.page == Page::message) notch_title = g.message_title;
    look::notch(c, mx + main_w / 2, my, notch_title, u * 13 / 10);

    // the title: the launcher's name, and the game it is for, in plain words
    int y = my + 5 * u;
    const std::string title = "RETOUR VERS LE PASSÉ";
    const int tpx = std::min(u * 3, main_w / 16);
    const int tw = ttf::width(ttf::Face::title, tpx, title);
    for (int g2 = 3; g2 >= 1; --g2) ttf::draw(&c, ttf::Face::title, mx + (main_w - tw) / 2, y + g2 - 1, tpx, title, rgba(0, 229, 255, 40), true);
    ttf::draw(&c, ttf::Face::title, mx + (main_w - tw) / 2, y, tpx, title, rgba(255, 255, 255), true);
    y += tpx + u;
    const std::string sub = "POUR CODE LYOKO : PLONGEZ VERS L'INFINI (PS2)";
    ttf::draw(&c, ttf::Face::title, mx + (main_w - ttf::width(ttf::Face::title, u * 11 / 10, sub)) / 2, y, u * 11 / 10, sub, kAmber);
    y += 3 * u;

    // the disc's line
    const int bx = mx + 3 * u, bw = main_w - 6 * u;
    c.box(bx, y, bw, 3 * u, u, rgba(2, 25, 51, 200), rgba(2, 25, 51, 200));
    std::string disc_text;
    std::uint32_t disc_col = kAmber;
    if (g_set.iso.empty()) disc_text = "AUCUN DISQUE CHOISI";
    else if (!g.disc_info.readable) disc_text = "DISQUE ILLISIBLE", disc_col = kRed;
    else if (g.disc_info.serial != kSerial) disc_text = "PAS LE BON JEU : " + g.disc_info.serial, disc_col = kRed;
    else disc_text = "DISQUE RECONNU : " + g.disc_info.serial, disc_col = kGreen;
    c.disc(bx + 3 * u / 2, y + 3 * u / 2, u / 3 + 1, disc_col);
    ttf::draw(&c, ttf::Face::title, bx + 5 * u / 2, y + u, u * 11 / 10, disc_text, disc_col, true);
    const std::string kind = ".ISO (PS2)";
    ttf::draw(&c, ttf::Face::text, bx + bw - u - ttf::width(ttf::Face::text, u * 14 / 10, kind), y + 3 * u / 4, u * 14 / 10, kind, rgba(160, 230, 255));
    y += 5 * u;

    // the page's own content
    if (g.page == Page::job && g.job) {
        const std::vector<std::string> lines = g.job->lines();
        std::string what;
        const int step = build_step(lines, what);
        const bool running = g.job->running();
        const bool good = !running && g.job->result() == 0;
        const std::string state = running ? (what.empty() ? "En cours..." : what) : good ? "Terminé." : "Échec (code " + std::to_string(g.job->result()) + ") : voir les lignes ci-dessous.";
        const int pct = running ? std::max(0, step) * 100 / 6 : 100;
        ttf::draw(&c, ttf::Face::title, bx, y, u * 12 / 10, ttf::upper(state), running ? rgba(160, 230, 255) : good ? kGreen : kRed, true);
        const std::string p = std::to_string(pct) + "%";
        ttf::draw(&c, ttf::Face::title, bx + bw - ttf::width(ttf::Face::title, u * 12 / 10, p), y, u * 12 / 10, p, kAmber, true);
        y += 2 * u;
        look::bevel(c, bx, y, bw, 2 * u, u, kCyan, kCyan);
        look::bevel(c, bx + 1, y + 1, bw - 2, 2 * u - 2, u - 1, kDark, kDark);
        const int fill = (bw - 6) * pct / 100;
        if (fill > 2 * u)
            for (int i = 0; i < fill; i += std::max(1, u / 2)) {  // cyan to green to orange
                const int t = i * 200 / std::max(1, bw);
                const std::uint32_t col = t < 100 ? mix(rgba(0, 200, 255), kGreen, t, 100) : mix(kGreen, rgba(255, 174, 43), t - 100, 100);
                look::bevel(c, bx + 3 + i, y + 3, std::min(fill - i, std::max(1, u / 2)) + 1, 2 * u - 6, 0, col, col);
            }
        y += 3 * u;
        // the steps of the build, lit as they come
        static const char *const kSteps[] = {"OUTILS", "DISQUE", "PROGRAMME", "CODE C++", "EXPLORATION", "UNITÉS VECTORIELLES", "CONSTRUCTION"};
        const int n = 7, cw = (bw - (n - 1) * u / 2) / n;
        for (int i = 0; i < n; ++i) {
            const bool done = !running ? good : i < step, now = running && i == step;
            const std::uint32_t edge = done ? kGreen : now ? kAmber : kCyanDim, fillc = done ? rgba(46, 255, 168, 40) : now ? rgba(255, 174, 43, 50) : rgba(0, 60, 90, 120);
            const int x0 = bx + i * (cw + u / 2);
            c.box(x0, y, cw, 2 * u, u / 3, edge, edge);
            c.box(x0 + 1, y + 1, cw - 2, 2 * u - 2, u / 3, fillc, fillc);
            const std::string label = std::to_string(i) + ". " + kSteps[i];
            int lp = u * 8 / 10;
            while (lp > 6 && ttf::width(ttf::Face::title, lp, label) > cw - 4) --lp;
            ttf::draw(&c, ttf::Face::title, x0 + (cw - ttf::width(ttf::Face::title, lp, label)) / 2, y + u - lp / 2, lp, label, done ? kGreen : now ? kAmber : rgba(120, 190, 220));
        }
        y += 3 * u;
        const int box_h = std::max(6 * u, my + mh - y - 8 * u);
        c.box(bx, y, bw, box_h, u, kCyanDim, kCyanDim);
        c.box(bx + 1, y + 1, bw - 2, box_h - 2, u, rgba(1, 14, 29, 235), rgba(1, 14, 29, 235));
        const int lpx = u * 13 / 10, rows = std::max(1, (box_h - u) / (lpx + 2));
        std::vector<std::string> shown;
        const std::size_t chars = static_cast<std::size_t>(std::max(20, (bw - 2 * u) / std::max(1, lpx / 2)));
        for (std::size_t i = lines.size() > 300 ? lines.size() - 300 : 0; i < lines.size(); ++i)
            for (const std::string &w : wrap(lines[i], chars)) shown.push_back(w);
        const std::size_t first = shown.size() > static_cast<std::size_t>(rows) ? shown.size() - rows : 0;
        for (std::size_t i = first; i < shown.size(); ++i)
            ttf::draw(&c, ttf::Face::text, bx + u, y + u / 2 + static_cast<int>(i - first) * (lpx + 2), lpx, shown[i], shown[i].rfind("==", 0) == 0 ? kGreen : rgba(170, 230, 255));
        y += box_h + u;
    } else if (g.page == Page::message) {
        const int lpx = u * 16 / 10;
        const std::size_t chars = static_cast<std::size_t>(std::max(20, (bw - 2 * u) / std::max(1, lpx / 2)));
        std::vector<std::string> lines = wrap(g.message, chars);
        if (!g.message_command.empty()) {
            lines.push_back("");
            for (const std::string &l : wrap(g.message_command, chars)) lines.push_back(l);
        }
        const int box_h = static_cast<int>(lines.size()) * (lpx + 3) + 2 * u;
        c.box(bx, y, bw, box_h, u, kCyanDim, kCyanDim);
        c.box(bx + 1, y + 1, bw - 2, box_h - 2, u, rgba(1, 14, 29, 235), rgba(1, 14, 29, 235));
        for (std::size_t i = 0; i < lines.size(); ++i) ttf::draw(&c, ttf::Face::text, bx + u, y + u + static_cast<int>(i) * (lpx + 3), lpx, lines[i], kInk);
        y += box_h + 2 * u;
    }
    // the buttons
    g_hit.clear();
    const int bh = std::min(4 * u + u / 2, std::max(3 * u, (my + mh - y - 2 * u) / std::max<int>(1, static_cast<int>(g.items.size())) - u));
    const int btn_w = g.page == Page::job || g.page == Page::message ? std::min(bw, 26 * u) : bw;
    for (std::size_t i = 0; i < g.items.size(); ++i) {
        const Item &it = g.items[i];
        const bool lit = static_cast<int>(i) == g.selected;
        const int h = it.big ? bh + u : bh;
        const SDL_Rect r{mx + (main_w - btn_w) / 2, y, btn_w, h};
        g_hit.push_back(r);
        look::button(c, r.x, r.y, r.w, r.h, lit, it.usable, it.text == "Quitter", it.text, it.big ? u * 17 / 10 : u * 12 / 10);
        y += h + u;
    }

    // the side panel: the disc, the settings in short, and the activity
    if (wide) {
        const int sx = mx + main_w + gap, sy = my, sh = mh;
        look::panel(c, sx, sy, side_w, sh, 2 * u);
        int yy = sy + 2 * u;
        ttf::draw(&c, ttf::Face::title, sx + 2 * u, yy, u * 11 / 10, "INFOS", rgba(160, 230, 255), true);
        yy += 2 * u;
        c.box(sx + 2 * u, yy, side_w - 4 * u, 1, 0, kCyanDim, kCyanDim);
        yy += u;
        const auto row = [&](const std::string &k, const std::string &v, std::uint32_t col) {
            ttf::draw(&c, ttf::Face::text, sx + 2 * u, yy, u * 14 / 10, k, rgba(120, 200, 230));
            std::string vv = v;
            while (vv.size() > 4 && ttf::width(ttf::Face::text, u * 14 / 10, vv) > side_w - 16 * u) vv = vv.substr(0, vv.size() - 4) + "...";
            ttf::draw(&c, ttf::Face::text, sx + side_w - 2 * u - ttf::width(ttf::Face::text, u * 14 / 10, vv), yy, u * 14 / 10, vv, col);
            yy += 2 * u;
        };
        static const char *const kLang[] = {"", "Anglais", "Français", "Espagnol", "Allemand", "Italien"};
        row("Disque :", g.disc_info.readable ? (g.disc_info.serial == kSerial ? "Reconnu" : "Pas le bon jeu") : g_set.iso.empty() ? "Non choisi" : "Illisible",
            g.disc_info.readable && g.disc_info.serial == kSerial ? kGreen : kAmber);
        row("Fichier :", g_set.iso.empty() ? "-" : fs::u8path(g_set.iso).filename().u8string(), kInk);
        row("Région :", g.disc_info.serial == kSerial ? "PAL (Europe)" : "-", kInk);
        row("Langue :", kLang[g_set.language], kGreen);
        row("Fréquence :", std::to_string(g_set.hz) + " Hz", kInk);
        row("Jeu :", built() ? "Construit" : "À construire", built() ? kGreen : kAmber);
        yy += u;
        ttf::draw(&c, ttf::Face::title, sx + 2 * u, yy, u * 9 / 10, "JOURNAL", rgba(120, 200, 230), true);
        yy += 2 * u;
        const int lh = sy + sh - 2 * u - yy;
        c.box(sx + 2 * u, yy, side_w - 4 * u, lh, u, kCyanDim, kCyanDim);
        c.box(sx + 2 * u + 1, yy + 1, side_w - 4 * u - 2, lh - 2, u, rgba(1, 14, 29, 225), rgba(1, 14, 29, 225));
        const int lpx = u * 12 / 10;
        std::vector<std::string> shown;
        const std::size_t chars = static_cast<std::size_t>(std::max(16, (side_w - 6 * u) / std::max(1, lpx / 2)));
        for (const std::string &a : g_activity)
            for (const std::string &w : wrap(a, chars)) shown.push_back(w);
        const int rows = std::max(1, (lh - u) / (lpx + 2));
        const std::size_t first = shown.size() > static_cast<std::size_t>(rows) ? shown.size() - rows : 0;
        for (std::size_t i = first; i < shown.size(); ++i) ttf::draw(&c, ttf::Face::text, sx + 3 * u, yy + u / 2 + static_cast<int>(i - first) * (lpx + 2), lpx, shown[i], rgba(170, 230, 255));
    }

    // the bottom bar: the buttons, as the player's controller labels them, and the last notice
    c.box(0, H - 4 * u, W, 4 * u, 0, rgba(2, 18, 38, 205), rgba(2, 18, 38, 205));
    c.box(0, H - 4 * u, W, 1, 0, kCyanDim, kCyanDim);
    const Style st = shown_style();
    const int by = H - 2 * u, bsz = 2 * u + u / 2;
    int x = W / 2 - 22 * u;
    ttf::draw(&c, ttf::Face::title, x, by - u / 2, u * 11 / 10, "HAUT / BAS : NAVIGUER", rgba(160, 230, 255), true);
    x += 17 * u;
    x += pads::draw(c, st, Face::bottom, x, by, bsz, rgba(2, 30, 55), kAmber, pictures_folder(), launcher_images::button) + u;
    ttf::draw(&c, ttf::Face::title, x, by - u / 2, u * 11 / 10, "SÉLECTIONNER", rgba(160, 230, 255), true);
    x += 11 * u;
    x += pads::draw(c, st, Face::right, x, by, bsz, rgba(2, 30, 55), kAmber, pictures_folder(), launcher_images::button) + u;
    ttf::draw(&c, ttf::Face::title, x, by - u / 2, u * 11 / 10, "RETOUR", rgba(160, 230, 255), true);
    if (!g.notice.empty()) ttf::draw(&c, ttf::Face::text, mx, my + mh + u / 2, u * 14 / 10, g.notice, kGreen);
}

void move(int d) {
    const int n = static_cast<int>(g.items.size());
    for (int k = 0; k < n; ++k) {
        g.selected = (g.selected + d + n) % n;
        if (g.items[g.selected].usable) return;
    }
}

void note(const std::string &line) {
    if (!line.empty() && (g_activity.empty() || g_activity.back() != line)) g_activity.push_back(line);
}

void choose(int d) {
    if (g.selected < 0 || g.selected >= static_cast<int>(g.items.size()) || !g.items[g.selected].usable) return;
    g.notice.clear();
    g.items[g.selected].act(d);
}

void back() {
    if (g.page == Page::job) {
        if (!(g.job && g.job->running())) choose(0);
        return;
    }
    if (g.page != Page::home) g.page = Page::home, g.selected = 0;
}

}  // namespace

int main(int, char **) {
    SDL_SetHint(SDL_HINT_GAMECONTROLLER_USE_BUTTON_LABELS, "0");  // by place: the bottom button is OK on every controller
#ifdef _WIN32
    SDL_SetHint("SDL_WINDOWS_DPI_AWARENESS", "permonitorv2");  // sharp on a screen at 125 or 150 %
#endif
    if (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_GAMECONTROLLER) != 0) {
        std::fprintf(stderr, "SDL: %s\n", SDL_GetError());
        return 1;
    }
    g_data = platform::data_folder();
    if (const char *t = std::getenv("RVLP_MANETTE")) g.controller = pads::style_from(t);  // to look at the buttons without that controller
    load_settings();
    check_disc();
    platform::remove_old_launcher();
    start_update_check();
    {
        std::error_code ec;
        if (fs::exists(g_data / "construire_au_demarrage", ec)) {
            fs::remove(g_data / "construire_au_demarrage", ec);
            if (!g_set.iso.empty() && g.disc_info.readable) build();
            else g.notice = "Lanceur et moteur mis à jour : choisis ton disque pour construire le jeu.";
        }
    }
    SDL_Window *window = SDL_CreateWindow("Retour vers le Passe", SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED, 1100, 720, SDL_WINDOW_RESIZABLE | SDL_WINDOW_ALLOW_HIGHDPI);
    if (window) {  // the launcher's icon on its window (the taskbar on Windows and Linux)
#include "icone.inc"
        if (SDL_Surface *icon = SDL_CreateRGBSurfaceWithFormatFrom(const_cast<unsigned int *>(kIcon64), 64, 64, 32, 64 * 4, SDL_PIXELFORMAT_ABGR8888)) {
            SDL_SetWindowIcon(window, icon);
            SDL_FreeSurface(icon);
        }
    }
    SDL_Renderer *renderer = SDL_CreateRenderer(window, -1, SDL_RENDERER_ACCELERATED | SDL_RENDERER_PRESENTVSYNC);
    if (!renderer) renderer = SDL_CreateRenderer(window, -1, 0);
    SDL_Texture *texture = nullptr;
    ui::Canvas canvas;
    std::vector<SDL_GameController *> controllers;
    Uint32 last_axis = 0;
    while (!g.quit) {
        read_update_check();
        SDL_Event e;
        bool any = SDL_WaitEventTimeout(&e, 33);  // the particles and rings move: about 30 pictures a second
        while (any) {
            switch (e.type) {
            case SDL_QUIT: g.quit = true; break;
            case SDL_DROPFILE: {
                g_set.iso = e.drop.file;
                SDL_free(e.drop.file);
                save_settings();
                check_disc();
                g.page = Page::home;
                break;
            }
            case SDL_CONTROLLERDEVICEADDED:
                if (SDL_GameController *pad = SDL_GameControllerOpen(e.cdevice.which)) {
                    controllers.push_back(pad);
                    g.controller = style_of(pad);
                    g.controller_name = SDL_GameControllerName(pad) ? SDL_GameControllerName(pad) : "";
                }
                break;
            case SDL_CONTROLLERBUTTONDOWN: {
                if (SDL_GameController *pad = SDL_GameControllerFromInstanceID(e.cbutton.which)) {
                    g.controller = style_of(pad);
                    g.controller_name = SDL_GameControllerName(pad) ? SDL_GameControllerName(pad) : "";
                }
                switch (e.cbutton.button) {
                case SDL_CONTROLLER_BUTTON_DPAD_UP: move(-1); break;
                case SDL_CONTROLLER_BUTTON_DPAD_DOWN: move(1); break;
                case SDL_CONTROLLER_BUTTON_DPAD_LEFT: choose(-1); break;
                case SDL_CONTROLLER_BUTTON_DPAD_RIGHT: choose(1); break;
                case SDL_CONTROLLER_BUTTON_A:  // by place, the bottom one; on Nintendo controllers A (on the right) is OK
                    if (g.controller == Style::nintendo) back(); else choose(0);
                    break;
                case SDL_CONTROLLER_BUTTON_B:
                    if (g.controller == Style::nintendo) choose(0); else back();
                    break;
                case SDL_CONTROLLER_BUTTON_START: choose(0); break;
                }
                break;
            }
            case SDL_CONTROLLERAXISMOTION:
                if (e.caxis.axis == SDL_CONTROLLER_AXIS_LEFTY && std::abs(e.caxis.value) > 20000 && SDL_GetTicks() - last_axis > 220) {
                    move(e.caxis.value > 0 ? 1 : -1);
                    last_axis = SDL_GetTicks();
                }
                break;
            case SDL_KEYDOWN:
                g.controller = Style::keyboard;
                g.controller_name.clear();
                switch (e.key.keysym.sym) {
                case SDLK_UP: move(-1); break;
                case SDLK_DOWN: case SDLK_TAB: move(1); break;
                case SDLK_LEFT: choose(-1); break;
                case SDLK_RIGHT: choose(1); break;
                case SDLK_RETURN: case SDLK_KP_ENTER: case SDLK_SPACE: choose(0); break;
                case SDLK_ESCAPE: case SDLK_BACKSPACE: back(); break;
                }
                break;
            case SDL_MOUSEMOTION:
            case SDL_MOUSEBUTTONDOWN: {
                int ww, wh, rw, rh;
                SDL_GetWindowSize(window, &ww, &wh);
                SDL_GetRendererOutputSize(renderer, &rw, &rh);
                const int mx = (e.type == SDL_MOUSEMOTION ? e.motion.x : e.button.x) * rw / std::max(ww, 1);
                const int my = (e.type == SDL_MOUSEMOTION ? e.motion.y : e.button.y) * rh / std::max(wh, 1);
                for (std::size_t i = 0; i < g_hit.size(); ++i) {
                    const SDL_Rect &r = g_hit[i];
                    if (mx >= r.x && mx < r.x + r.w && my >= r.y && my < r.y + r.h && g.items[i].usable) {
                        g.selected = static_cast<int>(i);
                        if (e.type == SDL_MOUSEBUTTONDOWN) {
                            // a click on the left third of a setting goes back, elsewhere forward
                            // a line with a choice in it (< x2 >) on the tools page: a click on its right third changes the choice
                            const bool choice = g.items[i].text.find(" < x") != std::string::npos;
                            choose(e.button.button == SDL_BUTTON_RIGHT ? -1 : g.page == Page::settings ? (mx < r.x + r.w / 3 ? -1 : 1)
                                                                       : choice && mx > r.x + 2 * r.w / 3 ? 1 : 0);
                        }
                    }
                }
                break;
            }
            }
            any = SDL_PollEvent(&e);
        }
        fill_items();
        {  // the notices also go to the journal on the side
            static std::string last;
            if (g.notice != last) note(last = g.notice);
            static platform::Job *last_job = nullptr;
            static bool was_running = false;
            if (g.job.get() != last_job) {
                last_job = g.job.get();
                if (last_job) note(last_job->title() + " : commencé.");
                was_running = last_job != nullptr;
            } else if (last_job && was_running && !last_job->running()) {
                was_running = false;
                note(last_job->title() + (last_job->result() == 0 ? " : terminé." : " : échec."));
            }
        }
        int w, h;
        SDL_GetRendererOutputSize(renderer, &w, &h);
        if (w != canvas.width || h != canvas.height || !texture) {
            if (texture) SDL_DestroyTexture(texture);
            texture = SDL_CreateTexture(renderer, SDL_PIXELFORMAT_ABGR8888, SDL_TEXTUREACCESS_STREAMING, w, h);
            canvas.resize(w, h);
        }
        draw(canvas, SDL_GetTicks() / 1000.0);
        SDL_UpdateTexture(texture, nullptr, canvas.px.data(), w * 4);
        SDL_RenderCopy(renderer, texture, nullptr, nullptr);
        SDL_RenderPresent(renderer);
    }
    g.job.reset();
    for (SDL_GameController *pad : controllers) SDL_GameControllerClose(pad);
    SDL_Quit();
    return 0;
}
