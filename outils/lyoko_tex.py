"""Decodes Code Lyoko (PS2) textures and computes the names the renderer expects."""
import struct

import numpy as np

_BLOCK = 0  # les blocs 8 bits (16 x 16) et 32 bits (8 x 8) sont ranges dans le meme ordre: on hache ligne par ligne

C32 = np.array([[0, 1, 4, 5, 8, 9, 12, 13], [2, 3, 6, 7, 10, 11, 14, 15]])
C32 = np.vstack([C32 + 16 * i for i in range(4)])
_c8 = [[0, 4, 16, 20, 32, 36, 48, 52, 2, 6, 18, 22, 34, 38, 50, 54], [8, 12, 24, 28, 40, 44, 56, 60, 10, 14, 26, 30, 42, 46, 58, 62],
       [33, 37, 49, 53, 1, 5, 17, 21, 35, 39, 51, 55, 3, 7, 19, 23], [41, 45, 57, 61, 9, 13, 25, 29, 43, 47, 59, 63, 11, 15, 27, 31],
       [96, 100, 112, 116, 64, 68, 80, 84, 98, 102, 114, 118, 66, 70, 82, 86], [104, 108, 120, 124, 72, 76, 88, 92, 106, 110, 122, 126, 74, 78, 90, 94],
       [65, 69, 81, 85, 97, 101, 113, 117, 67, 71, 83, 87, 99, 103, 115, 119], [73, 77, 89, 93, 105, 109, 121, 125, 75, 79, 91, 95, 107, 111, 123, 127]]
C8 = np.array(_c8 + [[v + 128 for v in r] for r in _c8])

CLUT = np.arange(256)
CLUT = (CLUT & ~0x18) | ((CLUT & 8) << 1) | ((CLUT & 16) >> 1)


def blocks32(pixels):
    """32-bit pixels (h, w) -> GS memory, block by block (n, 64)."""
    h, w = pixels.shape
    b = pixels.reshape(h // 8, 8, w // 8, 8).transpose(0, 2, 1, 3).reshape(-1, 64)
    out = np.empty_like(b)
    out[:, C32.ravel()] = b
    return out


def indices8(blocks, w, h):
    """Memory blocks -> 8-bit indices (h, w)."""
    b = blocks.view(np.uint8).reshape(-1, 256)[:, C8.ravel()].reshape(h // 16, w // 16, 16, 16)
    return b.transpose(0, 2, 1, 3).reshape(h, w)


def palette(raw):
    return np.frombuffer(raw, '<u4', 256)[CLUT]


def rgba(colors):
    """Game colours -> 8-bit RGBA, alpha 128 = opaque."""
    c = np.ascontiguousarray(colors).view(np.uint8).reshape(colors.shape + (4,)).copy()
    c[..., 3] = np.minimum(c[..., 3].astype(np.uint16) * 2, 255).astype(np.uint8)
    return c


def lzss(src, size):
    """Game file compression (LZSS, 4096-byte window)."""
    out, i, n = bytearray(b"\0" * 4096), 0, len(src)
    base = 4096 - 0xFEE  # position de fenetre p <-> out[...]: la sortie commence a 0xFEE
    while i < n:
        flags = src[i]
        i += 1
        for bit in range(8):
            if i >= n:
                break
            if flags >> bit & 1:
                out.append(src[i])
                i += 1
                continue
            if i + 1 >= n:
                i = n
                break
            lo, hi = src[i], src[i + 1]
            i += 2
            pos, length = lo | (hi & 0xF0) << 4, (hi & 15) + 3
            here = len(out)
            back = (here - base - pos) & 4095 or 4096
            start = here - back
            if back >= length:
                out += out[start:start + length]
            else:
                for k in range(length):
                    out.append(out[start + k])
    return bytes(out[4096:4096 + size])


def unpack(raw):
    """Disc file -> contents (8-byte header: packed size or 0, real size)."""
    packed, size = struct.unpack_from("<2I", raw)
    return lzss(raw[8:8 + packed], size) if packed else raw[8:8 + size]


def table(tin):
    """A level's texture index: (flags, size, width, offset)."""
    count = struct.unpack_from("<I", tin, 12)[0]
    return [struct.unpack_from("<4I", tin, len(tin) - 16 * (count - k)) for k in range(count)]
