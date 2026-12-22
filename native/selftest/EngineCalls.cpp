#include "SelfTest_internal.h"

#include "Eligible.h"
#include "Engine.h"
#include "Seats.h"

#include <Windows.h>

#include <cstdarg>
#include <cstdio>

namespace swl::selftest
{
	namespace
	{
		using ExecuteConsoleLineFn = void (*)(void* console, const char* format, ...);
		struct RefFunctor;
		using LookupRefHandleFn = void (*)(void* registry, std::uint32_t handle, RefFunctor* functor);
		using LootableCountFn = std::uint32_t (*)(const void* entry, const std::uint32_t* ownerHandle);
		using EntryTestFn = bool (*)(const void* entry);
		using RemoveItemFn = std::uint32_t* (*)(void* actor, std::uint32_t* outHandle, void* request);

		struct Calls
		{
			ExecuteConsoleLineFn  execute = nullptr;
			LookupRefHandleFn     lookupRef = nullptr;
			LootableCountFn       lootableCount = nullptr;
			EntryTestFn           shownInUI = nullptr;
			EntryTestFn           questItem = nullptr;
			RemoveItemFn          removeItem = nullptr;  // Actor::RemoveItem at its entry: the S9 patch runs first
			void* const*          console = nullptr;
			void* const*          refRegistry = nullptr;
			const std::uint32_t*  lastCount = nullptr;
			std::uint32_t* const* lastHandles = nullptr;
			const std::uint32_t*  mainThread = nullptr;   // the engine's main thread id (0x5E71700)
			const std::uint32_t*  engineFrame = nullptr;  // the main loop's frame counter (0x58D5870)
			const std::uint32_t*  drainOwner = nullptr;   // owner of the deferred-command drain lock (0x5F43DC8)
			const std::uint8_t*   killDefers = nullptr;   // 0x58D585E
			const std::uint32_t*  playerHandle = nullptr;
			const volatile std::uint64_t* consoleQueued = nullptr;  // 0x591DC20: lines published by the executor
			const volatile std::uint64_t* consoleDone = nullptr;    // 0x591DC40: lines the drain ran to the end
			const float*          timeScaleGround = nullptr;  // fCalendarTimeScaleGround's value (0x5EA64E0)
			const char*           myGames = nullptr;          // char[0x104] (0x5FD4260)
			const char* const*    localSavePath = nullptr;    // sLocalSavePath's value (0x5904168)
			void* const*          planetContent = nullptr;    // BGSPlanetContentManager* (0x61E1D80)
			void* const*          planetState = nullptr;      // planet state (0x5FD9C30)
		};
		Calls g_calls;

		// LookupRefHandle calls vtable[2](functor, object, handle) under the registry's lock (0x28CCCB2). Slots 0 and 1
		// are never called there; they point at a function that does nothing.
		struct RefResult
		{
			bool          found = false;
			std::uint32_t id = 0;
			std::uint8_t  type = 0;
		};
		struct RefFunctor
		{
			void* const* vtable;
			RefResult*   out;
		};
		void Unused(RefFunctor*) {}
		// Under the registry's lock: no engine call, no lock, no allocation. The engine's own functor (0x2B7070) accepts
		// the object when its handle matches and its reference count (low 21 bits of +8) is not 0.
		void Accept(RefFunctor* self, void* object, std::uint32_t handle)
		{
			if (!object || game::At<std::uint32_t>(object, kRefr_Handle) != handle ||
			    (game::At<std::uint64_t>(object, game::kRefr_RefCount) & 0x1FFFFF) == 0) {
				return;
			}
			self->out->found = true;
			self->out->id = game::FormId(object);
			self->out->type = game::FormType(object);
		}
		void* const kFunctorTable[3] = { reinterpret_cast<void*>(&Unused), reinterpret_cast<void*>(&Unused), reinterpret_cast<void*>(&Accept) };

		// Same request layout as the strip's (Strip.cpp) and quick loot's (0x147D363 to 0x147D39B).
		struct RemoveRequest
		{
			void*         object = nullptr;
			void*         instance = nullptr;
			void*         extra = nullptr;
			std::uint32_t handle = game::kNoHandle;
			std::uint32_t count = 0;
			std::uint32_t reason = 0;
			std::uint32_t pad = 0;
			void*         destination = nullptr;
			void*         dropAt = nullptr;
			void*         dropRotation = nullptr;
		};
		static_assert(offsetof(RemoveRequest, handle) == game::kRemove_Handle && offsetof(RemoveRequest, count) == game::kRemove_Count &&
		              offsetof(RemoveRequest, reason) == 0x20 && offsetof(RemoveRequest, destination) == game::kRemove_Destination &&
		              sizeof(RemoveRequest) == 0x40);

