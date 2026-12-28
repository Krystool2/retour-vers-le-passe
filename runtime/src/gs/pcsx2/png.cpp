// Part of ps2-native-recomp, GPL-3.0-or-later.
// PNG for the replacement textures of PCSX2's graphics part, without libpng: 8 and 16 bit pictures that are not interlaced are read,
// RGBA is written (not compressed: a texture pack is opened by other programs, which pack it again).
#include "ps2/inflate.hpp"

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

namespace {

std::uint32_t be32(const std::uint8_t* p) { return std::uint32_t{p[0]} << 24 | std::uint32_t{p[1]} << 16 | std::uint32_t{p[2]} << 8 | p[3]; }

std::uint32_t crc(const std::uint8_t* p, std::size_t n, std::uint32_t c = 0xFFFFFFFFu)
{
	static const std::array<std::uint32_t, 256> table = [] {
		std::array<std::uint32_t, 256> t{};
		for (std::uint32_t i = 0; i < 256; ++i)
		{
			std::uint32_t v = i;
			for (int k = 0; k < 8; ++k)
				v = (v & 1) ? 0xEDB88320u ^ (v >> 1) : v >> 1;
			t[i] = v;
		}
		return t;
	}();
	for (std::size_t i = 0; i < n; ++i)
		c = table[(c ^ p[i]) & 255] ^ (c >> 8);
	return c;
}

} // namespace

bool ps2_png_read(const char* path, std::uint32_t& width, std::uint32_t& height, std::vector<std::uint8_t>& rgba, bool& has_alpha)
{
	std::FILE* f = std::fopen(path, "rb");
	if (!f)
		return false;
	std::vector<std::uint8_t> file;
	std::uint8_t part[65536];
	for (std::size_t n; (n = std::fread(part, 1, sizeof part, f)) > 0;)
		file.insert(file.end(), part, part + n);
	std::fclose(f);
	static constexpr std::uint8_t kSign[8] = {137, 80, 78, 71, 13, 10, 26, 10};
	if (file.size() < 45 || std::memcmp(file.data(), kSign, 8))
		return false;
	std::vector<std::uint8_t> packed, palette, clear;
	int depth = 0, type = -1;
	for (std::size_t at = 8; at + 12 <= file.size();)
	{
		const std::uint32_t n = be32(&file[at]);
		if (n > file.size() - at - 12)
			return false;
		const std::uint8_t *name = &file[at + 4], *data = &file[at + 8];
		if (!std::memcmp(name, "IHDR", 4))
		{
			if (n < 13)
				return false;
			width = be32(data);
			height = be32(data + 4);
			depth = data[8];
			type = data[9];
			if (data[12] || !width || !height || width > 16384 || height > 16384)
				return false;
		}
		else if (!std::memcmp(name, "PLTE", 4))
			palette.assign(data, data + n);
		else if (!std::memcmp(name, "tRNS", 4))
			clear.assign(data, data + n);
		else if (!std::memcmp(name, "IDAT", 4))
			packed.insert(packed.end(), data, data + n);
		else if (!std::memcmp(name, "IEND", 4))
			break;
		at += 12 + std::size_t{n};
	}
	const int channels = type == 0 ? 1 : type == 2 ? 3 : type == 3 ? 1 : type == 4 ? 2 : type == 6 ? 4 : 0;
	if (!channels || (depth != 8 && !(depth == 16 && type != 3)) || packed.size() < 6)
		return false;
	const std::size_t bpp = channels * (depth / 8), row = bpp * width;
	std::vector<std::uint8_t> raw((row + 1) * height);
	std::size_t made = 0;
	const char* error = nullptr;
	if (!ps2::inflate_raw(packed.data() + 2, packed.size() - 2, raw.data(), raw.size(), &made, &error) || made != raw.size())
		return false;
	for (std::uint32_t y = 0; y < height; ++y)
	{
		std::uint8_t *line = &raw[(row + 1) * y], *p = line + 1;
		const std::uint8_t* up = y ? p - (row + 1) : nullptr;
		if (line[0] > 4)
			return false;
		for (std::size_t x = 0; x < row; ++x)
		{
			const int a = x >= bpp ? p[x - bpp] : 0, b = up ? up[x] : 0, c = up && x >= bpp ? up[x - bpp] : 0;
			int add = 0;
			switch (line[0])
			{
				case 1: add = a; break;
				case 2: add = b; break;
				case 3: add = (a + b) / 2; break;
				case 4:
				{
					const int e = a + b - c, pa = std::abs(e - a), pb = std::abs(e - b), pc = std::abs(e - c);
					add = pa <= pb && pa <= pc ? a : pb <= pc ? b : c;
					break;
				}
			}
			p[x] = static_cast<std::uint8_t>(p[x] + add);
		}
	}
	has_alpha = type == 4 || type == 6 || (type == 3 && !clear.empty());
	rgba.resize(std::size_t{4} * width * height);
	const int step = depth / 8;
	for (std::uint32_t y = 0; y < height; ++y)
	{
		const std::uint8_t* p = &raw[(row + 1) * y + 1];
		std::uint8_t* o = &rgba[std::size_t{4} * width * y];
		for (std::uint32_t x = 0; x < width; ++x, p += bpp, o += 4)
		{
			o[3] = 255;
			if (type == 3)
			{
				const std::size_t i = p[0];
				if (i * 3 + 2 >= palette.size())
					return false;
				std::memcpy(o, &palette[i * 3], 3);
				if (i < clear.size())
					o[3] = clear[i];
			}
			else if (channels <= 2)
			{
				o[0] = o[1] = o[2] = p[0];
				if (channels == 2)
					o[3] = p[step];
			}
			else
			{
				o[0] = p[0];
				o[1] = p[step];
				o[2] = p[2 * step];
				if (channels == 4)
					o[3] = p[3 * step];
			}
		}
	}
	return true;
}

