// Retour vers le Passe : what differs between Windows, macOS and Linux.
#pragma once

#include <atomic>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace platform {

namespace fs = std::filesystem;

// Where the launcher keeps what it makes, in the user's own folder (no administrator rights needed):
//   Windows %LOCALAPPDATA%\RetourVersLePasse, macOS ~/Library/Application Support/RetourVersLePasse,
//   Linux $XDG_DATA_HOME/RetourVersLePasse (~/.local/share/RetourVersLePasse).
fs::path data_folder();
// The folder the launcher's own files came with (the engine's sources, the corrections, the tools): next to the program, or in the
// app bundle's Resources on macOS.
fs::path shipped_folder();
// What the "Mettre à jour" button replaces: the folder of RetourVersLePasse.exe (Windows), the .app (macOS), the .AppImage
// file (Linux, empty when the launcher does not run from one). The version of the launcher, from its package (empty when built by hand).
fs::path launcher_location();
std::string launcher_version();
void relaunch();            // starts the launcher again (after it replaced itself)
void remove_old_launcher(); // what a self-update set aside (Windows cannot delete a running program, only rename it)

// The user picks a disc image; empty when they give up. On macOS a system dialog (osascript), on Linux zenity or kdialog, on Windows
// the common file dialog.
std::string choose_file(const std::string &title, const std::vector<std::string> &extensions);
std::string choose_folder(const std::string &title);
void open_in_file_browser(const fs::path &folder);
void open_url(const std::string &url);

// A program run in the background, its output gathered line by line.
class Job {
public:
    // `command` is given to the shell: bash on macOS and Linux, the bash the launcher installed on Windows. On Windows a command
    // that starts with "powershell:" goes to PowerShell instead (for installing the tools, before there is a bash).
    Job(std::string title, std::string command, fs::path folder, std::map<std::string, std::string> env);
    // Work of the launcher's own, in its own thread: it says its lines with say() and looks at stopping(); what it returns is the
    // result (0: done).
    Job(std::string title, std::function<int(Job &)> work);
    void say(const std::string &line);
    bool stopping() const { return stop_.load(); }
    ~Job();
    bool running() const { return running_.load(); }
    int result() const { return result_.load(); }
    std::vector<std::string> lines();       // everything so far
    std::string last_line();
    const std::string &title() const { return title_; }
    void stop();

private:
    std::string title_;
    std::mutex m_;
    std::vector<std::string> lines_;
    std::atomic<bool> running_{true};
    std::atomic<int> result_{-1};
    std::atomic<long long> pid_{0};
    std::atomic<bool> stop_{false};
    std::thread thread_;
};

// The disc drives (CD, DVD) and the name of the disc in each ("" when none or unknown): Windows D:, macOS /dev/disk4, Linux /dev/sr0.
struct Drive {
    std::string device, disc;
};
std::vector<Drive> disc_drives();
// Copies the disc in `drive` sector by sector into the image `out` (an .iso), saying how far it is; 0 when done.
int copy_disc(const Drive &drive, const fs::path &out, Job &job);

// Starts the game and does not wait for it.
bool start(const std::vector<std::string> &args, const fs::path &folder, const std::map<std::string, std::string> &env, const fs::path &log);

// Windows: the PATH as the system and the user have it now (from the registry, so that tools installed after the launcher started
// are found without restarting), with winget's folder of links; "" elsewhere.
std::string windows_path();
// The bash that runs the build scripts ("" when there is none yet).
std::string bash();
// A program found on the PATH or in the usual places of the system's package manager ("" when missing).
std::string find_program(const std::string &name);
std::string system_name();  // "windows", "macos" or "linux"

}  // namespace platform
