// SPDX-FileCopyrightText: 2002-2026 PCSX2 Dev Team
// SPDX-License-Identifier: GPL-3.0+

#include "common/AlignedMalloc.h"
#include <atomic>
#include <set>
#include <cstdio>
#include <cstdlib>
#include <chrono>
#include "common/Console.h"
#include "common/HashCombine.h"
#include "common/FileSystem.h"
#include "common/Path.h"
#include "common/StringUtil.h"
#include "common/ScopedGuard.h"
#include "common/TextureDecompress.h"

#include "Config.h"
#include "Host.h"
#include "IconsFontAwesome.h"
#include "GS/GSExtra.h"
#include "GS/GSLocalMemory.h"
#include "GS/GSXXH.h"
#include "GS/Renderers/HW/GSTextureReplacements.h"
#include "VMManager.h"

#include <cinttypes>
#include <cmath>
#include <condition_variable>
#include <cstring>
#include <deque>
#include <functional>
#include <mutex>
#include <unordered_map>
#include <unordered_set>
#include <tuple>
#include <thread>
#include "../../../../runtime/include/ps2/debug_flags.hpp"

// this is a #define instead of a variable to avoid warnings from non-literal format strings
#define TEXTURE_FILENAME_FORMAT_STRING "%" PRIx64 "-%08x"
#define TEXTURE_FILENAME_CLUT_FORMAT_STRING "%" PRIx64 "-%" PRIx64 "-%08x"
#define TEXTURE_FILENAME_REGION_FORMAT_STRING "%" PRIx64 "-r%ux%u-%08x"
#define TEXTURE_FILENAME_REGION_CLUT_FORMAT_STRING "%" PRIx64 "-%" PRIx64 "-r%ux%u-%08x"
#define TEXTURE_FILENAME_OLD_REGION_FORMAT_STRING "%" PRIx64 "-r%" PRIx64 "-%08x"
#define TEXTURE_FILENAME_OLD_REGION_CLUT_FORMAT_STRING "%" PRIx64 "-%" PRIx64 "-r%" PRIx64 "-%08x"
#define TEXTURE_REPLACEMENT_SUBDIRECTORY_NAME "replacements"
#define TEXTURE_DUMP_SUBDIRECTORY_NAME "dumps"

namespace
{
	struct TextureName // 32 bytes
	{
		u64 TEX0Hash;
		u64 CLUTHash;
		u32 region_width;
		u32 region_height;

		union
		{
			struct
			{
				u32 TEX0_PSM : 6;
				u32 TEX0_TW : 4;
				u32 TEX0_TH : 4;
				u32 unused0 : 1; // was TCC
				u32 TEXA_TA0 : 8;
				u32 TEXA_AEM : 1;
				u32 TEXA_TA1 : 8;
			};
			u32 bits;
		};
		u32 miplevel;

		__fi u32 Width() const { return (region_width ? region_width : (1u << TEX0_TW)); }
		__fi u32 Height() const { return (region_height ? region_height : (1u << TEX0_TH)); }
		__fi bool HasPalette() const { return (GSLocalMemory::m_psm[TEX0_PSM].pal > 0); }
		__fi bool HasRegion() const { return (region_width != 0 || region_height != 0); }

		__fi bool operator==(const TextureName& rhs) const { return BitEqual(*this, rhs); }
		__fi bool operator!=(const TextureName& rhs) const { return !BitEqual(*this, rhs); }
		__fi bool operator<(const TextureName& rhs) const { return (std::memcmp(this, &rhs, sizeof(*this)) < 0); }

		__fi void RemoveUnusedBits()
		{
			// Remove bits which were previously present, but no longer used.
			unused0 = 0;
		}
	};
	static_assert(sizeof(TextureName) == 32, "ReplacementTextureName is expected size");
} // namespace

namespace std
{
	template <>
	struct hash<TextureName>
	{
		std::size_t operator()(const TextureName& val) const
		{
			std::size_t h = 0;
			HashCombine(h, val.TEX0Hash, val.CLUTHash,
				static_cast<u64>(val.region_width) | (static_cast<u64>(val.region_height) << 32),
				static_cast<u64>(val.bits) | (static_cast<u64>(val.miplevel) << 32));
			return h;
		}
	};
} // namespace std

namespace GSTextureReplacements
{
	static TextureName CreateTextureName(const GSTextureCache::HashCacheKey& hash, u32 miplevel);
	static GSTextureCache::HashCacheKey HashCacheKeyFromTextureName(const TextureName& tn);
	static std::optional<TextureName> ParseReplacementName(const std::string& filename);
	static std::string GetGameTextureDirectory();
	static std::string GetDumpFilename(const TextureName& name, u32 level);
	template <GSTexture::Format format>
	std::pair<u8, u8> GetBCAlphaMinMax(ReplacementTexture& rtex);
	static void SetReplacementTextureAlphaMinMax(ReplacementTexture& rtex);
	static std::optional<ReplacementTexture> LoadReplacementTexture(const TextureName& name, const std::string& filename, bool only_base_image);
	static void QueueAsyncReplacementTextureLoad(const TextureName& name, const std::string& filename, bool mipmap, bool cache_only);
	static void PrecacheReplacementTextures();
	static void ClearReplacementTextures();

	static void StartWorkerThread();
	static void StopWorkerThread();
	static void QueueWorkerThreadItem(std::function<void()> fn, bool high_priority);
	static void WorkerThreadEntryPoint();
	static void SyncWorkerThread();
	static void CancelPendingLoadsAndDumps();

	static std::string s_current_serial;

	/// Textures that have been dumped, to save stat() calls.
	static std::unordered_set<TextureName> s_dumped_textures;
	static std::mutex s_dumped_textures_mutex;

	/// Lookup map of texture names to replacements, if they exist.
	static std::unordered_map<TextureName, std::string> s_replacement_texture_filenames;

	// ps2-native-recomp: the highest transparency of each replaced picture as the game has it (0x80 opaque; above, the game's
	// backgrounds that are drawn brighter), read from the game's own picture the first time it is drawn: the files only keep 0-255
	static std::unordered_map<TextureName, u8> s_alpha_top;
	// and the game's own picture (its transparency doubled, as in the files), to mend what an enlarging program got wrong
	struct GamePicture
	{
		u32 width, height;
		std::vector<u8> rgba;
	};
	static std::unordered_map<TextureName, GamePicture> s_game_pictures;
	static std::mutex s_alpha_top_mutex;

	// ps2-native-recomp: the still 512 x 384 pictures, by the hash of their colours; the last one read
	static std::unordered_map<u64, std::string> s_backdrops;
	static std::vector<u8> s_backdrop;
	static u64 s_backdrop_hash = 0;
	static u32 s_backdrop_width = 0, s_backdrop_height = 0;

	/// Lookup map of texture names without CLUT hash, to know when we need to disable paltex.
	static std::unordered_set<TextureName> s_replacement_textures_without_clut_hash;

	/// Lookup map of texture names to replacement data which has been cached.
	static std::unordered_map<TextureName, ReplacementTexture> s_replacement_texture_cache;
	static std::mutex s_replacement_texture_cache_mutex;

	/// List of textures that are pending asynchronous load. Second element is whether we're only precaching.
	static std::unordered_map<TextureName, bool> s_pending_async_load_textures;

	/// List of textures that we have asynchronously loaded and can now be injected back into the TC.
	/// Second element is whether the texture should be created with mipmaps.
	static std::vector<std::pair<TextureName, bool>> s_async_loaded_textures;

	/// Loader/dumper thread.
	static std::thread s_worker_thread;
	static std::mutex s_worker_thread_mutex;
	static std::condition_variable s_worker_thread_cv;
	static std::deque<std::pair<std::function<void()>, bool>> s_worker_thread_queue;
	static bool s_worker_thread_running = false;
}; // namespace GSTextureReplacements

TextureName GSTextureReplacements::CreateTextureName(const GSTextureCache::HashCacheKey& hash, u32 miplevel)
{
	TextureName name;
	name.bits = 0;
	name.TEX0_PSM = hash.TEX0.PSM;
	name.TEX0_TW = hash.TEX0.TW;
	name.TEX0_TH = hash.TEX0.TH;
	name.TEXA_TA0 = hash.TEXA.TA0;
	name.TEXA_AEM = hash.TEXA.AEM;
	name.TEXA_TA1 = hash.TEXA.TA1;
	name.TEX0Hash = hash.TEX0Hash;
	name.CLUTHash = name.HasPalette() ? hash.CLUTHash : 0;
	name.miplevel = miplevel;
	name.region_width = hash.region_width;
	name.region_height = hash.region_height;
	return name;
}

GSTextureCache::HashCacheKey GSTextureReplacements::HashCacheKeyFromTextureName(const TextureName& tn)
{
	const GSLocalMemory::psm_t& psm_s = GSLocalMemory::m_psm[tn.TEX0_PSM];
	GSTextureCache::HashCacheKey key = {};
	key.TEX0.PSM = tn.TEX0_PSM;
	key.TEX0.TW = tn.TEX0_TW;
	key.TEX0.TH = tn.TEX0_TH;
	if (psm_s.pal == 0 && psm_s.fmt > 0)
	{
		key.TEXA.TA0 = tn.TEXA_TA0;
		key.TEXA.AEM = tn.TEXA_AEM;
		key.TEXA.TA1 = tn.TEXA_TA1;
	}
	key.TEX0Hash = tn.TEX0Hash;
	key.CLUTHash = tn.HasPalette() ? tn.CLUTHash : 0;
	key.region_width = tn.region_width;
	key.region_height = tn.region_height;
	return key;
}

