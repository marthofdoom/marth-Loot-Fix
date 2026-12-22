#pragma once
#include "Seats.h"

#include <cstdint>

// Engine functions and globals, resolved from the verified seat table once at load (Docs/PLAN-V1.md section 4).
// Signatures are the ones the engine's own callers use; the call sites are named next to each.
namespace swl::engine
{
	struct ObjectPair  // {object, instance}: the first 16 bytes of an inventory entry (0xB6717A passes the entry itself)
	{
		void* object;
		void* instance;
	};

	// (ref, keyword, false, true, nullptr): as the mask function calls it at 0x18E5C06
	using WornCountFn = std::uint32_t (*)(void* ref, void* keyword, bool, bool, void*);
	using ApplyWornVisibilityFn = void (*)(void* actor);
	using Queue3DUpdateFn = void (*)(void** actor);  // 0x19A23DC
	using ReleaseRefFn = void (*)(void* ref);        // 0x19A23EC
	// (registry, &handle, &&&entry): 0xB8972B
	using ResolveItemHandleFn = bool (*)(void* registry, const std::uint32_t* handle, void* out);
	// The stack handle of entry `index` of the list whose owner handle is `owner` (list + 0x38), referenced: found in
	// the registry (count + 1) or made. The per-entry removal step calls it so, under the list's lock (0xB8F598).
	using MakeItemHandleFn = void (*)(std::uint32_t* out, std::uint32_t owner, std::uint32_t index);
	// (registry, &handle): drops that reference (0xB8F690, after the removal).
	using ReleaseItemHandleFn = void (*)(void* registry, const std::uint32_t* handle);
	// Unequip, id 101951 (0x19A2780). Its worker 0x19A66B0 is what the console's UnequipItem calls (0xC3C3DA).
	// (manager, actor, &pair, slot, queue, 0, 1, 0, nullptr), as the equip toggle calls it at 0x19A38BD and
	// TESObjectREFR::RemoveItem's per-entry step at 0xB67191 (it takes a worn piece off when its whole stack leaves).
	// queue = 1 may hand the job to the AI process (0x19A6810); 0 does it now. The sixth, when set, runs 0x19A8720 on
	// the unworn entries of the pair afterwards (0x19A2905); INFERRED: it clears their "cannot be unequipped" flag 0x8.
	using UnequipFn = bool (*)(void* manager, void* actor, const ObjectPair* pair, void* slot, bool queue, bool clearMark, bool, bool, void*);
	// Equip, id 101949 (0x19A20C0). Its worker 0x19A47D0 is what the console's EquipItem calls (0xC3BB58), with the same
	// argument block. (manager, actor, &pair, slot, queue, preventRemoval, 1, 0, preventRemoval): Actor::RemoveItem
	// equips a living actor's next weapon with (.., queue, 0, 1, 0, 0) at 0x19481DC. preventRemoval must stay 0: 1 marks
	// the piece "cannot be unequipped" (0x19A2457, 0x19A7E00) and skips the "may equip" test (0x19A21DD).
	using EquipFn = bool (*)(void* manager, void* actor, const ObjectPair* pair, void* slot, bool queue, bool preventRemoval, bool, bool, bool);
	using LockFn = void (*)(void* lock);  // write lock (recursive for the owner thread) and its unlock
	// (out, owner, form, extra, count): 0x6432DA
	using MakeItemFn = void* (*)(void* out, void* owner, void* form, void* extra, std::uint32_t count);
	using AddEntryFn = void (*)(void* list, void* item, bool, bool);  // (list, &item, 0, 1): 0x18DA7EC
	using DestroyStacksFn = void (*)(void* stacks, bool);             // (&item.stacks, 1): 0x18DA886
	using InventoryChangedFn = void (*)(void* actor);                 // after the unlock: 0x18DA85F
	using LookupFormFn = void* (*)(std::uint32_t id);
	using LookupFileFn = void* (*)(void* dataHandler, const char* name);  // Game.GetFormFromFile: 0x200A5DC
	using LocalToRuntimeFn = void (*)(void* file, std::uint32_t* id);      // 0x200A5FB
	using AddPerkFn = void (*)(void* actor, void* perk, std::uint8_t, std::uint8_t, bool);  // (actor, perk, 0, 5, 1): 0x1FC490D
	using FindPerkFn = void* (*)(void* actor, void* perk);  // Actor.HasPerk: 0x1FC4A16

	struct Functions
	{
		std::uintptr_t        base = 0;
		WornCountFn           wornCount = nullptr;
		ApplyWornVisibilityFn applyWornVisibility = nullptr;
		Queue3DUpdateFn       queue3DUpdate = nullptr;
		ReleaseRefFn          releaseRef = nullptr;
		ResolveItemHandleFn   resolveItemHandle = nullptr;
		MakeItemHandleFn      makeItemHandle = nullptr;
		ReleaseItemHandleFn   releaseItemHandle = nullptr;
		UnequipFn             unequip = nullptr;
		EquipFn               equip = nullptr;
		LockFn                writeLock = nullptr;
		LockFn                writeUnlock = nullptr;
		MakeItemFn            makeItem = nullptr;
		AddEntryFn            addEntry = nullptr;
		DestroyStacksFn       destroyStacks = nullptr;
		InventoryChangedFn    inventoryChanged = nullptr;
		LookupFormFn          lookupForm = nullptr;
		LookupFileFn          lookupFile = nullptr;
		LocalToRuntimeFn      localToRuntime = nullptr;
		AddPerkFn             addPerk = nullptr;
		FindPerkFn            findPerk = nullptr;

		void* const* equipManager = nullptr;
		void* const* handleRegistry = nullptr;
		void* const* dataHandler = nullptr;

		// Read by the frame seat S10 (Docs/PLAN-THREADING.md 1.2): the id startup stores once on the thread that then
		// runs the main loop, and the counter the main-loop pass increments once per finished pass.
		const std::uint32_t* mainThreadId = nullptr;
		const std::uint32_t* frameCounter = nullptr;
		// The save/load manager (LoadWatch.h): read by S10 only, on the main thread.
		void* const* saveLoadManager = nullptr;
	};

	extern Functions g;

	void Resolve(std::uintptr_t imageBase);

	// The address held in a verified global slot.
	inline void* const* Slot(SeatIndex index) { return reinterpret_cast<void* const*>(Address(g.base, index)); }

	// The actor's inventory write lock (actor + 0xA8), held for the lifetime of this object.
	class InventoryLock
	{
	public:
		explicit InventoryLock(void* actor);
		~InventoryLock();
		InventoryLock(const InventoryLock&) = delete;
		InventoryLock& operator=(const InventoryLock&) = delete;
		void Unlock();

	private:
		void* lock_;
	};
}