bool ps2_png_write(const char* path, std::uint32_t width, std::uint32_t height, const std::uint8_t* rgba, std::uint32_t pitch)
{
	std::vector<std::uint8_t> raw;
	raw.reserve((std::size_t{4} * width + 1) * height);
	for (std::uint32_t y = 0; y < height; ++y)
	{
		raw.push_back(0);
		raw.insert(raw.end(), rgba + std::size_t{pitch} * y, rgba + std::size_t{pitch} * y + std::size_t{4} * width);
	}
	std::vector<std::uint8_t> z = {0x78, 0x01};
	std::uint32_t s1 = 1, s2 = 0;
	for (std::uint8_t b : raw)
	{
		s1 = (s1 + b) % 65521;
		s2 = (s2 + s1) % 65521;
	}
	for (std::size_t at = 0; at < raw.size();)
	{
		const std::size_t n = std::min<std::size_t>(65535, raw.size() - at);
		z.push_back(at + n == raw.size());
		for (const std::size_t v : {n, n ^ 0xFFFF})
		{
			z.push_back(static_cast<std::uint8_t>(v));
			z.push_back(static_cast<std::uint8_t>(v >> 8));
		}
		z.insert(z.end(), raw.begin() + at, raw.begin() + at + n);
		at += n;
	}
	for (int shift = 24; shift >= 0; shift -= 8)
		z.push_back(static_cast<std::uint8_t>((s2 << 16 | s1) >> shift));
	std::FILE* f = std::fopen(path, "wb");
	if (!f)
		return false;
	const auto put32 = [](std::uint8_t* p, std::uint32_t v) {
		for (int i = 0; i < 4; ++i)
			p[i] = static_cast<std::uint8_t>(v >> (24 - 8 * i));
	};
	const auto chunk = [&](const char* name, const std::uint8_t* data, std::size_t n) {
		std::uint8_t head[8], tail[4];
		put32(head, static_cast<std::uint32_t>(n));
		std::memcpy(head + 4, name, 4);
		put32(tail, ~crc(data, n, crc(head + 4, 4)));
		std::fwrite(head, 1, 8, f);
		if (n)
			std::fwrite(data, 1, n, f);
		std::fwrite(tail, 1, 4, f);
	};
	static constexpr std::uint8_t kSign[8] = {137, 80, 78, 71, 13, 10, 26, 10};
	std::fwrite(kSign, 1, 8, f);
	std::uint8_t header[13] = {};
	put32(header, width);
	put32(header + 4, height);
	header[8] = 8;
	header[9] = 6;
	chunk("IHDR", header, 13);
	chunk("IDAT", z.data(), z.size());
	chunk("IEND", nullptr, 0);
	return std::fclose(f) == 0;
}