		std::uint32_t BitsOf(void* armor)
		{
			const auto has = [&](void* keyword) { return keyword && game::HasKeyword(armor, game::kArmor_Keywords, keyword); };
			return (has(g_refs.suit) ? game::kMask_Suit : 0u) | (has(g_refs.helmet) ? game::kMask_Helmet : 0u) |
			       (has(g_refs.pack) ? game::kMask_Pack : 0u) | (has(g_refs.body) ? game::kMask_Body : 0u) |
			       (has(g_refs.head) ? game::kMask_Head : 0u);
		}
	}

	void ResolveEngine(std::uintptr_t base)
	{
		const auto at = [&](StIndex i) { return base + kStSeats[i].At(); };
		g_calls.execute = reinterpret_cast<ExecuteConsoleLineFn>(at(kSt_ExecuteConsoleLine));
		g_calls.lookupRef = reinterpret_cast<LookupRefHandleFn>(at(kSt_LookupRefHandle));
		g_calls.lootableCount = reinterpret_cast<LootableCountFn>(at(kSt_LootableCount));
		g_calls.shownInUI = reinterpret_cast<EntryTestFn>(at(kSt_IsItemShownInUI));
		g_calls.questItem = reinterpret_cast<EntryTestFn>(at(kSt_IsQuestItem));
		g_calls.removeItem = reinterpret_cast<RemoveItemFn>(Address(base, kSeat_S9));
		g_calls.console = reinterpret_cast<void* const*>(at(kSt_ConsoleObject));
		g_calls.refRegistry = reinterpret_cast<void* const*>(at(kSt_RefHandleRegistry));
		g_calls.lastCount = reinterpret_cast<const std::uint32_t*>(at(kSt_LastCreatedCount));
		g_calls.lastHandles = reinterpret_cast<std::uint32_t* const*>(at(kSt_LastCreatedHandles));
		g_calls.mainThread = reinterpret_cast<const std::uint32_t*>(Address(base, kData_EngineMainThread));
		g_calls.engineFrame = reinterpret_cast<const std::uint32_t*>(Address(base, kData_EngineFrame));
		g_calls.drainOwner = reinterpret_cast<const std::uint32_t*>(at(kSt_DrainOwner));
		g_calls.killDefers = reinterpret_cast<const std::uint8_t*>(at(kSt_KillDefers));
		g_calls.playerHandle = reinterpret_cast<const std::uint32_t*>(at(kSt_PlayerHandle));
		g_calls.consoleQueued = reinterpret_cast<const volatile std::uint64_t*>(at(kSt_ConsoleQueued));
		g_calls.consoleDone = reinterpret_cast<const volatile std::uint64_t*>(at(kSt_ConsoleDone));
		g_calls.timeScaleGround = reinterpret_cast<const float*>(at(kSt_TimeScaleGround));
		g_calls.myGames = reinterpret_cast<const char*>(at(kSt_MyGamesFolder));
		g_calls.localSavePath = reinterpret_cast<const char* const*>(at(kSt_LocalSavePath));
		g_calls.planetContent = reinterpret_cast<void* const*>(at(kSt_PlanetContentManager));
		g_calls.planetState = reinterpret_cast<void* const*>(at(kSt_PlanetState));
	}

	void Console(const char* format, ...)
	{
		char    line[256];
		va_list arguments;
		va_start(arguments, format);
		std::vsnprintf(line, sizeof(line), format, arguments);
		va_end(arguments);
		if (!OnMainThread()) {
			Out("CMD refused, not on the main thread: %s", line);
			return;
		}
		Out("CMD %s", line);
		g_calls.execute(*g_calls.console, "%s", line);  // the line itself is never the format (3.2)
	}

	bool ResolveRef(std::uint32_t handle, std::uint32_t& id, std::uint8_t& type)
	{
		void* const registry = *g_calls.refRegistry;
		if (!registry || handle == 0) {
			return false;
		}
		RefResult  result;
		RefFunctor functor{ kFunctorTable, &result };
		g_calls.lookupRef(registry, handle, &functor);
		id = result.id;
		type = result.type;
		return result.found;
	}

	std::vector<std::uint32_t> LastCreated()
	{
		constexpr std::uint32_t kMost = 256;  // a guard only: one placeatme of 1 makes one
		const std::uint32_t     count = *g_calls.lastCount;
		const std::uint32_t*    handles = *g_calls.lastHandles;
		std::vector<std::uint32_t> list;
		for (std::uint32_t i = 0; handles && i < count && i < kMost; ++i) {
			list.push_back(handles[i]);
		}
		if (count > kMost) {
			list.push_back(0);  // never equal to a list read before, never resolves
		}
		return list;
	}

