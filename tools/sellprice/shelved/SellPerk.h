#pragma once
#include <cstdint>

// The optional sell-price plugin (Docs/PLAN-V1.md 3.9, Docs/PLAN-SELL-PRICE.md): when marthLootFix-SellPrice.esm is
// loaded, its perk (local form id 0x000800) is given to the player if the player lacks it.
namespace swl::sellperk
{
	inline constexpr char          kPluginFile[] = "marthLootFix-SellPrice.esm";
	inline constexpr std::uint32_t kPerkLocalId = 0x000800;

	// Is a plugin file loaded? As Game.IsPluginInstalled does (0x200E5B0). False when there is no data handler.
	bool IsPluginLoaded(const char* name);

	// After data load, main thread. As Game.GetFormFromFile does (0x200A5A0). Logs one line.
	void Resolve();

	// Main thread, every engine frame (the frame seat S10): once the player has been in the world for about ten seconds, and every ten seconds
	// after that, adds the perk to the player when it is missing. Never while there is no parent cell (menu, loading).
	void OnFrame();
}
