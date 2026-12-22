#pragma once
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace swl
{
	enum PoolIndex : std::uint32_t
	{
		kPool_CrimsonFleet,
		kPool_Mercenary,
		kPool_Varuun,
		kPool_Work,
		kPool_Default,
		kPoolCount
	};

	inline constexpr const char* kPoolKeys[kPoolCount] = { "sClothes_CrimsonFleet", "sClothes_Mercenary", "sClothes_Varuun", "sClothes_Work",
		"sClothes_Default" };

	// Data/SFSE/Plugins/marthLootFix.ini, read once at load. A missing file or key means the default
	// (Docs/PLAN-V1.md section 6). Read-only after SFSEPlugin_Load.
	struct Settings
	{
		bool                       enabled = true;
		bool                       takeAllTakesWornGear = true;
		bool                       giveClothes = true;
		bool                       logChecks = false;
		std::vector<std::uint32_t> pools[kPoolCount];
		std::vector<std::string>   rivalDlls;
		std::vector<std::string>   rivalPlugins;
	};

	Settings DefaultSettings();

	// Applies the keys found in `text` over `settings`. Unknown keys and bad values are reported in `problems`
	// (one line each) and leave the default in place.
	void ParseIni(std::string_view text, Settings& settings, std::vector<std::string>& problems);

	// "0x0016D50B, 22766D" -> ids. False when any part is not a hex number in 1..0xFFFFFFFF.
	bool ParseFormIds(std::string_view list, std::vector<std::uint32_t>& out);

	// "a.dll, b.dll" -> {"a.dll", "b.dll"}, blanks dropped.
	std::vector<std::string> SplitNames(std::string_view list);

	// Case-insensitive ASCII compare (file names).
	bool SameName(std::string_view a, std::string_view b);

	// True when an active line of a Plugins.txt names `plugin` ("*Name.esm").
	bool PluginsTxtHasActive(std::string_view text, std::string_view plugin);

	extern Settings g_settings;
}
