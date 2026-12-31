// Runs a command written for a POSIX shell (single quotes, '[v]' maps, ffmpeg filters) on every system.
// On macOS and Linux that is system() and popen() as they are. On Windows those go through cmd.exe, which does not know single
// quotes and reads "C:/..." as a drive followed by a switch ("'C:' n'est pas reconnu..."), so the command is written into a
// small script that bash (from Git for Windows, which the launcher runs its tools in) runs instead.
#pragma once
#include <cstdio>
#include <cstdlib>
#include <string>

#ifdef _WIN32
#include <atomic>
#include <filesystem>
#include <fstream>
#include <process.h>

namespace commande {
inline std::string script(const std::string &cmd, std::string &file) {
    static std::atomic<unsigned> n{0};
    const std::filesystem::path p = std::filesystem::temp_directory_path() /
                                    ("rvlp_" + std::to_string(_getpid()) + "_" + std::to_string(n++) + ".sh");
    std::ofstream(p, std::ios::binary) << cmd << "\n";
    file = p.string();
    return "bash \"" + file + "\"";
}
inline int run(const std::string &cmd) {
    std::string file;
    const int r = std::system(("\"" + script(cmd, file) + "\"").c_str());
    std::remove(file.c_str());
    return r;
}
struct Pipe {
    std::FILE *f = nullptr;
    std::string file;
};
inline std::FILE *open(const std::string &cmd, Pipe &pipe) {
    pipe.f = _popen(("\"" + script(cmd, pipe.file) + "\"").c_str(), "rb");  // binary: the raw pictures must not have their bytes 0x0D 0x0A changed
    return pipe.f;
}
inline void close(Pipe &pipe) {
    if (pipe.f) _pclose(pipe.f);
    std::remove(pipe.file.c_str());
    pipe.f = nullptr;
}
}  // namespace commande
#else
namespace commande {
inline int run(const std::string &cmd) { return std::system(cmd.c_str()); }
struct Pipe {
    std::FILE *f = nullptr;
};
inline std::FILE *open(const std::string &cmd, Pipe &pipe) { return pipe.f = popen(cmd.c_str(), "r"); }
inline void close(Pipe &pipe) {
    if (pipe.f) pclose(pipe.f);
    pipe.f = nullptr;
}
}  // namespace commande
#endif