std::optional<TextureName> GSTextureReplacements::ParseReplacementName(const std::string& filename)
{
	TextureName ret;
	ret.miplevel = 0;

	GSTextureCache::SourceRegion full_region;

	char extension_dot;
	if (std::sscanf(filename.c_str(), TEXTURE_FILENAME_REGION_CLUT_FORMAT_STRING "%c", &ret.TEX0Hash, &ret.CLUTHash,
			&ret.region_width, &ret.region_height, &ret.bits, &extension_dot) == 6 &&
		extension_dot == '.')
	{
		ret.RemoveUnusedBits();
		return ret;
	}

	if (std::sscanf(filename.c_str(), TEXTURE_FILENAME_REGION_FORMAT_STRING "%c", &ret.TEX0Hash,
			&ret.region_width, &ret.region_height, &ret.bits, &extension_dot) == 5 &&
		extension_dot == '.')
	{
		ret.RemoveUnusedBits();
		ret.CLUTHash = 0;
		return ret;
	}

	// Allow loading of dumped textures from older versions that included the full region bits.
	if (std::sscanf(filename.c_str(), TEXTURE_FILENAME_OLD_REGION_CLUT_FORMAT_STRING "%c", &ret.TEX0Hash, &ret.CLUTHash,
			&full_region.bits, &ret.bits, &extension_dot) == 5 &&
		extension_dot == '.')
	{
		ret.RemoveUnusedBits();
		ret.region_width = static_cast<u32>(full_region.GetWidth());
		ret.region_height = static_cast<u32>(full_region.GetHeight());
		return ret;
	}

	if (std::sscanf(filename.c_str(), TEXTURE_FILENAME_OLD_REGION_FORMAT_STRING "%c", &ret.TEX0Hash, &full_region.bits,
			&ret.bits, &extension_dot) == 4 &&
		extension_dot == '.')
	{
		ret.RemoveUnusedBits();
		ret.CLUTHash = 0;
		ret.region_width = static_cast<u32>(full_region.GetWidth());
		ret.region_height = static_cast<u32>(full_region.GetHeight());
		return ret;
	}

	ret.region_width = 0;
	ret.region_height = 0;

	if (std::sscanf(filename.c_str(), TEXTURE_FILENAME_CLUT_FORMAT_STRING "%c", &ret.TEX0Hash, &ret.CLUTHash, &ret.bits,
			&extension_dot) == 4 &&
		extension_dot == '.')
	{
		ret.RemoveUnusedBits();
		return ret;
	}

	if (std::sscanf(filename.c_str(), TEXTURE_FILENAME_FORMAT_STRING "%c", &ret.TEX0Hash, &ret.bits, &extension_dot) ==
			3 &&
		extension_dot == '.')
	{
		ret.RemoveUnusedBits();
		ret.CLUTHash = 0;
		return ret;
	}

	return std::nullopt;
}

std::string GSTextureReplacements::GetGameTextureDirectory()
{
	return Path::Combine(EmuFolders::Textures, s_current_serial);
}

std::string GSTextureReplacements::GetDumpFilename(const TextureName& name, u32 level)
{
	std::string ret;
	if (s_current_serial.empty())
		return ret;

	const std::string game_dir(GetGameTextureDirectory());
	const std::string game_subdir(Path::Combine(game_dir, TEXTURE_DUMP_SUBDIRECTORY_NAME));

	if (!FileSystem::DirectoryExists(game_subdir.c_str()))
	{
		// create both dumps and replacements
		if (!FileSystem::CreateDirectoryPath(game_dir.c_str(), false) ||
			!FileSystem::EnsureDirectoryExists(game_subdir.c_str(), false) ||
			!FileSystem::EnsureDirectoryExists(Path::Combine(game_dir, TEXTURE_REPLACEMENT_SUBDIRECTORY_NAME).c_str(), false))
		{
			// if it fails to create, we're not going to be able to use it anyway
			return ret;
		}
	}

	std::string filename;
	if (name.HasRegion())
	{
		if (name.HasPalette())
		{
			filename = (level > 0)
				? StringUtil::StdStringFromFormat(TEXTURE_FILENAME_REGION_CLUT_FORMAT_STRING "-mip%u.png",
					name.TEX0Hash, name.CLUTHash, name.region_width, name.region_height, name.bits, level)
				: StringUtil::StdStringFromFormat(TEXTURE_FILENAME_REGION_CLUT_FORMAT_STRING ".png",
					name.TEX0Hash, name.CLUTHash, name.region_width, name.region_height, name.bits);
		}
		else
		{
			filename = (level > 0)
				? StringUtil::StdStringFromFormat(TEXTURE_FILENAME_REGION_FORMAT_STRING "-mip%u.png",
					name.TEX0Hash, name.region_width, name.region_height, name.bits, level)
				: StringUtil::StdStringFromFormat(TEXTURE_FILENAME_REGION_FORMAT_STRING ".png",
					name.TEX0Hash, name.region_width, name.region_height, name.bits);
		}
	}
	else
	{
		if (name.HasPalette())
		{
			filename = (level > 0)
				? StringUtil::StdStringFromFormat(TEXTURE_FILENAME_CLUT_FORMAT_STRING "-mip%u.png",
				                                  name.TEX0Hash, name.CLUTHash, name.bits, level)
				: StringUtil::StdStringFromFormat(TEXTURE_FILENAME_CLUT_FORMAT_STRING ".png",
				                                  name.TEX0Hash, name.CLUTHash, name.bits);
		}
		else
		{
			filename = (level > 0)
				? StringUtil::StdStringFromFormat(TEXTURE_FILENAME_FORMAT_STRING "-mip%u.png",
				                                  name.TEX0Hash, name.bits, level)
				: StringUtil::StdStringFromFormat(TEXTURE_FILENAME_FORMAT_STRING ".png",
				                                  name.TEX0Hash, name.bits);
		}
	}

	ret = Path::Combine(game_subdir, filename);

	return ret;
}

void GSTextureReplacements::Initialize()
{
	s_current_serial = VMManager::GetDiscSerial();

	if (GSConfig.DumpReplaceableTextures || GSConfig.LoadTextureReplacements)
		StartWorkerThread();

	ReloadReplacementMap();
}

void GSTextureReplacements::GameChanged()
{
	std::string new_serial = VMManager::GetDiscSerial();
	if (s_current_serial == new_serial)
		return;

	s_current_serial = std::move(new_serial);
	ReloadReplacementMap();
	ClearDumpedTextureList();
}

/// If the given file exists in the given directory, but with a different case than the original file, write its path to `*output` and return true.
static bool GetWrongCasePath(std::string* output, const char* dir, std::string_view file, FileSystem::FindResultsArray* reuseme)
{
	if (FileSystem::FindFiles(dir, "*", FILESYSTEM_FIND_FOLDERS | FILESYSTEM_FIND_HIDDEN_FILES, reuseme))
	{
		for (const FILESYSTEM_FIND_DATA& fd : *reuseme)
		{
			std::string_view name = Path::GetFileName(fd.FileName);
			if (name.size() != file.size())
				continue;
			if (0 == strncmp(name.data(), file.data(), name.size()))
				continue;
			if (0 == StringUtil::Strncasecmp(name.data(), file.data(), name.size()))
			{
				*output = fd.FileName;
				return true;
			}
		}
	}
	return false;
}

void GSTextureReplacements::ReloadReplacementMap()
{
	SyncWorkerThread();

	// clear out the caches
	{
		s_replacement_texture_filenames.clear();
		s_replacement_textures_without_clut_hash.clear();

		std::unique_lock<std::mutex> lock(s_replacement_texture_cache_mutex);
		s_replacement_texture_cache.clear();
		s_pending_async_load_textures.clear();
		s_async_loaded_textures.clear();
	}

	// can't replace bios textures.
	if (s_current_serial.empty() || !GSConfig.LoadTextureReplacements)
		return;

	const std::string texture_dir = GetGameTextureDirectory();
	const std::string replacement_dir(Path::Combine(texture_dir, TEXTURE_REPLACEMENT_SUBDIRECTORY_NAME));

	FileSystem::FindResultsArray files;

	// For some reason texture pack authors think it's a good idea to rename the replacements directory to something with the wrong case...
	std::string wrong_case_path;
	const std::string* right_case_path = nullptr;
	if (GetWrongCasePath(&wrong_case_path, EmuFolders::Textures.c_str(), s_current_serial, &files))
		right_case_path = &texture_dir;
	else if (GetWrongCasePath(&wrong_case_path, texture_dir.c_str(), TEXTURE_REPLACEMENT_SUBDIRECTORY_NAME, &files))
		right_case_path = &replacement_dir;
	if (right_case_path)
	{
		Host::AddKeyedOSDMessage("TextureReplacementDirCaseMismatch",
			fmt::format(TRANSLATE_FS("TextureReplacement", "Texture replacement directory {} will not work on case sensitive filesystems.\n"
			                                               "Rename it to {} to remove this warning."),
			            wrong_case_path, *right_case_path),
			Host::OSD_WARNING_DURATION);
	}

	if (!FileSystem::FindFiles(replacement_dir.c_str(), "*", FILESYSTEM_FIND_FILES | FILESYSTEM_FIND_HIDDEN_FILES | FILESYSTEM_FIND_RECURSIVE, &files))
		return;

	// ps2-native-recomp: noms.txt (outils/extraire.cpp) lists the names of each picture taken from the disc; a file is known by the
	// "lyoko-<16 digits>" in its name, whatever a program for enlarging has added to it. "decor-<16 digits>": a backdrop.
	std::unordered_map<u64, std::vector<std::pair<TextureName, u32>>> listed;
	s_backdrops.clear();
	s_backdrop.clear();
	if (std::FILE* list = std::fopen(Path::Combine(texture_dir, "noms.txt").c_str(), "rb"))
	{
		char line[160];
		while (std::fgets(line, sizeof line, list))
		{
			unsigned long long id, texture, colours;
			unsigned level, bits;
			if (std::sscanf(line, "%16llx %u %llx %llx %x", &id, &level, &texture, &colours, &bits) != 5)
				continue;
			TextureName n = {};
			n.TEX0Hash = texture;
			n.CLUTHash = colours;
			n.bits = bits;
			listed[id].emplace_back(n, level);
		}
		std::fclose(list);
	}
	u32 ours = 0;

	std::string filename;
	for (FILESYSTEM_FIND_DATA& fd : files)
	{
		// file format we can handle?
		filename = Path::GetFileName(fd.FileName);
		if (!GetLoader(filename))
			continue;

		if (const std::size_t at = filename.find("lyoko-"); at != std::string::npos && filename[0] != '.')
		{
			const auto it = listed.find(std::strtoull(filename.substr(at + 6, 16).c_str(), nullptr, 16));
			if (it == listed.end())
				continue;
			ours++;
			for (auto [n, level] : it->second)
			{
				s_replacement_texture_filenames.emplace(n, fd.FileName + '\n' + static_cast<char>('0' + level));
				n.CLUTHash = 0;
				s_replacement_textures_without_clut_hash.insert(n);
			}
			continue;
		}
		if (const std::size_t at = filename.find("decor-"); at != std::string::npos && filename[0] != '.')
		{
			s_backdrops.emplace(std::strtoull(filename.substr(at + 6, 16).c_str(), nullptr, 16), fd.FileName);
			continue;
		}

		// parse the name if it's valid
		std::optional<TextureName> name = ParseReplacementName(filename);
		if (!name.has_value())
			continue;

		DbgCon.WriteLn("Found %ux%u replacement '%.*s'", name->Width(), name->Height(), static_cast<int>(filename.size()), filename.data());
		s_replacement_texture_filenames.emplace(name.value(), std::move(fd.FileName));

		// zero out the CLUT hash, because we need this for checking if there's any replacements with this hash when using paltex
		name->CLUTHash = 0;
		s_replacement_textures_without_clut_hash.insert(name.value());
	}

	if (ours || !s_backdrops.empty())
		std::fprintf(stderr, "[gs] textures: %u of the game's pictures and %zu backdrops replaced\n", ours, s_backdrops.size());

	if (!s_replacement_texture_filenames.empty())
	{
		if (GSConfig.PrecacheTextureReplacements)
			PrecacheReplacementTextures();

		// log a warning when paltex is on and preloading is off, since we'll be disabling paltex
		if (GSConfig.GPUPaletteConversion && GSConfig.TexturePreloading != TexturePreloadingLevel::Full)
		{
			Console.Warning("Replacement textures were found, and GPU palette conversion is enabled without full preloading.");
			Console.Warning("Palette textures will be disabled. Please enable full preloading or disable GPU palette conversion.");
		}
	}
}

