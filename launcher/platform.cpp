#include "platform.hpp"

#include <array>
#include <fstream>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <winioctl.h>
#include <commdlg.h>
#include <shellapi.h>
#include <shlobj.h>
#else
#include <csignal>
#include <fcntl.h>
#include <spawn.h>
#include <sys/wait.h>
#include <unistd.h>
extern char **environ;
#endif
#ifdef __APPLE__
#include <mach-o/dyld.h>
#endif

namespace platform {
namespace {

std::string env(const char *name) {
    const char *v = std::getenv(name);
    return v ? v : "";
}

fs::path program_folder() {
#ifdef _WIN32
    wchar_t buffer[MAX_PATH * 4];
    const DWORD n = GetModuleFileNameW(nullptr, buffer, static_cast<DWORD>(std::size(buffer)));
    return fs::path(std::wstring(buffer, n)).parent_path();
#elif defined(__APPLE__)
    char buffer[4096];
    std::uint32_t size = sizeof buffer;
    if (_NSGetExecutablePath(buffer, &size) == 0) return fs::weakly_canonical(buffer).parent_path();
    return fs::current_path();
#else
    std::error_code ec;
    const fs::path self = fs::read_symlink("/proc/self/exe", ec);
    return ec ? fs::current_path() : self.parent_path();
#endif
}

// a word for the shell, between single quotes
std::string shq(const std::string &s) {
    std::string o = "'";
    for (char c : s) o += c == '\'' ? std::string("'\\''") : std::string(1, c);
    return o + "'";
}

// a program's whole output (for the dialogs, and the Mac's disc drives)
[[maybe_unused]] std::string output_of(const std::string &command) {
    std::string out;
#ifdef _WIN32
    FILE *p = _popen(command.c_str(), "r");
#else
    FILE *p = popen(command.c_str(), "r");
#endif
    if (!p) return out;
    std::array<char, 4096> buffer;
    while (std::fgets(buffer.data(), static_cast<int>(buffer.size()), p)) out += buffer.data();
#ifdef _WIN32
    _pclose(p);
#else
    pclose(p);
#endif
    while (!out.empty() && (out.back() == '\n' || out.back() == '\r')) out.pop_back();
    return out;
}

}  // namespace

std::string system_name() {
#ifdef _WIN32
    return "windows";
#elif defined(__APPLE__)
    return "macos";
#else
    return "linux";
#endif
}

fs::path data_folder() {
    fs::path base;
#ifdef _WIN32
    base = env("LOCALAPPDATA");
    if (base.empty()) base = fs::path(env("USERPROFILE")) / "AppData" / "Local";
#elif defined(__APPLE__)
    base = fs::path(env("HOME")) / "Library" / "Application Support";
#else
    base = env("XDG_DATA_HOME");
    if (base.empty()) base = fs::path(env("HOME")) / ".local" / "share";
#endif
    const fs::path folder = base / "RetourVersLePasse";
    std::error_code ec;
    fs::create_directories(folder, ec);
    return folder;
}

fs::path shipped_folder() {
    const fs::path here = program_folder();
    for (const fs::path &p : {here / "moteur", here.parent_path() / "Resources" / "moteur", here.parent_path() / "moteur"})
        if (fs::exists(p / "scripts" / "port.sh")) return p.parent_path();
    return here;
}

#ifdef _WIN32
namespace {
std::wstring registry_path(HKEY root, const wchar_t *key) {
    DWORD size = 0;
    if (RegGetValueW(root, key, L"Path", RRF_RT_REG_SZ | RRF_RT_REG_EXPAND_SZ | RRF_NOEXPAND, nullptr, nullptr, &size) != ERROR_SUCCESS || !size) return L"";
    std::wstring raw(size / sizeof(wchar_t) + 1, L'\0');
    if (RegGetValueW(root, key, L"Path", RRF_RT_REG_SZ | RRF_RT_REG_EXPAND_SZ | RRF_NOEXPAND, nullptr, raw.data(), &size) != ERROR_SUCCESS) return L"";
    raw.resize(wcslen(raw.c_str()));
    std::wstring out(32768, L'\0');
    const DWORD n = ExpandEnvironmentStringsW(raw.c_str(), out.data(), static_cast<DWORD>(out.size()));
    out.resize(n ? n - 1 : 0);
    return out;
}
}  // namespace
#endif

std::string windows_path() {
#ifdef _WIN32
    std::wstring path = registry_path(HKEY_LOCAL_MACHINE, L"SYSTEM\\CurrentControlSet\\Control\\Session Manager\\Environment") + L";" +
                        registry_path(HKEY_CURRENT_USER, L"Environment");
    if (const wchar_t *local = _wgetenv(L"LOCALAPPDATA")) path += L";" + std::wstring(local) + L"\\Microsoft\\WinGet\\Links";
    if (const wchar_t *now = _wgetenv(L"PATH")) path += L";" + std::wstring(now);
    return fs::path(path).u8string();
#else
    return "";
#endif
}

std::string find_program(const std::string &name) {
#ifdef _WIN32
    // in the PATH as it is now; not the Store's stand-ins in WindowsApps (a "python" there only opens the Store)
    const std::string file = name.find('.') == std::string::npos ? name + ".exe" : name;
    std::string path = windows_path();
    for (std::size_t start = 0; start <= path.size();) {
        std::size_t end = path.find(';', start);
        if (end == std::string::npos) end = path.size();
        const std::string dir = path.substr(start, end - start);
        start = end + 1;
        if (dir.empty() || (dir.find("WindowsApps") != std::string::npos && file != "winget.exe")) continue;
        std::error_code ec;
        const fs::path p = fs::u8path(dir) / file;
        if (fs::exists(p, ec)) return p.u8string();
    }
    return "";
#else
    for (const char *dir : {"/opt/homebrew/bin", "/usr/local/bin", "/usr/bin", "/bin"}) {
        const fs::path p = fs::path(dir) / name;
        if (access(p.c_str(), X_OK) == 0) return p.string();
    }
    return output_of("command -v " + shq(name) + " 2>/dev/null");
#endif
}

std::string bash() {
#ifdef _WIN32
    const fs::path mine = data_folder() / "outils" / "git" / "bin" / "bash.exe";
    if (fs::exists(mine)) return mine.string();
    for (const char *p : {"C:\\Program Files\\Git\\bin\\bash.exe", "C:\\Program Files (x86)\\Git\\bin\\bash.exe"})
        if (fs::exists(p)) return p;
    return "";
#else
    return fs::exists("/bin/bash") ? "/bin/bash" : find_program("bash");
#endif
}

std::string choose_file(const std::string &title, const std::vector<std::string> &extensions) {
#ifdef _WIN32
    std::wstring filter = L"Images de disque";
    filter.push_back(L'\0');
    for (std::size_t i = 0; i < extensions.size(); ++i) {
        if (i) filter += L";";
        filter += L"*." + std::wstring(extensions[i].begin(), extensions[i].end());
    }
    filter.push_back(L'\0');
    filter += L"Tous les fichiers";
    filter.push_back(L'\0');
    filter += L"*.*";
    filter.push_back(L'\0');
    wchar_t file[MAX_PATH * 4] = {};
    std::wstring wtitle(title.begin(), title.end());
    OPENFILENAMEW of{};
    of.lStructSize = sizeof of;
    of.lpstrFilter = filter.c_str();
    of.lpstrFile = file;
    of.nMaxFile = static_cast<DWORD>(std::size(file));
    of.lpstrTitle = wtitle.c_str();
    of.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
    if (!GetOpenFileNameW(&of)) return "";
    return fs::path(file).u8string();
#elif defined(__APPLE__)
    std::string types;
    for (const std::string &e : extensions) types += (types.empty() ? "\"" : ", \"") + e + "\"";
    return output_of("osascript -e " + shq("POSIX path of (choose file with prompt \"" + title + "\" of type {" + types + "})") + " 2>/dev/null");
#else
    std::string patterns;
    for (const std::string &e : extensions) patterns += " *." + e + " *." + std::string(1, static_cast<char>(std::toupper(e[0]))) + e.substr(1);
    if (!find_program("zenity").empty())
        return output_of("zenity --file-selection --title=" + shq(title) + " --file-filter=" + shq("Images de disque |" + patterns) + " 2>/dev/null");
    if (!find_program("kdialog").empty()) return output_of("kdialog --getopenfilename ~ " + shq(patterns) + " --title " + shq(title) + " 2>/dev/null");
    return "";
#endif
}

std::string choose_folder(const std::string &title) {
#ifdef _WIN32
    std::wstring wtitle(title.begin(), title.end());
    BROWSEINFOW bi{};
    bi.lpszTitle = wtitle.c_str();
    bi.ulFlags = BIF_RETURNONLYFSDIRS | BIF_NEWDIALOGSTYLE;
    LPITEMIDLIST id = SHBrowseForFolderW(&bi);
    if (!id) return "";
    wchar_t path[MAX_PATH * 4] = {};
    SHGetPathFromIDListW(id, path);
    CoTaskMemFree(id);
    return fs::path(path).u8string();
#elif defined(__APPLE__)
    return output_of("osascript -e " + shq("POSIX path of (choose folder with prompt \"" + title + "\")") + " 2>/dev/null");
#else
    if (!find_program("zenity").empty()) return output_of("zenity --file-selection --directory --title=" + shq(title) + " 2>/dev/null");
    if (!find_program("kdialog").empty()) return output_of("kdialog --getexistingdirectory ~ --title " + shq(title) + " 2>/dev/null");
    return "";
#endif
}

void open_in_file_browser(const fs::path &folder) {
#ifdef _WIN32
    ShellExecuteW(nullptr, L"open", folder.wstring().c_str(), nullptr, nullptr, SW_SHOWNORMAL);
#elif defined(__APPLE__)
    (void)!std::system(("open " + shq(folder.string()) + " &").c_str());
#else
    (void)!std::system(("xdg-open " + shq(folder.string()) + " >/dev/null 2>&1 &").c_str());
#endif
}

fs::path launcher_location() {
#ifdef _WIN32
    return program_folder();
#elif defined(__APPLE__)
    const fs::path here = program_folder();  // .../Retour vers le Passe.app/Contents/MacOS
    return here.filename() == "MacOS" ? here.parent_path().parent_path() : fs::path();
#else
    return env("APPIMAGE");
#endif
}

std::string launcher_version() {
    std::string v;
    std::ifstream(shipped_folder() / "version-lanceur.txt") >> v;
    return v;
}

void relaunch() {
#ifdef _WIN32
    const std::wstring exe = (program_folder() / "RetourVersLePasse.exe").wstring();
    ShellExecuteW(nullptr, L"open", exe.c_str(), nullptr, program_folder().wstring().c_str(), SW_SHOWNORMAL);
#elif defined(__APPLE__)
    (void)!std::system(("open -n " + shq(launcher_location().u8string()) + " &").c_str());
#else
    (void)!std::system(("(sleep 1; " + shq(launcher_location().u8string()) + ") >/dev/null 2>&1 &").c_str());
#endif
}

void remove_old_launcher() {
#ifdef _WIN32
    std::error_code ec;
    for (const char *f : {"RetourVersLePasse.exe.ancien", "SDL2.dll.ancien"}) fs::remove(program_folder() / f, ec);
#endif
}

void open_url(const std::string &url) {
#ifdef _WIN32
    ShellExecuteA(nullptr, "open", url.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
#elif defined(__APPLE__)
    (void)!std::system(("open " + shq(url) + " &").c_str());
#else
    (void)!std::system(("xdg-open " + shq(url) + " >/dev/null 2>&1 &").c_str());
#endif
}

Job::Job(std::string title, std::string command, fs::path folder, std::map<std::string, std::string> vars) : title_(std::move(title)) {
    thread_ = std::thread([this, command, folder, vars] {
        std::string line_prefix;
        for (const auto &[k, v] : vars)
#ifdef _WIN32
        {
            // bash (Git for Windows) wants its PATH its own way: /c/Program Files/Git/bin, with ':' between the folders
            std::string value = v;
            if (k == "PATH") {
                value.clear();
                for (std::size_t start = 0; start <= v.size();) {
                    std::size_t end = v.find(';', start);
                    if (end == std::string::npos) end = v.size();
                    std::string dir = v.substr(start, end - start);
                    start = end + 1;
                    if (dir.empty()) continue;
                    for (char &c : dir) if (c == '\\') c = '/';
                    if (dir.size() >= 2 && dir[1] == ':') dir = "/" + std::string(1, static_cast<char>(std::tolower(static_cast<unsigned char>(dir[0])))) + dir.substr(2);
                    value += (value.empty() ? "" : ":") + dir;
                }
                value += ":/usr/bin:/bin";
            }
            line_prefix += "export " + k + "=" + shq(value) + "; ";
        }
#else
            line_prefix += "export " + k + "=" + shq(v) + "; ";
#endif
#ifdef _WIN32
        if (command.rfind("powershell:", 0) == 0) {  // PowerShell, the script given as UTF-16 in base 64 (no quoting to get wrong)
            const std::wstring script = fs::u8path(command.substr(11)).wstring() + L"\n";
            std::string bytes;
            for (wchar_t c : script) bytes += static_cast<char>(c & 0xFF), bytes += static_cast<char>((c >> 8) & 0xFF);
            static const char *const kB64 = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
            std::string b64;
            for (std::size_t i = 0; i < bytes.size(); i += 3) {
                const unsigned v = static_cast<unsigned char>(bytes[i]) << 16 | (i + 1 < bytes.size() ? static_cast<unsigned char>(bytes[i + 1]) << 8 : 0) |
                                   (i + 2 < bytes.size() ? static_cast<unsigned char>(bytes[i + 2]) : 0);
                b64 += kB64[v >> 18 & 63], b64 += kB64[v >> 12 & 63];
                b64 += i + 1 < bytes.size() ? kB64[v >> 6 & 63] : '=';
                b64 += i + 2 < bytes.size() ? kB64[v & 63] : '=';
            }
            FILE *p = _popen(("powershell -NoProfile -ExecutionPolicy Bypass -EncodedCommand " + b64 + " 2>&1").c_str(), "r");
            if (!p) {
                result_ = 126;
                running_ = false;
                return;
            }
            std::array<char, 8192> buffer;
            while (std::fgets(buffer.data(), static_cast<int>(buffer.size()), p)) {
                std::string line = buffer.data();
                while (!line.empty() && (line.back() == '\n' || line.back() == '\r')) line.pop_back();
                // winget redraws its progress on one line with returns: keep what comes after the last one
                if (const std::size_t r = line.rfind('\r'); r != std::string::npos) line = line.substr(r + 1);
                if (line.find_first_not_of(" -\\|/") == std::string::npos) continue;
                std::lock_guard lock(m_);
                lines_.push_back(line);
            }
            result_ = _pclose(p) == 0 ? 0 : 1;
            running_ = false;
            return;
        }
#endif
        const std::string sh = bash();
        if (sh.empty()) {
            std::lock_guard lock(m_);
            lines_.push_back("bash est introuvable.");
            result_ = 127;
            running_ = false;
            return;
        }
        const std::string script = "cd " + shq(folder.generic_string()) + " && " + line_prefix + command + " 2>&1; echo \"@@fin $?\"";
#ifdef _WIN32
        // the steps go in a file that bash reads (cmd, between the launcher and bash, knows nothing of the quotes bash uses), and
        // bash's own messages come back too
        const fs::path file = data_folder() / "tache.sh";
        {
            std::ofstream out(file, std::ios::binary);
            out << script << "\n";
        }
        const std::string full = "\"\"" + sh + "\" -l \"" + file.generic_u8string() + "\" 2>&1\"";
        FILE *p = _popen(full.c_str(), "r");
#else
        const std::string full = shq(sh) + " -c " + shq("echo \"@@pid $$\"; exec " + shq(sh) + " -c " + shq(script));
        FILE *p = popen(full.c_str(), "r");
#endif
        if (!p) {
            result_ = 126;
            running_ = false;
            return;
        }
        std::array<char, 8192> buffer;
        std::string partial;
        while (std::fgets(buffer.data(), static_cast<int>(buffer.size()), p)) {
            partial += buffer.data();
            if (partial.empty() || (partial.back() != '\n' && partial.size() < 4096)) continue;
            while (!partial.empty() && (partial.back() == '\n' || partial.back() == '\r')) partial.pop_back();
            if (partial.rfind("@@pid ", 0) == 0) pid_ = std::atoll(partial.c_str() + 6);
            else if (partial.rfind("@@fin ", 0) == 0) result_ = std::atoi(partial.c_str() + 6);
            else {
                std::lock_guard lock(m_);
                lines_.push_back(partial);
            }
            partial.clear();
        }
#ifdef _WIN32
        const int status = _pclose(p);
#else
        const int status = pclose(p);
#endif
        if (result_.load() < 0) result_ = status == 0 ? 0 : 1;
        running_ = false;
    });
}

Job::Job(std::string title, std::function<int(Job &)> work) : title_(std::move(title)) {
    thread_ = std::thread([this, work = std::move(work)] {
        result_ = work(*this);
        running_ = false;
    });
}

void Job::say(const std::string &line) {
    std::lock_guard lock(m_);
    lines_.push_back(line);
}

Job::~Job() {
    stop();
    if (thread_.joinable()) thread_.join();
}

void Job::stop() {
    stop_ = true;
#ifndef _WIN32
    if (running_.load() && pid_.load() > 0) kill(-static_cast<pid_t>(pid_.load()), SIGTERM), kill(static_cast<pid_t>(pid_.load()), SIGTERM);
#endif
}

std::vector<std::string> Job::lines() {
    std::lock_guard lock(m_);
    return lines_;
}

std::string Job::last_line() {
    std::lock_guard lock(m_);
    return lines_.empty() ? std::string() : lines_.back();
}

namespace {
// how far a copy is, said every 64 MB
void say_progress(Job &job, unsigned long long done, unsigned long long total) {
    const unsigned long long mb = done >> 20;
    job.say(total ? "Copie : " + std::to_string(mb) + " Mo sur " + std::to_string(total >> 20) + " Mo (" + std::to_string(done * 100 / total) + " %)"
                  : "Copie : " + std::to_string(mb) + " Mo");
}
}  // namespace

std::vector<Drive> disc_drives() {
    std::vector<Drive> drives;
#ifdef _WIN32
    const DWORD mask = GetLogicalDrives();
    for (int i = 0; i < 26; ++i) {
        if (!(mask >> i & 1)) continue;
        const std::wstring root = std::wstring(1, static_cast<wchar_t>(L'A' + i)) + L":\\";
        if (GetDriveTypeW(root.c_str()) != DRIVE_CDROM) continue;
        wchar_t name[MAX_PATH + 1] = {};
        Drive d{std::string(1, static_cast<char>('A' + i)) + ":", ""};
        if (GetVolumeInformationW(root.c_str(), name, MAX_PATH, nullptr, nullptr, nullptr, nullptr, 0)) d.disc = fs::path(name).u8string();
        drives.push_back(d);
    }
#elif defined(__APPLE__)
    // drutil names the drive's device when it holds a disc ("Name: /dev/disk4"); diskutil the disc's name
    const std::string status = output_of("drutil status 2>/dev/null");
    for (std::size_t at = status.find("/dev/disk"); at != std::string::npos; at = status.find("/dev/disk", at + 1)) {
        std::size_t end = at + 9;
        while (end < status.size() && std::isdigit(static_cast<unsigned char>(status[end]))) ++end;
        Drive d{status.substr(at, end - at), ""};
        const std::string info = output_of("diskutil info " + shq(d.device) + " 2>/dev/null");
        if (const std::size_t v = info.find("Volume Name:"); v != std::string::npos) {
            std::size_t b = info.find_first_not_of(' ', v + 12), e = info.find('\n', b);
            if (b != std::string::npos) d.disc = info.substr(b, e == std::string::npos ? std::string::npos : e - b);
        }
        drives.push_back(d);
    }
#else
    std::error_code ec;
    for (const auto &entry : fs::directory_iterator("/sys/block", ec)) {
        const std::string name = entry.path().filename().string();
        if (name.rfind("sr", 0) != 0) continue;
        Drive d{"/dev/" + name, ""};
        // the disc's name: the volume of an ISO 9660 disc, at byte 32808 (sector 16, its label at 40)
        if (const int fd = open(d.device.c_str(), O_RDONLY | O_NONBLOCK); fd >= 0) {
            char label[33] = {};
            if (pread(fd, label, 32, 16 * 2048 + 40) == 32) {
                std::string l(label);
                while (!l.empty() && l.back() == ' ') l.pop_back();
                d.disc = l;
            }
            close(fd);
        }
        drives.push_back(d);
    }
#endif
    return drives;
}

int copy_disc(const Drive &drive, const fs::path &out, Job &job) {
    std::error_code ec;
    fs::create_directories(out.parent_path(), ec);
    const fs::path part = out.u8string() + ".partiel";
#ifdef __APPLE__
    // the system's disc imager reads the drive without administrator rights (as the Disk Utility does); a .cdr is the raw sectors,
    // as an .iso
    const fs::path cdr = part.u8string() + ".cdr";
    fs::remove(cdr, ec);
    const std::string device = drive.device.substr(5);  // disk4
    FILE *p = popen(("hdiutil create -puppetstrings -srcdevice " + shq(device) + " -format UDTO -o " + shq(part.u8string()) + " 2>&1").c_str(), "r");
    if (!p) return 126;
    char buffer[512];
    int last = -1;
    while (std::fgets(buffer, sizeof buffer, p)) {
        const std::string line = buffer;
        if (line.rfind("PERCENT:", 0) == 0) {
            const int percent = static_cast<int>(std::atof(line.c_str() + 8));
            if (percent >= 0 && percent / 5 != last / 5) last = percent, job.say("Copie : " + std::to_string(percent) + " %");
        } else if (line.find("rror") != std::string::npos || line.find("échec") != std::string::npos)
            job.say(line.substr(0, line.find_last_not_of("\r\n") + 1));
        if (job.stopping()) break;
    }
    const int status = pclose(p);
    if (job.stopping() || status != 0 || !fs::exists(cdr)) {
        fs::remove(cdr, ec);
        return job.stopping() ? 130 : 1;
    }
    fs::rename(cdr, out, ec);
    return ec ? 1 : 0;
#else
#ifdef _WIN32
    const HANDLE h = CreateFileW((L"\\\\.\\" + fs::u8path(drive.device).wstring()).c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING,
                                 FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
    if (h == INVALID_HANDLE_VALUE) {
        job.say("Le lecteur " + drive.device + " ne s'ouvre pas (pas de disque ?).");
        return 1;
    }
    GET_LENGTH_INFORMATION length{};
    DWORD got = 0;
    const unsigned long long total = DeviceIoControl(h, IOCTL_DISK_GET_LENGTH_INFO, nullptr, 0, &length, sizeof length, &got, nullptr) ? length.Length.QuadPart : 0;
    const auto read_some = [&](char *to, unsigned want) -> long long {
        DWORD n = 0;
        return ReadFile(h, to, want, &n, nullptr) ? static_cast<long long>(n) : -1;
    };
#else
    const int fd = open(drive.device.c_str(), O_RDONLY);
    if (fd < 0) {
        job.say("Le lecteur " + drive.device + " ne s'ouvre pas (pas de disque, ou pas le droit de le lire : groupe cdrom).");
        return 1;
    }
    const off_t end = lseek(fd, 0, SEEK_END);
    lseek(fd, 0, SEEK_SET);
    const unsigned long long total = end > 0 ? static_cast<unsigned long long>(end) : 0;
    const auto read_some = [&](char *to, unsigned want) -> long long { return static_cast<long long>(read(fd, to, want)); };
#endif
    std::vector<char> block(1 << 20);  // (a whole number of 2048-byte sectors)
    unsigned long long done = 0;
    int result = 0;
    {
        std::ofstream file(part, std::ios::binary | std::ios::trunc);
        if (!file) result = 1, job.say("Impossible d'écrire " + part.u8string());
        while (!result) {
            if (job.stopping()) {
                result = 130;
                break;
            }
            const long long n = read_some(block.data(), static_cast<unsigned>(block.size()));
            if (n < 0) {
                job.say("Erreur de lecture du disque après " + std::to_string(done >> 20) + " Mo (rayé ou sale ?).");
                result = 1;
                break;
            }
            if (n == 0) break;
            file.write(block.data(), n);
            if ((done >> 26) != ((done + n) >> 26)) say_progress(job, done + n, total);
            done += static_cast<unsigned long long>(n);
        }
        if (!file) result = result ? result : 1;
    }
#ifdef _WIN32
    CloseHandle(h);
#else
    close(fd);
#endif
    if (result || done == 0) {
        fs::remove(part, ec);
        return result ? result : 1;
    }
    fs::rename(part, out, ec);
    return ec ? 1 : 0;
#endif
}

bool start(const std::vector<std::string> &args, const fs::path &folder, const std::map<std::string, std::string> &vars, const fs::path &log) {
#ifdef _WIN32
    std::wstring cmd;
    for (const std::string &a : args) cmd += L"\"" + fs::u8path(a).wstring() + L"\" ";
    std::wstring block;
    for (wchar_t *e = GetEnvironmentStringsW(); e && *e; e += wcslen(e) + 1) block += std::wstring(e) + L'\0';
    for (const auto &[k, v] : vars) block += fs::u8path(k).wstring() + L"=" + fs::u8path(v).wstring() + L'\0';
    block.push_back(L'\0');
    SECURITY_ATTRIBUTES sa{sizeof sa, nullptr, TRUE};
    HANDLE out = CreateFileW(log.wstring().c_str(), GENERIC_WRITE, FILE_SHARE_READ, &sa, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    STARTUPINFOW si{};
    si.cb = sizeof si;
    si.dwFlags = STARTF_USESTDHANDLES;
    si.hStdOutput = si.hStdError = out;
    PROCESS_INFORMATION pi{};
    const BOOL ok = CreateProcessW(nullptr, cmd.data(), nullptr, nullptr, TRUE, CREATE_UNICODE_ENVIRONMENT | CREATE_NO_WINDOW, block.data(),
                                   folder.wstring().c_str(), &si, &pi);
    if (out != INVALID_HANDLE_VALUE) CloseHandle(out);
    if (!ok) return false;
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return true;
#else
    const pid_t pid = fork();
    if (pid < 0) return false;
    if (pid == 0) {
        setsid();
        if (chdir(folder.c_str()) != 0) _exit(127);
        const int fd = open(log.c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0644);
        if (fd >= 0) dup2(fd, 1), dup2(fd, 2), close(fd);
        for (const auto &[k, v] : vars) setenv(k.c_str(), v.c_str(), 1);
        std::vector<char *> argv;
        for (const std::string &a : args) argv.push_back(const_cast<char *>(a.c_str()));
        argv.push_back(nullptr);
        execv(argv[0], argv.data());
        _exit(127);
    }
    return true;
#endif
}

}  // namespace platform
