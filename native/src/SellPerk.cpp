#include "SellPerk.h"

#include "Eligible.h"
#include "Engine.h"
#include "Game.h"
#include "Log.h"

namespace swl::sellperk
{
	namespace
	{
		void*         g_perk = nullptr;
		constexpr std::uint32_t kSettleFrames = 600;  // about ten seconds
		std::uint32_t           g_frames = 0;          // frames in a row with the player in the world

		void* LoadedFile(const char* name)
		{
			void* const dataHandler = *engine::g.dataHandler;
			void* const file = dataHandler ? engine::g.lookupFile(dataHandler, name) : nullptr;
			return file && game::At<std::uint8_t>(file, game::kFile_CompileIndex) != 0xFF ? file : nullptr;
		}
	}

	bool IsPluginLoaded(const char* name) { return LoadedFile(name) != nullptr; }

	void Resolve()
	{
		g_perk = nullptr;
		g_frames = 0;
		void* const file = LoadedFile(kPluginFile);
		if (!file) {
			log::Line("sell price: %s is not loaded, the perk part is off", kPluginFile);
			return;
		}
		std::uint32_t id = kPerkLocalId;
		engine::g.localToRuntime(file, &id);  // handles full, medium and light files
		void* const form = engine::g.lookupForm(id);
		if (!form || game::FormType(form) != game::kType_Perk) {
			log::Line("!!!! sell price: %s is loaded but %08X is not a perk; the perk part is off", kPluginFile, id);
			return;
		}
		g_perk = form;
		log::Line("sell price: %s is loaded, perk %08X will be given to the player", kPluginFile, id);
	}

	// The player is in the world when it has a process and a parent cell (+0xB0, read by ObjectReference.GetParentCell,
	// 0x208B990). At the main menu and while a save loads that is not so for long, so the perk is looked at only after
	// the player has been in the world for kSettleFrames frames in a row, then every kSettleFrames frames.
	void OnFrame()
	{
		if (!g_perk) {
			return;
		}
		void* const player = *g_refs.player;
		const bool  inWorld = player && game::Ptr(player, game::kActor_Process) && game::Ptr(player, game::kRefr_ParentCell);
		if (!inWorld) {
			g_frames = 0;  // not in a game, or a load is under way: start counting again
			return;
		}
		if (++g_frames < kSettleFrames) {
			return;
		}
		g_frames = 0;
		if (engine::g.findPerk(player, g_perk)) {
			return;
		}
		engine::g.addPerk(player, g_perk, 0, 5, true);  // as the Actor.AddPerk native passes them (0x1FC48FC)
		log::Line("sell price: perk %08X added to the player (%s)", game::FormId(g_perk), engine::g.findPerk(player, g_perk) ? "done" : "NOT FOUND AFTER ADD");
	}
}