void GSTextureReplacements::UpdateConfig(Pcsx2Config::GSOptions& old_config)
{
	// get rid of worker thread if it's no longer needed
	if (s_worker_thread_running && !GSConfig.DumpReplaceableTextures && !GSConfig.LoadTextureReplacements)
		StopWorkerThread();
	if (!s_worker_thread_running && (GSConfig.DumpReplaceableTextures || GSConfig.LoadTextureReplacements))
		StartWorkerThread();

	if ((!GSConfig.DumpReplaceableTextures && old_config.DumpReplaceableTextures) ||
		(!GSConfig.LoadTextureReplacements && old_config.LoadTextureReplacements))
	{
		CancelPendingLoadsAndDumps();
	}

	if (GSConfig.LoadTextureReplacements && !old_config.LoadTextureReplacements)
		ReloadReplacementMap();
	else if (!GSConfig.LoadTextureReplacements && old_config.LoadTextureReplacements)
		ClearReplacementTextures();

	if (!GSConfig.DumpReplaceableTextures && old_config.DumpReplaceableTextures)
		ClearDumpedTextureList();

	if (GSConfig.LoadTextureReplacements && GSConfig.PrecacheTextureReplacements && !old_config.PrecacheTextureReplacements)
		PrecacheReplacementTextures();
}

void GSTextureReplacements::Shutdown()
{
	StopWorkerThread();

	std::string().swap(s_current_serial);
	ClearReplacementTextures();
	ClearDumpedTextureList();
}

u32 GSTextureReplacements::CalcMipmapLevelsForReplacement(u32 width, u32 height)
{
	return static_cast<u32>(std::log2(std::max(width, height))) + 1u;
}

bool GSTextureReplacements::HasAnyReplacementTextures()
{
	return !s_replacement_texture_filenames.empty();
}

bool GSTextureReplacements::HasReplacementTextureWithOtherPalette(const GSTextureCache::HashCacheKey& hash)
{
	const TextureName name(CreateTextureName(hash.WithRemovedCLUTHash(), 0));
	return s_replacement_textures_without_clut_hash.find(name) != s_replacement_textures_without_clut_hash.end();
}

GSTexture* GSTextureReplacements::LookupReplacementTexture(const GSTextureCache::HashCacheKey& hash, bool mipmap,
	bool* pending, std::pair<u8, u8>* alpha_minmax)
{
	const TextureName name(CreateTextureName(hash, 0));
	*pending = false;

	// replacement for this name exists?
	auto fnit = s_replacement_texture_filenames.find(name);
	if (fnit == s_replacement_texture_filenames.end())
		return nullptr;

	// try the full cache first, to avoid reloading from disk
	{
		std::unique_lock<std::mutex> lock(s_replacement_texture_cache_mutex);
		auto it = s_replacement_texture_cache.find(name);
		if (it != s_replacement_texture_cache.end())
		{
			// replacement is cached, can immediately upload to host GPU
			*alpha_minmax = it->second.alpha_minmax;
			return CreateReplacementTexture(it->second, mipmap);
		}
	}

	// load asynchronously?
	if (GSConfig.LoadTextureReplacementsAsync)
	{
		// replacement will be injected into the TC later on
		std::unique_lock<std::mutex> lock(s_replacement_texture_cache_mutex);
		QueueAsyncReplacementTextureLoad(name, fnit->second, mipmap, false);

		*pending = true;
		return nullptr;
	}
	else
	{
		// synchronous load
		std::optional<ReplacementTexture> replacement(LoadReplacementTexture(name, fnit->second, !mipmap));
		if (!replacement.has_value())
			return nullptr;

		// insert into cache
		std::unique_lock<std::mutex> lock(s_replacement_texture_cache_mutex);
		const ReplacementTexture& rtex = s_replacement_texture_cache.emplace(name, std::move(replacement.value())).first->second;

		// and upload to gpu
		*alpha_minmax = rtex.alpha_minmax;
		return CreateReplacementTexture(rtex, mipmap);
	}
}

template <GSTexture::Format format>
std::pair<u8, u8> GSTextureReplacements::GetBCAlphaMinMax(ReplacementTexture& rtex)
{
	constexpr u32 BC_BLOCK_SIZE = 4;
	constexpr u32 BC_BLOCK_BYTES = (format == GSTexture::Format::BC1) ? 8 : 16;

	const u32 blocks_wide = (rtex.width + (BC_BLOCK_SIZE - 1)) / BC_BLOCK_SIZE;
	const u32 blocks_high = (rtex.height + (BC_BLOCK_SIZE - 1)) / BC_BLOCK_SIZE;

	GSVector4i minc = GSVector4i::xffffffff();
	GSVector4i maxc = GSVector4i::zero();

	for (u32 y = 0; y < blocks_high; y++)
	{
		const u8* block_in = rtex.data.data() + y * rtex.pitch;
		alignas(16) u8 block_pixels_out[BC_BLOCK_SIZE * BC_BLOCK_SIZE * sizeof(u32)];

		for (u32 x = 0; x < blocks_wide; x++, block_in += BC_BLOCK_BYTES)
		{
			switch (format)
			{
				case GSTexture::Format::BC1:
					DecompressBlockBC1(0, 0, sizeof(u32) * BC_BLOCK_SIZE, block_in, block_pixels_out);
					break;
				case GSTexture::Format::BC2:
					DecompressBlockBC2(0, 0, sizeof(u32) * BC_BLOCK_SIZE, block_in, block_pixels_out);
					break;
				case GSTexture::Format::BC3:
					DecompressBlockBC3(0, 0, sizeof(u32) * BC_BLOCK_SIZE, block_in, block_pixels_out);
					break;

				case GSTexture::Format::BC7:
					bc7decomp::unpack_bc7(block_in, reinterpret_cast<bc7decomp::color_rgba*>(block_pixels_out));
					break;
			}

			const u8* out_ptr = block_pixels_out;
			for (u32 i = 0; i < ((BC_BLOCK_SIZE * BC_BLOCK_SIZE * sizeof(u32)) / sizeof(GSVector4i)); i++)
			{
				const GSVector4i v = GSVector4i::load<true>(out_ptr);
				out_ptr += sizeof(GSVector4i);
				minc = minc.min_u32(v);
				maxc = maxc.max_u32(v);
			}
		}
	}

	return std::make_pair<u8, u8>(static_cast<u8>(minc.minv_u32() >> 24), static_cast<u8>(maxc.maxv_u32() >> 24));
}

void GSTextureReplacements::SetReplacementTextureAlphaMinMax(ReplacementTexture& rtex)
{
	switch (rtex.format)
	{
		case GSTexture::Format::BC1:
			rtex.alpha_minmax = GetBCAlphaMinMax<GSTexture::Format::BC1>(rtex);
			break;

		case GSTexture::Format::BC2:
			rtex.alpha_minmax = GetBCAlphaMinMax<GSTexture::Format::BC2>(rtex);
			break;

		case GSTexture::Format::BC3:
			rtex.alpha_minmax = GetBCAlphaMinMax<GSTexture::Format::BC3>(rtex);
			break;

		case GSTexture::Format::BC7:
			rtex.alpha_minmax = GetBCAlphaMinMax<GSTexture::Format::BC7>(rtex);
			break;

		default:
			pxAssert(rtex.format == GSTexture::Format::Color);
			rtex.alpha_minmax = GSGetRGBA8AlphaMinMax(rtex.data.data(), rtex.width, rtex.height, rtex.pitch);
			break;
	}
}

bool GSTextureReplacements::HasBackdrops()
{
	return !s_backdrops.empty();
}

const std::vector<u8>* GSTextureReplacements::LookupBackdrop(const u8* rgb, std::size_t size, u32& width, u32& height)
{
	const u64 hash = GSXXH3_64bits(rgb, size);
	if (hash != s_backdrop_hash || s_backdrop.empty())
	{
		const auto it = s_backdrops.find(hash);
		if (it == s_backdrops.end())
			return nullptr;
		ReplacementTexture rtex;
		const ReplacementTextureLoader loader = GetLoader(it->second);
		if (!loader || !loader(it->second.c_str(), &rtex, true) || rtex.format != GSTexture::Format::Color || rtex.width > 4096 || rtex.height > 4096)
			return nullptr;
		s_backdrop_hash = hash;
		s_backdrop_width = rtex.width;
		s_backdrop_height = rtex.height;
		s_backdrop.resize(static_cast<std::size_t>(rtex.width) * rtex.height * 4);
		for (u32 y = 0; y < rtex.height; y++)
			std::memcpy(&s_backdrop[static_cast<std::size_t>(y) * rtex.width * 4], &rtex.data[static_cast<std::size_t>(y) * rtex.pitch], rtex.width * 4);
		for (std::size_t i = 3; i < s_backdrop.size(); i += 4)
			s_backdrop[i] = 128;
	}
	width = s_backdrop_width;
	height = s_backdrop_height;
	return &s_backdrop;
}

