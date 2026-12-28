// SPDX-FileCopyrightText: 2002-2026 PCSX2 Dev Team
// SPDX-License-Identifier: GPL-3.0+

#pragma once
#include <array>

#include "GS/Renderers/HW/GSTextureCache.h"

#include <utility>

namespace GSTextureReplacements
{
	struct ReplacementTexture
	{
		u32 width;
		u32 height;
		GSTexture::Format format;
		std::pair<u8, u8> alpha_minmax;
		bool no_alpha = false;  // ps2-native-recomp: the file had no transparency (filled with 0x80, opaque on the PlayStation 2)

		u32 pitch;
		std::vector<u8> data;

		struct MipData
		{
			u32 width;
			u32 height;
			u32 pitch;
			std::vector<u8> data;
		};
		std::vector<MipData> mips;
	};

	void Initialize();
	void GameChanged();
	void ReloadReplacementMap();
	void UpdateConfig(Pcsx2Config::GSOptions& old_config);
	void Shutdown();

	u32 CalcMipmapLevelsForReplacement(u32 width, u32 height);

	bool HasAnyReplacementTextures();
	bool HasBackdrops();
	const std::vector<u8>* LookupBackdrop(const u8* rgb, std::size_t size, u32& width, u32& height);
	bool HasReplacementTextureWithOtherPalette(const GSTextureCache::HashCacheKey& hash);
	GSTexture* LookupReplacementTexture(const GSTextureCache::HashCacheKey& hash, bool mipmap, bool* pending, std::pair<u8, u8>* alpha_minmax);
	// Code Lyoko (Retour vers le Passe): the game's font page, its PS2 button icons drawn again as the player's controller labels them
	// (PS2_PAD_ICONS: xbox, nintendo, clavier). nullptr: not that page, or PlayStation icons wanted.
	// 0 the game's own icons; 1 keyboard (keys "ESP|E|CG|CD" for cross, circle, square, triangle), 2 Xbox, 4 Nintendo. A change
	// drops the drawn page; the caller empties the texture cache so that the game's next use draws it again.
	// `pictures`: the four buttons' pictures (cross, circle, square, triangle), `picture_size` square, RGBA straight alpha; empty: letters
	// Code Lyoko: the game draws its lock marker (red) from the Wii pointer page; the window shows the Wii's red pointer then
inline thread_local u64 s_last_hash_tex0 = 0;
// true: the draw is the game's red marker on its target, which the mouse pointer replaces (not drawn)
bool NoteLyokoDraw(u64 tex0_hash, float u0, float v0, float u1, float v1, float x0 = 0, float y0 = 0, float x1 = 0, float y1 = 0);
void SetLyokoHideMarker(bool hide);
// 16:9 out of the levels (GSState::FlushPrim): the game's textured pictures keep their shape, its backdrops (and its fades) are widened.
// The place says how (0 none, 1 the school's or the factory's views, 2 a talk, 3 the supercomputer's map; 4 the map in 4:3, nothing narrowed); a talk's box drawn moments
// ago makes it a talk wherever it is
void SetLyokoSqueezePlace(int how);
// the Holomap with the mouse: the game's title at the top (the territory picked) not drawn, the name under the pointer shows instead
void SetLyokoHideTitle(bool on);
// how many draws the game has made: a picture that stays with no draw is frozen
void NoteLyokoDraw();
long long LyokoDraws();
bool LyokoHideTitle();
// the supercomputer's map: the middles of the territories' spheres drawn in the last moments (0..1 across the picture)
void LyokoSpheres(std::vector<std::pair<float, float>>& out);
// the same, with their width and height (the holomap's sheet: its level icons)
void LyokoBoxes(std::vector<std::array<float, 4>>& out);
int LyokoSqueeze();
bool LyokoLocked(); // the marker was drawn within the last moments
void LyokoLockBox(float box[4]); // where it was drawn last (x0, y0, x1, y1, 0..1 across the game's picture)
// Code Lyoko: the menu's letter page (the game's own, read from the chip's memory the first time the game draws it), RGBA 0..255 alpha
void CaptureLyokoPage(const GSTextureCache::HashCacheKey& hash, const GIFRegTEX0& TEX0, const GIFRegTEXA& TEXA, GSLocalMemory& mem);
bool LyokoMenuLetters(std::vector<u32>& rgba, int& size);
bool LyokoThinLetters(std::vector<u32>& rgba, int& size);
bool LyokoBarLetters(std::vector<u32>& rgba, int& size);
bool SetPadIcons(int style, const std::string& keys, const std::vector<std::vector<u32>>& pictures = {}, int picture_size = 0);
	GSTexture* LookupPadIcons(const GSTextureCache::HashCacheKey& hash, const GIFRegTEX0& TEX0, const GIFRegTEXA& TEXA,
		GSTextureCache::SourceRegion region, GSLocalMemory& mem, bool mipmap, std::pair<u8, u8>* alpha_minmax);
	GSTexture* CreateReplacementTexture(const ReplacementTexture& rtex, bool mipmap);
	void ProcessAsyncLoadedTextures();

	void DumpTexture(const GSTextureCache::HashCacheKey& hash, const GIFRegTEX0& TEX0, const GIFRegTEXA& TEXA,
		GSTextureCache::SourceRegion region, GSLocalMemory& mem, u32 level);
	void ClearDumpedTextureList();

	/// Get the number of textures that have been dumped.
	u32 GetDumpedTextureCount();

	/// Get the number of replacement textures that have been loaded/cached.
	u32 GetLoadedTextureCount();

	/// Loader will take a filename and interpret the format (e.g. DDS, PNG, etc).
	using ReplacementTextureLoader = bool (*)(const std::string& filename, GSTextureReplacements::ReplacementTexture* tex, bool only_base_image);
	ReplacementTextureLoader GetLoader(const std::string_view filename);

	/// Saves an image buffer to a PNG file (for dumping).
	bool SavePNGImage(const std::string& filename, u32 width, u32 height, const u8* buffer, u32 pitch);
} // namespace GSTextureReplacements
