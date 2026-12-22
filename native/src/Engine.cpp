#include "Engine.h"

#include "Game.h"

namespace swl::engine
{
	Functions g;

	void Resolve(std::uintptr_t imageBase)
	{
		g.base = imageBase;
		const auto fn = [&](SeatIndex index) { return Address(imageBase, index); };
		g.wornCount = reinterpret_cast<WornCountFn>(fn(kFn_WornCount));
		g.applyWornVisibility = reinterpret_cast<ApplyWornVisibilityFn>(fn(kFn_ApplyWornVisibility));
		g.queue3DUpdate = reinterpret_cast<Queue3DUpdateFn>(fn(kFn_Queue3DUpdate));
		g.releaseRef = reinterpret_cast<ReleaseRefFn>(fn(kFn_ReleaseRef));
		g.resolveItemHandle = reinterpret_cast<ResolveItemHandleFn>(fn(kFn_ResolveItemHandle));
		g.makeItemHandle = reinterpret_cast<MakeItemHandleFn>(fn(kFn_MakeItemHandle));
		g.releaseItemHandle = reinterpret_cast<ReleaseItemHandleFn>(fn(kFn_ReleaseItemHandle));
		g.unequip = reinterpret_cast<UnequipFn>(fn(kFn_Unequip));
		g.equip = reinterpret_cast<EquipFn>(fn(kFn_Equip));
		g.writeLock = reinterpret_cast<LockFn>(fn(kFn_WriteLock));
		g.writeUnlock = reinterpret_cast<LockFn>(fn(kFn_WriteUnlock));
		g.makeItem = reinterpret_cast<MakeItemFn>(fn(kFn_MakeItem));
		g.addEntry = reinterpret_cast<AddEntryFn>(fn(kFn_AddEntry));
		g.destroyStacks = reinterpret_cast<DestroyStacksFn>(fn(kFn_DestroyStacks));
		g.inventoryChanged = reinterpret_cast<InventoryChangedFn>(fn(kFn_InventoryChanged));
		g.lookupForm = reinterpret_cast<LookupFormFn>(fn(kFn_LookupFormByID));
		g.lookupFile = reinterpret_cast<LookupFileFn>(fn(kFn_LookupFileByName));
		g.localToRuntime = reinterpret_cast<LocalToRuntimeFn>(fn(kFn_FileLocalToRuntimeId));
		g.addPerk = reinterpret_cast<AddPerkFn>(fn(kFn_AddPerk));
		g.findPerk = reinterpret_cast<FindPerkFn>(fn(kFn_FindPerk));
		g.equipManager = reinterpret_cast<void* const*>(fn(kData_EquipManager));
		g.handleRegistry = reinterpret_cast<void* const*>(fn(kData_HandleRegistry));
		g.dataHandler = reinterpret_cast<void* const*>(fn(kData_DataHandler));
		g.mainThreadId = reinterpret_cast<const std::uint32_t*>(fn(kData_EngineMainThread));
		g.frameCounter = reinterpret_cast<const std::uint32_t*>(fn(kData_EngineFrame));
		g.saveLoadManager = reinterpret_cast<void* const*>(fn(kData_SaveLoadManager));
	}

	InventoryLock::InventoryLock(void* actor) :
		lock_(static_cast<std::uint8_t*>(actor) + game::kRefr_InvLock)
	{
		g.writeLock(lock_);
	}

	InventoryLock::~InventoryLock() { Unlock(); }

	void InventoryLock::Unlock()
	{
		if (lock_) {
			g.writeUnlock(lock_);
			lock_ = nullptr;
		}
	}
}