// ps2-native-recomp: a picture of noms.txt. Its transparency goes from 0 to 255 (outils/extraire.cpp doubles the game's, at most 255): back
// to the game's, up to the highest the game's own picture has (the school's and the factory's backgrounds go above 0x80, drawn brighter;
// the menus' and the school's are 0x80 at most), and the smaller levels of detail, which
// the game draws far away, are made from the one file.
// ps2-native-recomp: an enlarged picture against the game's own, texel by texel: where the enlarging program changed a texel's colour
// (thin lines blurred into their neighbours, red rims round the buttons), the game's colour. The game stretches some of those thin
// lines over whole panels, which then came out red.
static void MendFromGame(GSTextureReplacements::ReplacementTexture& t, u32 gw, u32 gh, const std::vector<u8>& game)
{
	if (!gw || !gh || t.width % gw || t.height % gh || t.width / gw != t.height / gh)
		return;
	const u32 k = t.width / gw;
	u32 mended = 0;
	for (u32 v = 0; v < gh; v++)
		for (u32 u = 0; u < gw; u++)
		{
			const u8* g = &game[(static_cast<std::size_t>(v) * gw + u) * 4];
			u32 sum[3] = {}, alpha = 0;
			for (u32 y = v * k; y < (v + 1) * k; y++)
				for (u32 x = u * k; x < (u + 1) * k; x++)
				{
					const u8* p = &t.data[static_cast<std::size_t>(y) * t.pitch + x * 4];
					for (int c = 0; c < 3; c++)
						sum[c] += p[c] * p[3];
					alpha += p[3];
				}
			const u32 a = alpha / (k * k);
			int off = 0;
			if (g[3] > 16 && a > 16)
				for (int c = 0; c < 3; c++)
					off = std::max(off, std::abs(static_cast<int>(sum[c] / alpha) - g[c]));
			const bool colour = off > 32, cover = std::abs(static_cast<int>(a) - g[3]) > 96;
			if (!colour && !cover)
				continue;
			mended++;
			for (u32 y = v * k; y < (v + 1) * k; y++)
				for (u32 x = u * k; x < (u + 1) * k; x++)
				{
					u8* p = &t.data[static_cast<std::size_t>(y) * t.pitch + x * 4];
					std::memcpy(p, g, cover ? 4 : 3);
				}
		}
	if (mended && ps2::dbg::debug3)
		std::fprintf(stderr, "[pack] %u of %u texels mended from the game's picture\n", mended, gw * gh);
}

static void ToGameLevel(GSTextureReplacements::ReplacementTexture& t, u32 level, u32 top)
{
	const u32 scale = std::max(top, 128u);  // 255 in the file: the game's highest
	if (t.format != GSTexture::Format::Color)
		return;
	const u32 step = 1u << level, w = std::max(1u, t.width >> level), h = std::max(1u, t.height >> level);
	std::vector<u8> out(static_cast<std::size_t>(w) * h * 4);
	for (u32 y = 0; y < h; y++)
		for (u32 x = 0; x < w; x++)
		{
			u32 sum[3] = {}, alpha = 0, n = 0, plain[3] = {};
			for (u32 v = y * step; v < std::min(t.height, (y + 1) * step); v++)
				for (u32 u = x * step; u < std::min(t.width, (x + 1) * step); u++, n++)
				{
					const u8* p = &t.data[static_cast<std::size_t>(v) * t.pitch + u * 4];
					alpha += p[3];
					for (int c = 0; c < 3; c++)
					{
						sum[c] += p[c] * p[3];
						plain[c] += p[c];
					}
				}
			u8* o = &out[(static_cast<std::size_t>(y) * w + x) * 4];
			for (int c = 0; c < 3; c++)
				o[c] = static_cast<u8>(alpha ? (sum[c] + alpha / 2) / alpha : plain[c] / std::max(1u, n));
			o[3] = static_cast<u8>((alpha / std::max(1u, n) * scale + 127) / 255);
		}
	t.width = w;
	t.height = h;
	t.pitch = w * 4;
	t.data = std::move(out);
	t.mips.clear();
}

std::optional<GSTextureReplacements::ReplacementTexture> GSTextureReplacements::LoadReplacementTexture(const TextureName& name, const std::string& listed_filename, bool only_base_image)
{
	const std::size_t mark = listed_filename.find('\n');
	const std::string filename = listed_filename.substr(0, mark);
	ReplacementTextureLoader loader = GetLoader(filename);
	if (!loader)
		return std::nullopt;

	ReplacementTexture rtex;
	if (!loader(filename.c_str(), &rtex, only_base_image))
	{
		Console.Warning("Failed to load replacement texture %s", filename.c_str());
		return std::nullopt;
	}

	if (mark != std::string::npos)
	{
		u32 top = 128;
		{
			std::unique_lock<std::mutex> lock(s_alpha_top_mutex);
			if (const auto it = s_alpha_top.find(name); it != s_alpha_top.end())
				top = it->second;
		}
		// a file without transparency (outils/extraire.cpp writes those as RGB): opaque, 255 as in the files that have it (the
		// loader's 0x80, halved, made the school's and the factory's backgrounds half as bright)
		if (rtex.no_alpha && rtex.format == GSTexture::Format::Color)
			for (std::size_t i = 3; i < rtex.data.size(); i += 4)
				rtex.data[i] = 255;
		if (listed_filename[mark + 1] == '0' && rtex.format == GSTexture::Format::Color)
		{
			std::unique_lock<std::mutex> lock(s_alpha_top_mutex);
			if (const auto it = s_game_pictures.find(name); it != s_game_pictures.end())
				MendFromGame(rtex, it->second.width, it->second.height, it->second.rgba);
		}
		ToGameLevel(rtex, static_cast<u32>(listed_filename[mark + 1] - '0'), top);
	}
	SetReplacementTextureAlphaMinMax(rtex);
	if (ps2::dbg::debug3)
		std::fprintf(stderr, "[pack] %s: %ux%u alpha %u-%u\n", Path::GetFileName(filename).data(), rtex.width, rtex.height, rtex.alpha_minmax.first, rtex.alpha_minmax.second);

	return rtex;
}

void GSTextureReplacements::QueueAsyncReplacementTextureLoad(const TextureName& name, const std::string& filename, bool mipmap, bool cache_only)
{
	// check the pending list, so we don't queue it up multiple times
	auto it = s_pending_async_load_textures.find(name);
	if (it != s_pending_async_load_textures.end())
	{
		// remove from queue if it's cache-only, so we bump it to the front of the work items
		if (!cache_only && it->second)
		{
			s_pending_async_load_textures.erase(it);
		}
		else
		{
			it->second &= cache_only;
			return;
		}
	}

	s_pending_async_load_textures.emplace(name, cache_only);
	QueueWorkerThreadItem([name, filename, mipmap]() {
		// actually load the file, this is what will take the time
		std::optional<ReplacementTexture> replacement(LoadReplacementTexture(name, filename, !mipmap));

		// check the pending set, there's a race here if we disable replacements while loading otherwise
		// also check the full replacement list, if async loading is off, it might already be in there
		std::unique_lock<std::mutex> lock(s_replacement_texture_cache_mutex);
		auto it = s_pending_async_load_textures.find(name);
		if (it == s_pending_async_load_textures.end() ||
			s_replacement_texture_cache.find(name) != s_replacement_texture_cache.end())
		{
			if (it != s_pending_async_load_textures.end())
				s_pending_async_load_textures.erase(it);

			return;
		}

		// insert into the cache and queue for later injection
		if (replacement.has_value())
		{
			s_replacement_texture_cache.emplace(name, std::move(replacement.value()));
			s_async_loaded_textures.emplace_back(name, mipmap);
		}
		else
		{
			// loading failed, so clear it from the pending list
			s_pending_async_load_textures.erase(name);
		}
	}, !cache_only);
}

void GSTextureReplacements::PrecacheReplacementTextures()
{
	std::unique_lock<std::mutex> lock(s_replacement_texture_cache_mutex);

	// predict whether the requests will come with mipmaps
	// TODO: This will be wrong for hw mipmap games like Jak.
	const bool mipmap = GSConfig.HWMipmap || GSConfig.TriFilter == TriFiltering::Forced;

	// pretty simple, just go through the filenames and if any aren't cached, cache them
	for (const auto& it : s_replacement_texture_filenames)
	{
		if (s_replacement_texture_cache.find(it.first) != s_replacement_texture_cache.end())
			continue;

		// precaching always goes async.. for now
		QueueAsyncReplacementTextureLoad(it.first, it.second, mipmap, true);
	}
}

void GSTextureReplacements::ClearReplacementTextures()
{
	s_replacement_texture_filenames.clear();
	s_replacement_textures_without_clut_hash.clear();

	std::unique_lock<std::mutex> lock(s_replacement_texture_cache_mutex);
	s_replacement_texture_cache.clear();
	s_pending_async_load_textures.clear();
	if (s_async_loaded_textures.empty())
		return;
	s_async_loaded_textures.clear();

	// ps2-native-recomp: the pictures stay in memory for the next time they are asked for, up to here (a level's fit well below)
	std::size_t bytes = 0;
	for (const auto& it : s_replacement_texture_cache)
		bytes += it.second.data.size();
	if (bytes > (std::size_t{1} << 30))
		s_replacement_texture_cache.clear();
}

