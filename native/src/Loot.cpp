#include "Loot.h"

#include "Eligible.h"
#include "Engine.h"
#include "Events.h"
#include "Game.h"
#include "LootSearch.h"
#include "Settings.h"

#include <Windows.h>

#include <atomic>
#ifdef LOOTFIX_DEV_SELFTEST
#include "SelfTest.h"

#include <intrin.h>
#endif

namespace swl::loot
{
	IsArmorRackFn g_isArmorRack = nullptr;
	TakeAllItemFn g_takeAllItem = nullptr;
	RemoveItemFn  g_removeItem = nullptr;

	namespace
	{
		// The thread inside the container menu's Take All while bTakeAllTakesWornGear=0, else 0. S6 runs on the main
		// thread; S1 compares its own thread id, so a HUD thread building a list at the same time is not affected.
		std::atomic<DWORD> g_skipWornThread{ 0 };

		// Under the inventory lock: find the worn entry that leaves and copy its {object, instance} (instance
		// referenced). Then, with the lock released, unequip: the unequip takes that lock itself (0x19A2853) and its
		// worker goes on to the 3D rebuild requests and event dispatch, which must not run under a lock we hold.
		// (The quick-loot route still holds its own lock around RemoveItem; that is the engine's choice, not ours.)
		bool FindLeaving(void* actor, void* request, engine::ObjectPair& pair)
		{
			using namespace game;
			engine::InventoryLock lock(actor);  // recursive: the quick-loot route already holds it
			void* const           list = Ptr(actor, kRefr_Inventory);
			if (!list) {
				return false;
			}

			const void*         resolved = nullptr;
			const std::uint32_t handle = At<std::uint32_t>(request, kRemove_Handle);
			void* const         registry = *engine::g.handleRegistry;
			if (handle != kNoHandle && registry) {
				void* entry = nullptr;
				void* inner = &entry;
				void* outer = &inner;  // the resolver writes through three levels (0xB84A2F)
				if (engine::g.resolveItemHandle(registry, &handle, &outer)) {
					resolved = entry;
				}
			}

			const void* const leaving = FindLeavingWorn(list, request, resolved);
			if (!leaving) {
				return false;
			}
			pair = { Ptr(leaving, kEntry_Object), Ptr(leaving, kEntry_Instance) };
			AddRef(pair.instance);
			return true;
		}

		void UnequipIfLeaving(void* actor, void* request)
		{
			using namespace game;
			engine::ObjectPair pair{};
			if (!FindLeaving(actor, request, pair)) {
				return;
			}
			// As the equip toggle (0x19A38BD) and TESObjectREFR::RemoveItem (0xB67191) take a worn piece off: now, not
			// handed to the AI process (a body has none that runs).
			engine::g.unequip(*engine::g.equipManager, actor, &pair, nullptr, false, false, true, false, nullptr);
			Release(pair.instance);

			void* const        destination = Ptr(request, kRemove_Destination);
			void* const        player = *g_refs.player;
			const std::uint32_t by = destination && destination == player              ? 1u :
			                         destination && FormType(destination) == kType_Actor ? 2u :
			                                                                               0u;
			events::Push(events::Kind::Unequip, FormId(actor), FormId(pair.object), by);
		}
	}

	bool CountsWorn(void* actor)
	{
		if (g_isArmorRack(actor)) {
			return true;
		}
		if (g_settings.logChecks && IsOtherActor(actor)) {
			events::Push(events::Kind::Life, game::FormId(actor), game::LifeState(game::At<std::uint32_t>(actor, game::kActor_State)), 0);
		}
		if (g_skipWornThread.load(std::memory_order_relaxed) == GetCurrentThreadId()) {
			return false;
		}
		return Eligible(actor);
	}

	std::uint32_t TakeAllItem(void* list, void* cursor, void* context)
	{
		if (g_settings.takeAllTakesWornGear) {
			return g_takeAllItem(list, cursor, context);
		}
		g_skipWornThread.store(GetCurrentThreadId(), std::memory_order_relaxed);
		const std::uint32_t result = g_takeAllItem(list, cursor, context);
		g_skipWornThread.store(0, std::memory_order_relaxed);
		return result;
	}

	std::uint32_t* RemoveItem(void* actor, std::uint32_t* outHandle, void* request)
	{
		if (request && Eligible(actor)) {
			void* const object = game::Ptr(request, game::kRemove_Object);
			if (object && game::FormType(object) == game::kType_Armor) {
#ifdef LOOTFIX_DEV_SELFTEST
				selftest::NoteRemoveCall(actor, request, reinterpret_cast<std::uintptr_t>(_ReturnAddress()));
#endif
				UnequipIfLeaving(actor, request);
			}
		}
		return g_removeItem(actor, outHandle, request);
	}
}
