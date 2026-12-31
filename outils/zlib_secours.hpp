// What the tools take from zlib (compress2, compressBound, crc32), for a system that has no zlib (Windows with LLVM-MinGW):
// the data goes into a zlib stream without compression ("stored" blocks), which every PNG reader opens. The files are larger,
// nothing else changes. With zlib there, zlib.h is used instead.
#pragma once
#if __has_include(<zlib.h>)
#include <zlib.h>
#else
#include <cstddef>
#include <cstdint>
#include <cstring>

typedef unsigned long uLong;
typedef unsigned long uLongf;
typedef unsigned char Bytef;
enum { Z_OK = 0, Z_BUF_ERROR = -5 };

inline uLong crc32(uLong crc, const Bytef *data, unsigned len) {
    static uint32_t table[256];
    static bool ready = false;
    if (!ready) {
        for (uint32_t n = 0; n < 256; ++n) {
            uint32_t c = n;
            for (int k = 0; k < 8; ++k) c = c & 1 ? 0xEDB88320u ^ (c >> 1) : c >> 1;
            table[n] = c;
        }
        ready = true;
    }
    uint32_t c = static_cast<uint32_t>(crc) ^ 0xFFFFFFFFu;
    for (unsigned i = 0; i < len; ++i) c = table[(c ^ data[i]) & 0xFF] ^ (c >> 8);
    return c ^ 0xFFFFFFFFu;
}

inline uLong compressBound(uLong n) { return n + (n / 65535 + 1) * 5 + 6; }

inline int compress2(Bytef *out, uLongf *out_len, const Bytef *in, uLong n, int /*level*/) {
    if (*out_len < compressBound(n)) return Z_BUF_ERROR;
    Bytef *o = out;
    *o++ = 0x78, *o++ = 0x01;  // a zlib stream, no compression asked
    uint32_t a = 1, b = 0;
    uLong done = 0;
    do {
        const unsigned part = static_cast<unsigned>(n - done > 65535 ? 65535 : n - done);
        *o++ = done + part == n ? 1 : 0;  // a stored block, the last one marked
        *o++ = part & 0xFF, *o++ = part >> 8, *o++ = ~part & 0xFF, *o++ = (~part >> 8) & 0xFF;
        std::memcpy(o, in + done, part);
        for (unsigned i = 0; i < part; ++i) a = (a + in[done + i]) % 65521, b = (b + a) % 65521;
        o += part, done += part;
    } while (done < n);
    const uint32_t adler = b << 16 | a;
    *o++ = adler >> 24, *o++ = (adler >> 16) & 0xFF, *o++ = (adler >> 8) & 0xFF, *o++ = adler & 0xFF;
    *out_len = static_cast<uLongf>(o - out);
    return Z_OK;
}
#endif