GSTexture* GSTextureReplacements::CreateReplacementTexture(const ReplacementTexture& rtex, bool mipmap)
{
	// can't use generated mipmaps with compressed formats, because they can't be rendered to
	// in the future I guess we could decompress the dds and generate them... but there's no reason that modders can't generate mips in dds
	if (mipmap && GSTexture::IsCompressedFormat(rtex.format) && rtex.mips.empty())
	{
		static bool log_once = false;
		if (!log_once)
		{
			Console.Warning("Disabling autogenerated mipmaps on one or more compressed replacement textures.");
			Host::AddIconOSDMessage("DisablingReplacementAutoGeneratedMipmap", ICON_FA_CIRCLE_EXCLAMATION,
				TRANSLATE_SV("GS", "Disabling autogenerated mipmaps on one or more compressed replacement textures. "
								   "Please generate mipmaps when compressing your textures."),
				Host::OSD_WARNING_DURATION);
			log_once = true;
		}

		mipmap = false;
	}

	GSTexture* tex = g_gs_device->CreateTexture(rtex.width, rtex.height, static_cast<int>(rtex.mips.size()) + 1, rtex.format);
	if (!tex)
		return nullptr;

	// upload base level
	tex->Update(GSVector4i(0, 0, rtex.width, rtex.height), rtex.data.data(), rtex.pitch);

	// and the mips if they're present in the replacement texture
	if (!rtex.mips.empty())
	{
		for (u32 i = 0; i < static_cast<u32>(rtex.mips.size()); i++)
		{
			const ReplacementTexture::MipData& mip = rtex.mips[i];
			tex->Update(GSVector4i(0, 0, static_cast<int>(mip.width), static_cast<int>(mip.height)), mip.data.data(), mip.pitch, i + 1);
		}
	}

	return tex;
}

void GSTextureReplacements::ProcessAsyncLoadedTextures()
{
	// this holds the lock while doing the upload, but it should be reasonably quick
	std::unique_lock<std::mutex> lock(s_replacement_texture_cache_mutex);
	for (const auto& [name, mipmap] : s_async_loaded_textures)
	{
		// no longer pending!
		const auto pit = s_pending_async_load_textures.find(name);
		if (pit != s_pending_async_load_textures.end())
		{
			const bool cache_only = pit->second;
			s_pending_async_load_textures.erase(pit);

			// if we were precaching, don't inject into the TC if we didn't actually get requested
			if (cache_only)
				continue;
		}

		// we should be in the cache now, lock and loaded
		auto it = s_replacement_texture_cache.find(name);
		if (it == s_replacement_texture_cache.end())
			continue;

		// upload and inject into TC
		GSTexture* tex = CreateReplacementTexture(it->second, mipmap);
		if (tex)
			g_texture_cache->InjectHashCacheTexture(HashCacheKeyFromTextureName(name), tex, it->second.alpha_minmax);
	}
	s_async_loaded_textures.clear();
}

namespace
{
	// The page: 256 x 256, its PS2 icons in a row of 28 x 28 squares at y 200: filled circle, square, triangle, cross, then the same
	// outlined. The new drawings are simple letters and shapes made for this project; the page itself comes from the player's disc.
	// Two such pages: the menus' (28 x 28 squares at y 200) and the help boxes' (26 x 26 at y 197, bigger round buttons), same order.
	// L1 and R1 are on the pages too, as small keys: their boxes (left, top, width, height), measured on the pages
	struct PadPage
	{
		u64 tex0, clut;
		int cell_y, cell;
		int cell_x[8];
		int shoulder_y, shoulder_w, shoulder_h;
		int shoulder_x[2];
	};
	constexpr PadPage kPadPages[] = {
		{0xd6a5e1fa25963540ull, 0xe6ccafef02628889ull, 200, 28, {2, 31, 60, 89, 122, 151, 180, 209}, 25, 30, 20, {162, 194}},
		{0x041a81c15d24343bull, 0x5924970e016801baull, 197, 26, {30, 58, 86, 114, 142, 170, 198, 226}, 228, 30, 21, {81, 113}},
	};
	constexpr int kPadPageSize = 256;
	const PadPage* FindPadPage(u64 tex0, u64 clut)
	{
		for (const PadPage& page : kPadPages)
			if (page.tex0 == tex0 && page.clut == clut)
				return &page;
		return nullptr;
	}
	bool IsPadPage(u64 tex0)
	{
		for (const PadPage& page : kPadPages)
			if (page.tex0 == tex0)
				return true;
		return false;
	}
	std::mutex s_pad_icons_lock;
	int s_pad_icons_style = 0;
	std::string s_pad_icons_keys;
	std::vector<std::vector<u32>> s_pad_icons_pictures;
	int s_pad_icons_picture_size = 0;

	// a 3 x 5 letter set, enough for button names
	const char* PadGlyph(char c)
	{
		switch (c)
		{
			case 'A': return ".#.#.#####.##.#";
			case 'B': return "##.#.###.#.###.";
			case 'C': return ".###..#..#...##";
			case 'D': return "##.#.##.##.###.";
			case 'E': return "####..##.#..###";
			case 'F': return "####..##.#..#..";
			case 'G': return ".###..#.##.#.##";
			case 'H': return "#.##.#####.##.#";
			case 'I': return "###.#..#..#.###";
			case 'J': return "..#..#..##.#.#.";
			case 'K': return "#.##.###.#.##.#";
			case 'L': return "#..#..#..#..###";
			case 'M': return "#.########.##.#";
			case 'N': return "##.#.##.##.##.#";
			case 'O': return ".#.#.##.##.#.#.";
			case 'P': return "##.#.###.#..#..";
			case 'Q': return ".#.#.##.###..##";
			case 'R': return "##.#.###.#.##.#";
			case 'S': return ".###...#...###.";
			case 'T': return "###.#..#..#..#.";
			case 'U': return "#.##.##.##.####";
			case 'V': return "#.##.##.##.#.#.";
			case 'W': return "#.##.########.#";
			case 'X': return "#.##.#.#.#.##.#";
			case 'Y': return "#.##.#.#..#..#.";
			case 'Z': return "###..#.#.#..###";
			case '0': return "####.##.##.####";
			case '1': return ".#.##..#..#.###";
			case '2': return "##...#.#.#..###";
			case '3': return "##...#.#...###.";
			case '4': return "#.##.####..#..#";
			case '5': return "####..##...###.";
			case '6': return ".###..####.####";
			case '7': return "###..#.#..#..#.";
			case '8': return "####.#####.####";
			case '9': return "####.####..###.";
			default: return "...............";
		}
	}

	struct Pixels
	{
		u8* p;
		u32 pitch;
		int scale;
		void put(int x, int y, u32 rgba) // in page pixels
		{
			for (int j = 0; j < scale; j++)
				std::memcpy(p + (y * scale + j) * pitch + x * scale * 4, std::vector<u32>(scale, rgba).data(), scale * 4);
		}
		void put_fine(int x, int y, u32 rgba) { std::memcpy(p + y * pitch + x * 4, &rgba, 4); } // in texture pixels
	};

	// One square: a light ring (and a dark middle for the filled ones), the label in the middle.
	void DrawPadCell(Pixels& px, const PadPage& page, int cell, const std::string& label)
	{
		const int s = px.scale, x0 = page.cell_x[cell] * s, y0 = page.cell_y * s, n = page.cell * s;
		const bool filled = cell < 4;
		const float c = (n - 1) / 2.0f, r = n / 2.0f - 0.5f * s, t = 2.2f * s;
		// opaque is 0x80, as in the game's own pages (and in dumped and replacement textures)
		constexpr u32 kLight = 0x80F0F0F0u, kDark = 0x70302A26u; // little endian: R G B A in memory
		for (int j = 0; j < n; j++)
			for (int i = 0; i < n; i++)
			{
				const float d = std::sqrt((i - c) * (i - c) + (j - c) * (j - c));
				u32 v = 0;
				if (d <= r && d >= r - t)
					v = kLight;
				else if (d < r - t && filled)
					v = kDark;
				px.put_fine(x0 + i, y0 + j, v);
			}
		// the space bar: a flat bracket
		if (label == "ESP")
		{
			const int bw = n * 6 / 10, bh = n * 2 / 10, bx = x0 + (n - bw) / 2, by = y0 + n * 55 / 100, th = std::max(2, n / 9);
			for (int j = 0; j < bh; j++)
				for (int i = 0; i < bw; i++)
					if (j >= bh - th || i < th || i >= bw - th)
						px.put_fine(bx + i, by + j, kLight);
			return;
		}
		// the letters, 3 x 5 each with a gap of one, scaled to fill the middle of the ring (a big letter reads at the game's small size)
		const int chars = std::max<int>(1, static_cast<int>(label.size()));
		const float box_h = n * (chars == 1 ? 0.60f : 0.42f), box_w = std::min(n * 0.72f, box_h * (chars * 4 - 1) / 5.0f);
		const float cw = box_w / (chars * 4 - 1), ch = box_h / 5.0f;
		const int lx = x0 + static_cast<int>((n - box_w) / 2), ly = y0 + static_cast<int>((n - box_h) / 2);
		for (int j = 0; j < static_cast<int>(box_h); j++)
			for (int i = 0; i < static_cast<int>(box_w); i++)
			{
				const int col = static_cast<int>(i / cw), row = std::min(4, static_cast<int>(j / ch));
				const int k = col / 4, gx = col % 4;
				if (k >= chars || gx == 3)
					continue;
				const char* g = PadGlyph(static_cast<char>(std::toupper(static_cast<unsigned char>(label[k]))));
				if (g[row * 3 + gx] == '#')
					px.put_fine(lx + i, ly + j, kLight);
			}
	}
	// a button's picture, scaled into a cell (area average), over a clear cell; PS2 alpha (0x80 opaque)
	void DrawPadPicture(Pixels& px, const PadPage& page, int cell, const std::vector<u32>& pic, int pic_size)
	{
		const int s = px.scale, x0 = page.cell_x[cell] * s, y0 = page.cell_y * s, n = page.cell * s;
		const double k = static_cast<double>(pic_size) / n;
		for (int y = 0; y < n; y++)
			for (int x = 0; x < n; x++)
			{
				double sum[3] = {}, asum = 0, count = 0;
				const int sx0 = static_cast<int>(x * k), sx1 = std::max(sx0 + 1, static_cast<int>((x + 1) * k));
				const int sy0 = static_cast<int>(y * k), sy1 = std::max(sy0 + 1, static_cast<int>((y + 1) * k));
				for (int j = sy0; j < sy1 && j < pic_size; j++)
					for (int i = sx0; i < sx1 && i < pic_size; i++)
					{
						const u32 p = pic[static_cast<std::size_t>(j) * pic_size + i];
						const double a = (p >> 24) / 255.0;
						for (int c = 0; c < 3; c++)
							sum[c] += (p >> (8 * c) & 255) * a;
						asum += a;
						count += 1;
					}
				u32 v = 0;
				if (asum > 0)
				{
					v = static_cast<u32>(std::lround(asum / count * 128.0)) << 24;
					for (int c = 0; c < 3; c++)
						v |= static_cast<u32>(std::lround(sum[c] / asum)) << (8 * c);
				}
				px.put_fine(x0 + x, y0 + y, v);
			}
	}