	bool OnMainThread()
	{
		const std::uint32_t main = *g_calls.mainThread;
		return main != 0 && GetCurrentThreadId() == main;
	}
	std::uint32_t EngineMainThread() { return *g_calls.mainThread; }
	std::uint32_t EngineFrame() { return *g_calls.engineFrame; }
	bool          KillQueues() { return *g_calls.killDefers != 0 && *g_calls.drainOwner != GetCurrentThreadId(); }
	std::uint32_t DrainOwner() { return *g_calls.drainOwner; }
	bool          KillDefersFlag() { return *g_calls.killDefers != 0; }
	std::uint32_t PlayerHandleGlobal() { return *g_calls.playerHandle; }

	std::uint64_t ConsolePending()
	{
		// As 0x185F780 and 0x1EA3130 test the queue: published minus run, both modulo 2^63.
		constexpr std::uint64_t kMask = 0x7FFFFFFFFFFFFFFFull;
		const std::uint64_t     done = *g_calls.consoleDone & kMask;
		const std::uint64_t     queued = *g_calls.consoleQueued & kMask;
		return (queued - done) & kMask;
	}

	std::uint32_t CellIdOf(const void* actor)
	{
		const void* const cell = actor ? game::Ptr(actor, game::kRefr_ParentCell) : nullptr;
		return cell ? game::At<std::uint32_t>(cell, game::kForm_Id) : 0;
	}

	bool ReadTimescale(float& value)
	{
		void* const global = engine::g.lookupForm(kGlobal_TimeScale);
		if (!global || game::FormType(global) != kType_Global) {
			return false;
		}
		value = game::At<float>(global, kGlobal_Value);
		return true;
	}

	float TimescaleGround() { return *g_calls.timeScaleGround; }

	std::string SaveFolder()
	{
		if (!g_calls.myGames || !g_calls.localSavePath || !*g_calls.localSavePath) {
			return {};
		}
		const std::size_t length = strnlen(g_calls.myGames, 0x104);
		if (length == 0 || length == 0x104) {
			return {};
		}
		return std::string(g_calls.myGames, length) + std::string(*g_calls.localSavePath, strnlen(*g_calls.localSavePath, 0x104));
	}

	PlanetLocks ReadPlanetLocks()
	{
		PlanetLocks out{};
		const auto u32 = [](const void* object, std::size_t offset) {
			return *reinterpret_cast<const volatile std::uint32_t*>(static_cast<const std::uint8_t*>(object) + offset);
		};
		if (const void* pcm = g_calls.planetContent ? *g_calls.planetContent : nullptr) {
			out.havePcm = true;
			out.queued = u32(pcm, kPcm_Queued);
			out.waitingLoad = u32(pcm, kPcm_WaitingLoad);
		}
		if (const void* planet = g_calls.planetState ? *g_calls.planetState : nullptr) {
			out.havePlanet = true;
			out.lockOwner = u32(planet, kPlanet_LockOwner);
			out.lockWord = u32(planet, kPlanet_LockWord);
		}
		return out;
	}

	bool Disabled(const void* ref) { return (game::At<std::uint32_t>(ref, kForm_Flags) & kFormFlag_Disabled) != 0; }
	void*         Player() { return g_refs.player ? *g_refs.player : nullptr; }

	bool PlayerInWorld()
	{
		void* const player = Player();
		return player && game::Ptr(player, game::kActor_Process) && game::Ptr(player, game::kRefr_ParentCell);
	}

	std::uint32_t LifeOf(const void* actor) { return game::LifeState(game::At<std::uint32_t>(actor, game::kActor_State)); }

	std::uint32_t CacheOf(void* actor)
	{
		const std::uint32_t* cache = game::MaskCache(actor);
		return cache ? game::ReadMask(cache) : 0;
	}

	bool HasProcess(const void* actor) { return game::Ptr(actor, game::kActor_Process) != nullptr; }

