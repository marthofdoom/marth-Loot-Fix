#pragma once
#include <cstdint>

#define LOOTFIX_PLUGIN_NAME "marth Loot Fix"
#define LOOTFIX_PLUGIN_AUTHOR "marth"
#define LOOTFIX_VERSION_TEXT "1.0.0"
#ifdef LOOTFIX_DEV_SELFTEST
#undef LOOTFIX_VERSION_TEXT
#define LOOTFIX_VERSION_TEXT "1.0.0-dev-selftest"
#endif

namespace swl
{
	inline constexpr std::uint32_t kPluginVersion = 0x01000000;  // 1.0.0

	// The one game version every address in Seats.cpp was read from.
	// SFSE packs a version as major<<24 | minor<<16 | build<<4 | store, store 0 = Steam.
	inline constexpr std::uint16_t kGameVersion[4] = { 1, 16, 244, 0 };
	inline constexpr std::uint32_t kGameVersionPacked =
		(std::uint32_t{ kGameVersion[0] } << 24) | (std::uint32_t{ kGameVersion[1] } << 16) |
		(std::uint32_t{ kGameVersion[2] } << 4) | kGameVersion[3];
	static_assert(kGameVersionPacked == 0x01100F40);

	inline constexpr wchar_t kAddressLibraryFile[] = L"versionlib-1-16-244-0.bin";
}