	// a shoulder button's picture (L1, R1) into its box: what the picture shows (its opaque part) as big as the box allows, in the
	// middle of a cleared box
	void DrawPadShoulder(Pixels& px, const PadPage& page, int which, const std::vector<u32>& pic, int pic_size)
	{
		const int s = px.scale, bx = page.shoulder_x[which] * s, by = page.shoulder_y * s, bw = page.shoulder_w * s, bh = page.shoulder_h * s;
		int x0 = pic_size, y0 = pic_size, x1 = -1, y1 = -1;
		for (int y = 0; y < pic_size; y++)
			for (int x = 0; x < pic_size; x++)
				if ((pic[static_cast<std::size_t>(y) * pic_size + x] >> 24) > 16)
					x0 = std::min(x0, x), y0 = std::min(y0, y), x1 = std::max(x1, x), y1 = std::max(y1, y);
		if (x1 < x0)
			return;
		const int cw = x1 - x0 + 1, ch = y1 - y0 + 1;
		const double k = std::max(static_cast<double>(cw) / bw, static_cast<double>(ch) / bh); // picture pixels per box pixel
		const int w = std::max(1, static_cast<int>(cw / k)), h = std::max(1, static_cast<int>(ch / k));
		const int ox = bx + (bw - w) / 2, oy = by + (bh - h) / 2;
		for (int y = 0; y < bh; y++)
			for (int x = 0; x < bw; x++)
				px.put_fine(bx + x, by + y, 0);
		for (int y = 0; y < h; y++)
			for (int x = 0; x < w; x++)
			{
				double sum[3] = {}, asum = 0, count = 0;
				const int sx0 = x0 + static_cast<int>(x * k), sx1 = std::max(sx0 + 1, x0 + static_cast<int>((x + 1) * k));
				const int sy0 = y0 + static_cast<int>(y * k), sy1 = std::max(sy0 + 1, y0 + static_cast<int>((y + 1) * k));
				for (int j = sy0; j < sy1 && j <= y1; j++)
					for (int i = sx0; i < sx1 && i <= x1; i++)
					{
						const u32 p = pic[static_cast<std::size_t>(j) * pic_size + i];
						const double a = (p >> 24) / 255.0;
						for (int c = 0; c < 3; c++)
							sum[c] += (p >> (8 * c) & 255) * a;
						asum += a;
						count += 1;
					}
				u32 v = 0;
				if (asum > 0)
				{
					v = static_cast<u32>(std::lround(asum / count * 128.0)) << 24;
					for (int c = 0; c < 3; c++)
						v |= static_cast<u32>(std::lround(sum[c] / asum)) << (8 * c);
				}
				px.put_fine(ox + x, oy + y, v);
			}
	}

} // namespace

namespace
{
	std::atomic<u64> s_lock_ms{0};
	std::atomic<float> s_lock_box[4] = {};  // where the marker was last drawn, 0..1 across the game's picture
	std::atomic<bool> s_hide_marker{false};
	std::atomic<int> s_squeeze_place{0};
	struct Sphere
	{
		float x, y;
		u64 ms;
		float w = 0, h = 0;
	};
	std::mutex s_spheres_mutex;
	std::vector<Sphere> s_spheres;
	std::atomic<u64> s_talk_ms{0};  // the mouse game: our pointer shows the lock, the game's marker on the target is not drawn
	u64 NowMs() { return static_cast<u64>(std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count()); }
} // namespace

// the pointer page (L254 61 on the disc, 32-bit 256 x 256): its red brackets and red ring, the right half of its top band
bool GSTextureReplacements::NoteLyokoDraw(u64 tex0_hash, float u0, float v0, float u1, float v1, float x0, float y0, float x1, float y1)
{
	if (ps2::dbg::debug3)  // every draw with its place on the screen, for finding a picture by where it is
		std::fprintf(stderr, "[lyoko] draw %016llx uv %d %d %d %d xy %.3f %.3f %.3f %.3f\n", static_cast<unsigned long long>(tex0_hash), static_cast<int>(u0), static_cast<int>(v0),
			static_cast<int>(u1), static_cast<int>(v1), x0, y0, x1, y1);
	if (ps2::dbg::debug2)
	{
		static std::set<std::tuple<u64, int, int, int, int>> seen;
		if (seen.insert({tex0_hash, static_cast<int>(u0), static_cast<int>(v0), static_cast<int>(u1), static_cast<int>(v1)}).second)
			std::fprintf(stderr, "[lyoko] box %016llx %d %d %d %d\n", static_cast<unsigned long long>(tex0_hash), static_cast<int>(u0), static_cast<int>(v0), static_cast<int>(u1), static_cast<int>(v1));
	}
	if (tex0_hash == 0xc9edee3d1780f2a6ull)  // the talks' box (its frame and its name bars)
		s_talk_ms.store(NowMs());
	// the map's spheres: the territories shown (those not open yet are not drawn): on the map (SetLyokoSqueezePlace: 3, or 4 in 4:3), what is drawn
	// at about a sphere's size (the far view's spheres; the pieces around them are smaller)
	if (s_squeeze_place.load(std::memory_order_relaxed) >= 3 && x1 - x0 > 0.03f && x1 - x0 < 0.25f && y1 - y0 > 0.045f && y1 - y0 < 0.32f)
	{
		std::lock_guard<std::mutex> lock(s_spheres_mutex);
		const u64 now = NowMs();
		if (s_spheres.size() > 64)
			s_spheres.erase(s_spheres.begin());
		s_spheres.push_back({(x0 + x1) / 2, (y0 + y1) / 2, now, x1 - x0, y1 - y0});
	}
	// the pointer page: the common one (L254) and the copies some levels carry (L15)
	if (tex0_hash != 0x6d691aab09f8fcacull && tex0_hash != 0x87017158e501758cull)
		return false;
	static std::set<std::tuple<u64, int, int, int, int>> told;
	if (ps2::dbg::debug && told.insert({tex0_hash, static_cast<int>(u0), static_cast<int>(v0), static_cast<int>(u1), static_cast<int>(v1)}).second)
		std::fprintf(stderr, "[lyoko] pointer page %016llx drawn: %.1f %.1f .. %.1f %.1f\n", static_cast<unsigned long long>(tex0_hash), u0, v0, u1, v1);
	// the red marker the game puts on the target it locks onto (L1 held): the page's right part, top band (its quad reaches the page's edge)
	if (u0 >= 60.0f && v1 <= 70.0f)
	{
		s_lock_ms.store(NowMs());
		s_lock_box[0] = x0, s_lock_box[1] = y0, s_lock_box[2] = x1, s_lock_box[3] = y1;
		return s_hide_marker.load(std::memory_order_relaxed);
	}
	return false;
}

void GSTextureReplacements::SetLyokoHideMarker(bool hide) { s_hide_marker.store(hide); }
static std::atomic<u64> s_how_since{0};  // when the way last changed
void GSTextureReplacements::SetLyokoSqueezePlace(int how)
{
	if (s_squeeze_place.exchange(how) != how)
		s_how_since.store(NowMs());
}
static std::atomic<bool> s_hide_title{false};
static std::atomic<long long> s_draws{0};  // (a count: cheaper than reading the clock at every draw)
void GSTextureReplacements::NoteLyokoDraw() { s_draws.fetch_add(1, std::memory_order_relaxed); }
long long GSTextureReplacements::LyokoDraws() { return s_draws.load(std::memory_order_relaxed); }
void GSTextureReplacements::SetLyokoHideTitle(bool on) { s_hide_title.store(on); }
bool GSTextureReplacements::LyokoHideTitle() { return s_hide_title.load(); }
void GSTextureReplacements::LyokoSpheres(std::vector<std::pair<float, float>>& out)
{
	out.clear();
	std::lock_guard<std::mutex> lock(s_spheres_mutex);
	const u64 now = NowMs();
	for (const Sphere& s : s_spheres)
		if (now - s.ms < 150)
			out.push_back({s.x, s.y});
}
void GSTextureReplacements::LyokoBoxes(std::vector<std::array<float, 4>>& out)
{
	out.clear();
	std::lock_guard<std::mutex> lock(s_spheres_mutex);
	const u64 now = NowMs();
	for (const Sphere& s : s_spheres)
		if (now - s.ms < 150)
			out.push_back({s.x, s.y, s.w, s.h});
}
int GSTextureReplacements::LyokoSqueeze()
{
	const int how = s_squeeze_place.load(std::memory_order_relaxed);
	// a talk's box at the school or the factory: a talk there (the people as in talks). Not the box of the talk just ended, fading
	// out as the school comes back (its people would be pulled toward the middle a moment, then jump back)
	const u64 talk = s_talk_ms.load(std::memory_order_relaxed);
	if (how == 1 && NowMs() - talk < 250 && talk > s_how_since.load(std::memory_order_relaxed) + 600)
		return 2;
	return how;
}

namespace
{
	std::mutex s_letters_lock;
	std::vector<u32> s_letters, s_thin, s_bar;
	int s_letters_size = 0, s_thin_size = 0, s_bar_size = 0;
} // namespace