	Snapshot Snap(void* actor, bool listing)
	{
		using namespace game;
		Snapshot s;
		s.life = LifeOf(actor);
		s.process = HasProcess(actor);
		s.cache = CacheOf(actor);
		engine::InventoryLock lock(actor);  // recursive, as the mod uses it
		void* const           list = Ptr(actor, kRefr_Inventory);
		if (!list) {
			return s;
		}
		s.ok = true;
		const std::uint32_t owner = At<std::uint32_t>(actor, kRefr_Handle);
		const std::uint32_t count = At<std::uint32_t>(list, kList_Count);
		auto* const         items = static_cast<std::uint8_t*>(Ptr(list, kList_Items));
		for (std::uint32_t i = 0; items && i < count; ++i) {
			const std::uint8_t* entry = items + std::size_t{ i } * kEntry_Size;
			void* const         form = Ptr(entry, kEntry_Object);
			if (!form) {
				continue;
			}
			Item it;
			it.form = FormId(form);
			it.type = FormType(form);
			it.object = form;
			it.instance = Ptr(entry, kEntry_Instance);
			it.total = StackTotal(entry);
			it.stacks = At<std::uint32_t>(entry, kEntry_StackCount);
			it.worn = At<std::uint32_t>(entry, kEntry_Flags) & 7;
			it.bits = it.type == kType_Armor ? BitsOf(form) : 0;
			if (listing) {
				it.lootable = g_calls.lootableCount(entry, &owner);
				it.listed = g_calls.shownInUI(entry) && it.lootable > 0 && !g_calls.questItem(entry);
			}
			s.items.push_back(it);
		}
		return s;
	}

	std::uint32_t CarriedOf(const Snapshot& s, std::uint32_t form)
	{
		std::uint32_t total = 0;
		for (const Item& it : s.items) {
			total += it.form == form ? it.total : 0;
		}
		return total;
	}

	const Item* WornWith(const Snapshot& s, std::uint32_t bit)
	{
		for (const Item& it : s.items) {
			if (it.type == game::kType_Armor && it.worn && (it.bits & bit)) {
				return &it;
			}
		}
		return nullptr;
	}

	std::uint32_t PlayerCount(std::uint32_t form)
	{
		void* const player = Player();
		if (!player) {
			return 0;
		}
		const Snapshot s = Snap(player, false);
		return CarriedOf(s, form);
	}

	const char* TakeName(Take t)
	{
		switch (t) {
		case Take::Taken: return "taken";
		case Take::NoEntry: return "no entry";
		case Take::NotListed: return "not listed";
		case Take::NoHandle: return "no stack handle";
		}
		return "?";
	}

	Take TakeItem(void* actor, std::uint32_t form, void* destination, std::uint32_t& count)
	{
		using namespace game;
		count = 0;
		engine::InventoryLock lock(actor);
		void* const           list = Ptr(actor, kRefr_Inventory);
		if (!list) {
			return Take::NoEntry;
		}
		const std::uint32_t n = At<std::uint32_t>(list, kList_Count);
		auto* const         items = static_cast<std::uint8_t*>(Ptr(list, kList_Items));
		std::uint32_t       index = n;
		for (std::uint32_t pass = 0; pass < 2 && index == n; ++pass) {
			for (std::uint32_t i = 0; items && i < n; ++i) {
				const std::uint8_t* entry = items + std::size_t{ i } * kEntry_Size;
				void* const         object = Ptr(entry, kEntry_Object);
				if (object && FormId(object) == form && (pass == 1 || IsWorn(entry))) {
					index = i;
					break;
				}
			}
		}
		if (index == n) {
			return Take::NoEntry;
		}
		const std::uint8_t* entry = items + std::size_t{ index } * kEntry_Size;
		const std::uint32_t owner = At<std::uint32_t>(actor, kRefr_Handle);
		const std::uint32_t lootable = g_calls.lootableCount(entry, &owner);
		if (!g_calls.shownInUI(entry) || lootable == 0 || g_calls.questItem(entry)) {
			return Take::NotListed;
		}
		std::uint32_t handle = kNoHandle;
		engine::g.makeItemHandle(&handle, At<std::uint32_t>(list, kList_OwnerHandle), index);
		if (handle == kNoHandle) {
			return Take::NoHandle;
		}
		RemoveRequest request;
		request.object = Ptr(entry, kEntry_Object);  // not null (0xB666C1)
		request.instance = Ptr(entry, kEntry_Instance);
		request.handle = handle;
		request.count = lootable;
		request.reason = kReason_QuickLoot;
		request.destination = destination;
		AddRef(request.instance);  // borrowed by the request, as Strip.cpp does
		void* const instance = request.instance;
		std::uint32_t outHandle = kNoHandle;
		g_calls.removeItem(actor, &outHandle, &request);  // the entry pointer is not used after this
		if (void* const registry = *engine::g.handleRegistry; registry) {
			engine::g.releaseItemHandle(registry, &handle);
		}
		Release(instance);
		count = lootable;
		return Take::Taken;
	}
}
