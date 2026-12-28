// Retour vers le Passe : which game a disc image holds, from its SYSTEM.CNF (ISO 9660, 2048-byte sectors).
#pragma once

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <string>
#include <vector>

namespace disc {

struct Info {
    bool readable = false;
    std::string serial;  // "SLES-55172"
    std::string boot;    // "SLES_551.72"
};

inline bool read_sectors(std::FILE *f, std::uint32_t sector, std::uint32_t count, std::vector<std::uint8_t> &out) {
    out.resize(static_cast<std::size_t>(count) * 2048);
#ifdef _WIN32
    if (_fseeki64(f, static_cast<long long>(sector) * 2048, SEEK_SET) != 0) return false;
#else
    if (fseeko(f, static_cast<off_t>(sector) * 2048, SEEK_SET) != 0) return false;
#endif
    return std::fread(out.data(), 1, out.size(), f) == out.size();
}

inline std::uint32_t le32(const std::uint8_t *p) { return p[0] | p[1] << 8 | p[2] << 16 | static_cast<std::uint32_t>(p[3]) << 24; }

inline Info look(const std::filesystem::path &image) {
    Info info;
#ifdef _WIN32
    std::FILE *f = _wfopen(image.wstring().c_str(), L"rb");
#else
    std::FILE *f = std::fopen(image.c_str(), "rb");
#endif
    if (!f) return info;
    std::vector<std::uint8_t> s;
    if (read_sectors(f, 16, 1, s) && s[0] == 1 && std::memcmp(&s[1], "CD001", 5) == 0) {
        const std::uint8_t *root = &s[156];
        const std::uint32_t at = le32(root + 2), size = le32(root + 10);
        std::vector<std::uint8_t> dir;
        if (read_sectors(f, at, (size + 2047) / 2048, dir)) {
            for (std::size_t i = 0; i < dir.size();) {
                const std::uint8_t len = dir[i];
                if (!len) {
                    i = (i / 2048 + 1) * 2048;
                    continue;
                }
                const std::string name(reinterpret_cast<const char *>(&dir[i + 33]), dir[i + 32]);
                if (name.rfind("SYSTEM.CNF", 0) == 0) {
                    std::vector<std::uint8_t> cnf;
                    if (read_sectors(f, le32(&dir[i + 2]), 1, cnf)) {
                        const std::string text(cnf.begin(), cnf.begin() + std::min<std::uint32_t>(le32(&dir[i + 10]), 2048));
                        const std::size_t b = text.find("cdrom0:\\");
                        if (b != std::string::npos) {
                            std::size_t e = text.find_first_of(";\r\n", b);
                            info.boot = text.substr(b + 8, e - b - 8);
                            std::string serial = info.boot;
                            serial.erase(std::remove(serial.begin(), serial.end(), '.'), serial.end());
                            std::replace(serial.begin(), serial.end(), '_', '-');
                            info.serial = serial;
                            info.readable = true;
                        }
                    }
                    break;
                }
                i += len;
            }
        }
    }
    std::fclose(f);
    return info;
}

}  // namespace disc