void GSTextureReplacements::CaptureLyokoPage(const GSTextureCache::HashCacheKey& hash, const GIFRegTEX0& TEX0, const GIFRegTEXA& TEXA, GSLocalMemory& mem)
{
	// a picture that the pack replaces: the highest transparency of the game's own, before the replacement is read
	if (s_replacement_texture_filenames.count(CreateTextureName(hash, 0)))
	{
		const TextureName name = CreateTextureName(hash, 0);
		bool known;
		{
			std::unique_lock<std::mutex> lock(s_alpha_top_mutex);
			known = s_alpha_top.count(name) != 0;
		}
		const int tw = 1 << TEX0.TW, th = 1 << TEX0.TH;
		if (!known && tw <= 2048 && th <= 2048)
		{
			const GSLocalMemory::psm_t& psm = GSLocalMemory::m_psm[TEX0.PSM];
			const GSVector4i block_rect(GSVector4i(0, 0, tw, th).ralign<Align_Outside>(psm.bs));
			const u32 pitch = static_cast<u32>(block_rect.width()) * 4;
			u8* buffer = static_cast<u8*>(_aligned_malloc(pitch * static_cast<u32>(block_rect.height()), 32));
			psm.rtx(mem, mem.GetOffset(TEX0.TBP0, TEX0.TBW, TEX0.PSM), block_rect, buffer, pitch, TEXA);
			u8 top = 0;
			GamePicture game{static_cast<u32>(tw), static_cast<u32>(th), std::vector<u8>(static_cast<std::size_t>(tw) * th * 4)};
			for (int y = 0; y < th; y++)
				for (int x = 0; x < tw; x++)
				{
					u8* q = &game.rgba[(static_cast<std::size_t>(y) * tw + x) * 4];
					std::memcpy(q, buffer + y * pitch + x * 4, 4);
					top = std::max(top, q[3]);
					q[3] = static_cast<u8>(std::min(255, q[3] * 2));
				}
			_aligned_free(buffer);
			std::unique_lock<std::mutex> lock(s_alpha_top_mutex);
			s_alpha_top.emplace(name, top);
			s_game_pictures.emplace(name, std::move(game));
			if (ps2::dbg::debug3)
				std::fprintf(stderr, "[pack] %016llx: the game's transparency up to 0x%02x (psm %x cpsm %x tcc %u tfx %u texa %x/%x aem %u)\n", static_cast<unsigned long long>(hash.TEX0Hash), top, (unsigned)TEX0.PSM, (unsigned)TEX0.CPSM, (unsigned)TEX0.TCC, (unsigned)TEX0.TFX, (unsigned)TEXA.TA0, (unsigned)TEXA.TA1, (unsigned)TEXA.AEM);
		}
	}
	// LYO_PAGES=<folder>: every page the game draws from, once, as a picture (to find which page holds what)
	if (const char* dir = std::getenv("LYO_PAGES"); dir && *dir)
	{
		static std::set<std::pair<u64, u64>> written;
		const int tw = 1 << TEX0.TW, th = 1 << TEX0.TH;
		if (tw <= 1024 && th <= 1024 && written.insert({hash.TEX0Hash, hash.CLUTHash}).second)
		{
			const GSLocalMemory::psm_t& psm = GSLocalMemory::m_psm[TEX0.PSM];
			const GSVector4i block_rect(GSVector4i(0, 0, tw, th).ralign<Align_Outside>(psm.bs));
			const u32 pitch = static_cast<u32>(block_rect.width()) * 4;
			u8* buffer = static_cast<u8*>(_aligned_malloc(pitch * static_cast<u32>(block_rect.height()), 32));
			psm.rtx(mem, mem.GetOffset(TEX0.TBP0, TEX0.TBW, TEX0.PSM), block_rect, buffer, pitch, TEXA);
			char name[512];
			std::snprintf(name, sizeof(name), "%s/%016llx_%016llx.pam", dir, static_cast<unsigned long long>(hash.TEX0Hash), static_cast<unsigned long long>(hash.CLUTHash));
			if (FILE* f = std::fopen(name, "wb"))
			{
				std::fprintf(f, "P7\nWIDTH %d\nHEIGHT %d\nDEPTH 4\nMAXVAL 255\nTUPLTYPE RGB_ALPHA\nENDHDR\n", tw, th);
				for (int y = 0; y < th; y++)
					for (int x = 0; x < tw; x++)
					{
						u8 q[4];
						std::memcpy(q, buffer + y * pitch + x * 4, 4);
						q[3] = static_cast<u8>(std::min(255, q[3] * 2));
						std::fwrite(q, 1, 4, f);
					}
				std::fclose(f);
			}
			_aligned_free(buffer);
		}
	}
	// two pages: the title letters (0x92854bc0...) and the thin letters of the menus' lines and footers, on the page of button icons
	// three pages: the title letters (0x92854bc0...), the thin outlined letters of the footers (on the page of button icons, 0xd6a5...)
	// and the wide letters of the menu bars (on the help boxes' page, 0x041a...)
	const bool thin = hash.TEX0Hash == 0xd6a5e1fa25963540ull, bar = hash.TEX0Hash == 0x041a81c15d24343bull;
	if (hash.TEX0Hash != 0x92854bc01ad852b7ull && !thin && !bar)
		return;
	{
		std::unique_lock<std::mutex> lock(s_letters_lock);
		if (thin ? s_thin_size : bar ? s_bar_size : s_letters_size)
			return;
	}
	const GSLocalMemory::psm_t& psm = GSLocalMemory::m_psm[TEX0.PSM];
	const int tw = 1 << TEX0.TW, th = 1 << TEX0.TH;
	if (tw != 256 || th != 256)
		return;
	const GSVector4i rect(0, 0, tw, th);
	const GSVector4i block_rect(rect.ralign<Align_Outside>(psm.bs));
	const u32 pitch = static_cast<u32>(block_rect.width()) * 4;
	u8* buffer = static_cast<u8*>(_aligned_malloc(pitch * static_cast<u32>(block_rect.height()), 32));
	psm.rtx(mem, mem.GetOffset(TEX0.TBP0, TEX0.TBW, TEX0.PSM), block_rect, buffer, pitch, TEXA);
	std::vector<u32> px(static_cast<std::size_t>(tw) * th);
	for (int y = 0; y < th; y++)
		for (int x = 0; x < tw; x++)
		{
			u32 v;
			std::memcpy(&v, buffer + y * pitch + x * 4, 4);
			const u32 a = std::min<u32>(255u, (v >> 24) * 2u);
			px[static_cast<std::size_t>(y) * tw + x] = (v & 0xFFFFFFu) | a << 24;
		}
	_aligned_free(buffer);
	std::unique_lock<std::mutex> lock(s_letters_lock);
	if (bar)
	{
		s_bar = std::move(px);
		s_bar_size = tw;
		Console.WriteLn("[gs] the menu bars' letters read from the game's memory");
		return;
	}
	if (thin)
	{
		s_thin = std::move(px);
		s_thin_size = tw;
		Console.WriteLn("[gs] the menus' thin letters read from the game's memory");
		return;
	}
	s_letters = std::move(px);
	s_letters_size = tw;
	Console.WriteLn("[gs] the menu's letters read from the game's memory");
}

bool GSTextureReplacements::LyokoBarLetters(std::vector<u32>& rgba, int& size)
{
	std::unique_lock<std::mutex> lock(s_letters_lock);
	if (!s_bar_size)
		return false;
	rgba = s_bar;
	size = s_bar_size;
	return true;
}

bool GSTextureReplacements::LyokoThinLetters(std::vector<u32>& rgba, int& size)
{
	std::unique_lock<std::mutex> lock(s_letters_lock);
	if (!s_thin_size)
		return false;
	rgba = s_thin;
	size = s_thin_size;
	return true;
}

bool GSTextureReplacements::LyokoMenuLetters(std::vector<u32>& rgba, int& size)
{
	std::unique_lock<std::mutex> lock(s_letters_lock);
	if (!s_letters_size)
		return false;
	rgba = s_letters;
	size = s_letters_size;
	return true;
}

bool GSTextureReplacements::LyokoLocked() { return NowMs() - s_lock_ms.load() < 250; }
void GSTextureReplacements::LyokoLockBox(float box[4])
{
	for (int i = 0; i < 4; i++)
		box[i] = s_lock_box[i].load();
}

bool GSTextureReplacements::SetPadIcons(int style, const std::string& keys, const std::vector<std::vector<u32>>& pictures, int picture_size)
{
	{
		std::unique_lock<std::mutex> lock(s_pad_icons_lock);
		if (style == s_pad_icons_style && keys == s_pad_icons_keys && picture_size == s_pad_icons_picture_size)
			return false;
		s_pad_icons_style = style;
		s_pad_icons_keys = keys;
		s_pad_icons_pictures = pictures;
		s_pad_icons_picture_size = picture_size;
	}
	std::unique_lock<std::mutex> lock(s_replacement_texture_cache_mutex);
	for (auto it = s_replacement_texture_cache.begin(); it != s_replacement_texture_cache.end();)
		it = IsPadPage(it->first.TEX0Hash) ? s_replacement_texture_cache.erase(it) : std::next(it);
	return true;
}

GSTexture* GSTextureReplacements::LookupPadIcons(const GSTextureCache::HashCacheKey& hash, const GIFRegTEX0& TEX0, const GIFRegTEXA& TEXA,
	GSTextureCache::SourceRegion region, GSLocalMemory& mem, bool mipmap, std::pair<u8, u8>* alpha_minmax)
{
	const PadPage* page = FindPadPage(hash.TEX0Hash, hash.CLUTHash);
	if (!page)
		return nullptr;
	int style, pic_size;
	std::string k;
	std::vector<std::vector<u32>> pics;
	{
		std::unique_lock<std::mutex> lock(s_pad_icons_lock);
		style = s_pad_icons_style;
		k = s_pad_icons_keys;
		pics = s_pad_icons_pictures;
		pic_size = s_pad_icons_picture_size;
	}
	// the labels of the buttons that do the game's cross, circle, square and triangle (Nintendo: A jumps, as on that console)
	std::string labels[4];
	if (style == 2 || style == 5)
		labels[0] = "A", labels[1] = "B", labels[2] = "X", labels[3] = "Y";
	else if (style == 4)
		labels[0] = "A", labels[1] = "B", labels[2] = "Y", labels[3] = "X";
	else if (style == 1)
	{
		for (int i = 0; i < 4; i++)
		{
			const std::size_t bar = k.find('|');
			labels[i] = k.substr(0, std::min<std::size_t>(bar, 3));
			k = bar == std::string::npos ? std::string() : k.substr(bar + 1);
		}
	}
	else if (style != 3 || pics.size() < 4)
		return nullptr;
	const std::string style_name = style == 1 ? "clavier" : style == 2 ? "xbox" : style == 3 ? "playstation" : style == 5 ? "steam deck" : "nintendo";

	const TextureName name(CreateTextureName(hash, 0));
	{
		std::unique_lock<std::mutex> lock(s_replacement_texture_cache_mutex);
		auto it = s_replacement_texture_cache.find(name);
		if (it != s_replacement_texture_cache.end())
		{
			*alpha_minmax = it->second.alpha_minmax;
			return CreateReplacementTexture(it->second, mipmap);
		}
	}
	// the page to draw on: the player's own replacement (a texture pack) or the page read from the game's memory
	ReplacementTexture rtex{};
	if (auto fnit = s_replacement_texture_filenames.find(name); fnit != s_replacement_texture_filenames.end())
	{
		std::optional<ReplacementTexture> loaded(LoadReplacementTexture(name, fnit->second, true));
		if (loaded.has_value() && loaded->format == GSTexture::Format::Color && loaded->width == loaded->height && loaded->width % kPadPageSize == 0)
			rtex = std::move(loaded.value());
	}
	if (rtex.data.empty())
	{
		const GSLocalMemory::psm_t& psm = GSLocalMemory::m_psm[TEX0.PSM];
		const int tw = 1 << TEX0.TW, th = 1 << TEX0.TH;
		if (tw != kPadPageSize || th != kPadPageSize)
			return nullptr;
		const GSVector4i rect(0, 0, tw, th);
		const GSVector4i block_rect(rect.ralign<Align_Outside>(psm.bs));
		const u32 pitch = static_cast<u32>(block_rect.width()) * 4;
		u8* buffer = static_cast<u8*>(_aligned_malloc(pitch * static_cast<u32>(block_rect.height()), 32));
		psm.rtx(mem, mem.GetOffset(TEX0.TBP0, TEX0.TBW, TEX0.PSM), block_rect, buffer, pitch, TEXA);
		rtex.width = tw;
		rtex.height = th;
		rtex.format = GSTexture::Format::Color;
		rtex.pitch = tw * 4;
		rtex.data.resize(static_cast<std::size_t>(rtex.pitch) * th);
		for (int y = 0; y < th; y++)
			std::memcpy(&rtex.data[y * rtex.pitch], buffer + y * pitch, tw * 4);
		_aligned_free(buffer);
	}
	Pixels px{rtex.data.data(), rtex.pitch, static_cast<int>(rtex.width / kPadPageSize)};
	static const int kFace[4] = {3, 0, 1, 2}; // the cells' order: circle, square, triangle, cross -> by place
	for (int place = 0; place < 4; place++)
	{
		const bool picture = pics.size() >= 4 && pic_size > 0 && pics[place].size() == static_cast<std::size_t>(pic_size) * pic_size;
		for (int outlined = 0; outlined < 2; outlined++)
		{
			if (picture)
				DrawPadPicture(px, *page, kFace[place] + outlined * 4, pics[place], pic_size);
			else
				DrawPadCell(px, *page, kFace[place] + outlined * 4, labels[place]);
		}
	}
	for (int which = 0; which < 2; which++) // L1, R1: only where the pack has a picture for them, else the game's own stay
		if (pics.size() >= 6 && pic_size > 0 && pics[4 + which].size() == static_cast<std::size_t>(pic_size) * pic_size)
			DrawPadShoulder(px, *page, which, pics[4 + which], pic_size);
	rtex.mips.clear();
	SetReplacementTextureAlphaMinMax(rtex);
	Console.WriteLn("[gs] the game's button icons drawn for '%s'", style_name.c_str());
	std::unique_lock<std::mutex> lock(s_replacement_texture_cache_mutex);
	const ReplacementTexture& cached = s_replacement_texture_cache.emplace(name, std::move(rtex)).first->second;
	*alpha_minmax = cached.alpha_minmax;
	return CreateReplacementTexture(cached, mipmap);
}

void GSTextureReplacements::DumpTexture(const GSTextureCache::HashCacheKey& hash, const GIFRegTEX0& TEX0,
	const GIFRegTEXA& TEXA, GSTextureCache::SourceRegion region, GSLocalMemory& mem, u32 level)
{
	// check if it's been dumped or replaced already
	const TextureName name(CreateTextureName(hash, level));
	{
		std::unique_lock<std::mutex> lock(s_dumped_textures_mutex);
		if (s_dumped_textures.find(name) != s_dumped_textures.end() || s_replacement_texture_filenames.find(name) != s_replacement_texture_filenames.end())
			return;

		s_dumped_textures.insert(name);
	}

	// already exists on disk?
	std::string filename(GetDumpFilename(name, level));
	if (filename.empty() || FileSystem::FileExists(filename.c_str()))
		return;

	const std::string_view title(Path::GetFileTitle(filename));
	DevCon.WriteLn("Dumping %ux%u texture '%.*s'.", name.Width(), name.Height(), static_cast<int>(title.size()), title.data());

	// compute width/height
	const GSLocalMemory::psm_t& psm = GSLocalMemory::m_psm[TEX0.PSM];
	const GSVector2i& bs = psm.bs;
	const int tw = region.HasX() ? region.GetWidth() : (1 << TEX0.TW);
	const int th = region.HasY() ? region.GetHeight() : (1 << TEX0.TH);
	const GSVector4i rect(region.GetRect(tw, th));
	const GSVector4i block_rect(rect.ralign<Align_Outside>(bs));
	const int read_width = block_rect.width();
	const int read_height = block_rect.height();
	const u32 pitch = static_cast<u32>(read_width) * sizeof(u32);

	// use per-texture buffer so we can compress the texture asynchronously and not block the GS thread
	// must be 32 byte aligned for ReadTexture().
	u8* buffer = static_cast<u8*>(_aligned_malloc(pitch * static_cast<u32>(read_height), 32));
	psm.rtx(mem, mem.GetOffset(TEX0.TBP0, TEX0.TBW, TEX0.PSM), block_rect, buffer, pitch, TEXA);

	// okay, now we can actually dump it
	const u32 buffer_offset = ((rect.top - block_rect.top) * pitch) + ((rect.left - block_rect.left) * sizeof(u32));
	QueueWorkerThreadItem([filename = std::move(filename), tw, th, pitch, buffer, buffer_offset]() {
		if (!SavePNGImage(filename.c_str(), tw, th, buffer + buffer_offset, pitch))
			Console.Error(fmt::format("Failed to dump texture to '{}'.", filename));
		_aligned_free(buffer);
	}, false);
}

void GSTextureReplacements::ClearDumpedTextureList()
{
	std::unique_lock<std::mutex> lock(s_dumped_textures_mutex);
	s_dumped_textures.clear();
}

u32 GSTextureReplacements::GetDumpedTextureCount()
{
	std::unique_lock<std::mutex> lock(s_dumped_textures_mutex);
	return static_cast<u32>(s_dumped_textures.size());
}

u32 GSTextureReplacements::GetLoadedTextureCount()
{
	std::unique_lock<std::mutex> lock(s_replacement_texture_cache_mutex);
	return static_cast<u32>(s_replacement_texture_cache.size());
}

////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////
// Worker Thread
////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////

void GSTextureReplacements::StartWorkerThread()
{
	std::unique_lock<std::mutex> lock(s_worker_thread_mutex);

	if (s_worker_thread.joinable())
		return;

	s_worker_thread_running = true;
	s_worker_thread = std::thread(WorkerThreadEntryPoint);
}

void GSTextureReplacements::StopWorkerThread()
{
	{
		std::unique_lock<std::mutex> lock(s_worker_thread_mutex);
		if (!s_worker_thread.joinable())
			return;

		s_worker_thread_running = false;
		s_worker_thread_cv.notify_one();
	}

	s_worker_thread.join();

	// clear out workery-things too
	CancelPendingLoadsAndDumps();
}

void GSTextureReplacements::QueueWorkerThreadItem(std::function<void()> fn, bool high_priority)
{
	pxAssert(s_worker_thread.joinable());

	std::unique_lock<std::mutex> lock(s_worker_thread_mutex);
	if (!high_priority)
	{
		// Low priority => throw on end.
		s_worker_thread_queue.emplace_back(std::move(fn), false);
	}
	else
	{
		auto iter = s_worker_thread_queue.rbegin();
		for (; iter != s_worker_thread_queue.rend(); ++iter)
		{
			// Found our first high priority item?
			if (iter->second)
			{
				// Insert after here!
				break;
			}
		}

		if (iter != s_worker_thread_queue.rend())
		{
			// Insert after the last high priority item. Remember base() points to the next element.
			s_worker_thread_queue.insert(iter.base(), std::make_pair(std::move(fn), true));
		}
		else
		{
			// All low-priority => insert at beginning.
			s_worker_thread_queue.emplace_front(std::move(fn), true);
		}
	}

	s_worker_thread_cv.notify_one();
}

void GSTextureReplacements::WorkerThreadEntryPoint()
{
	std::unique_lock<std::mutex> lock(s_worker_thread_mutex);
	while (s_worker_thread_running)
	{
		if (s_worker_thread_queue.empty())
		{
			s_worker_thread_cv.wait(lock);
			continue;
		}

		std::function<void()> fn = std::move(s_worker_thread_queue.front().first);
		s_worker_thread_queue.pop_front();
		lock.unlock();
		fn();
		lock.lock();
	}
}

void GSTextureReplacements::SyncWorkerThread()
{
	std::unique_lock<std::mutex> lock(s_worker_thread_mutex);
	if (!s_worker_thread.joinable())
		return;

	// not the most efficient by far, but it only gets called on config changes, so whatever
	for (;;)
	{
		if (s_worker_thread_queue.empty())
			break;

		lock.unlock();
		std::this_thread::sleep_for(std::chrono::milliseconds(1));
		lock.lock();
	}
}

void GSTextureReplacements::CancelPendingLoadsAndDumps()
{
	std::unique_lock<std::mutex> lock(s_worker_thread_mutex);
	while (!s_worker_thread_queue.empty())
		s_worker_thread_queue.pop_back();
	s_async_loaded_textures.clear();
	s_pending_async_load_textures.clear();
}
