#include "Probes.h"

#include "ProbeGame.h"
#include "RateLimit.h"

#include <Windows.h>

#include <iterator>

// Hot path rules for everything below SwlObserve and SwlItemOwner: read game memory only, no engine
// calls, no locks, no allocation, no file writes. Results go into g_ring; Report.cpp writes them out.

extern "C"
{
	std::uint64_t g_swlNext[swl::kStubSeatCount]{};
	void* (*g_swlOriginalItemOwner)(void*) = nullptr;
}

namespace swl
{
	Ring<kRingCapacity> g_ring;
	SeatCounters        g_counters[kCounterCount];

	namespace
	{
		using game::At;

		ImageView                  g_image;
		RepeatFilter<8192>         g_repeats;
		PerSecondCap               g_caps[kHookSeatCount];
		std::atomic<std::uint32_t> g_loadCount{ 0 };

		// Dead actors seen so far, so they can be read again after a load.
		constexpr std::uint32_t    kTracked = 256;
		std::atomic<std::uint32_t> g_tracked[kTracked]{};

		// What this thread was last asked about, so the S1 seat can name the item and the container.
		struct Current
		{
			const void*   item;
			std::uint32_t handle;
			std::uint32_t caller;
			const void*   ownerItem;
			std::uint32_t owner;
			std::uint32_t ownerType;
		};
		thread_local Current t_current{};

		std::uint32_t Now() { return static_cast<std::uint32_t>(GetTickCount64()); }

		std::uint32_t ToRva(std::uint64_t address)
		{
			const std::uint64_t rva = address - reinterpret_cast<std::uint64_t>(g_image.base);
			return rva < g_image.size ? static_cast<std::uint32_t>(rva) : 0;
		}

		std::uint32_t ReturnAddressAt(std::uint64_t rsp) { return ToRva(At<std::uint64_t>(reinterpret_cast<const void*>(rsp), 0)); }

		const void* Pointer(std::uint64_t value) { return reinterpret_cast<const void*>(value); }

		const void* Player() { return At<const void*>(g_image.base, kSeats[kCheck_PlayerPointer].rva); }

		bool IsActor(const void* form) { return form && At<std::uint8_t>(form, game::kForm_Type) == game::kType_Actor; }

		std::uint32_t Life(const void* actor) { return game::LifeState(At<std::uint32_t>(actor, game::kActor_State)); }

		std::uint32_t CachedMask(const void* actor)
		{
			const void* process = At<const void*>(actor, game::kActor_Process);
			const void* second = process ? At<const void*>(process, game::kProcess_Second) : nullptr;
			return second ? At<std::uint32_t>(second, game::kSecond_WornMask) : Event::kNoMask;
		}

		void SetActor(Event& event, const void* actor)
		{
			const void* base = At<const void*>(actor, game::kRefr_Base);
			event.actor = At<std::uint32_t>(actor, game::kForm_RefId);
			event.base = base ? At<std::uint32_t>(base, game::kForm_RefId) : 0;
			event.state = At<std::uint32_t>(actor, game::kActor_State);
			event.mask = CachedMask(actor);
			event.lock = At<std::uint32_t>(actor, game::kRefr_InvLock);
		}

		void SetItem(Event& event, const void* object)
		{
			if (object) {
				event.item = At<std::uint32_t>(object, game::kForm_RefId);
				event.itemType = At<std::uint8_t>(object, game::kForm_Type);
			}
		}

		void Track(const void* actor)
		{
			const std::uint32_t id = At<std::uint32_t>(actor, game::kForm_RefId);
			for (std::uint32_t i = 0; id != 0 && i < 8; ++i) {
				auto&         slot = g_tracked[(id * 2654435761u + i) % kTracked];
				std::uint32_t seen = slot.load(std::memory_order_relaxed);
				if (seen == id || (seen == 0 && slot.compare_exchange_strong(seen, id, std::memory_order_relaxed)) || seen == id) {
					return;
				}
			}
		}

		template <class... Parts>
		bool Fresh(std::uint32_t seat, std::uint32_t windowMs, Parts... parts)
		{
			std::uint64_t key = MixKey(0, seat);
			((key = MixKey(key, static_cast<std::uint64_t>(parts))), ...);
			return g_repeats.Allow(key, Now(), windowMs);
		}

		void Submit(Event& event, std::uint32_t seat, std::uint32_t caller)
		{
			event.tick = GetTickCount64();
			if (!g_caps[seat].Allow(static_cast<std::uint32_t>(event.tick), 60)) {
				g_counters[seat].capped.fetch_add(1, std::memory_order_relaxed);
				return;
			}
			event.thread = GetCurrentThreadId();
			event.seat = seat;
			event.caller = caller;
			g_ring.Push(event);
		}

		// ---- one function per seat ----

		// rcx = item, rdx = container handle*. Every item of every list comes through here, so this only notes
		// the call for the S1 seat and logs each caller/thread pair once a minute (P10).
		void OnLootableCount(const StubContext& c)
		{
			const std::uint32_t caller = ReturnAddressAt(c.rsp);
			t_current.item = Pointer(c.rcx);
			t_current.handle = At<std::uint32_t>(Pointer(c.rdx), 0);
			t_current.caller = caller;
			if (Fresh(kSeat_LootableCount, 60000, caller, GetCurrentThreadId())) {
				Event event;
				Submit(event, kSeat_LootableCount, caller);
			}
		}

		// rcx = Actor. Reached only for equipped armour on an actor other than the player.
		void OnWornSubtract(const StubContext& c)
		{
			const void* actor = Pointer(c.rcx);
			// LootableCount has pushed 5 registers and reserved 0x40 bytes; c.rsp is one call deeper.
			const std::uint32_t caller = ReturnAddressAt(c.rsp + 8 + 0x40 + 5 * 8);
			const bool          known = t_current.item && t_current.caller == caller;
			const void*         object = known ? At<const void*>(t_current.item, game::kItem_Object) : nullptr;

			Event event;
			SetActor(event, actor);
			SetItem(event, object);
			if (game::IsDeadState(game::LifeState(event.state))) {
				Track(actor);
			}
			if (Fresh(kSeat_S1_WornSubtract, 10000, event.actor, event.item, caller, event.state & 0x1E0000, event.mask)) {
				const bool ownerKnown = known && t_current.ownerItem == t_current.item;
				event.x[0] = known ? t_current.handle : 0;
				event.x[1] = known ? At<std::uint32_t>(t_current.item, game::kItem_Flags) : 0;
				event.x[2] = ownerKnown;
				event.x[3] = ownerKnown ? t_current.owner : 0;
				event.x[4] = ownerKnown ? t_current.ownerType : 0;
				Submit(event, kSeat_S1_WornSubtract, caller);
			}
		}

		// rcx = manager, rdx = Actor, r8 = {object, instance data}
		void OnUnequip(const StubContext& c)
		{
			const void* actor = Pointer(c.rdx);
			if (!actor || actor == Player() || Life(actor) == 0) {
				return;
			}
			Event event;
			SetActor(event, actor);
			SetItem(event, c.r8 ? At<const void*>(Pointer(c.r8), 0) : nullptr);
			const std::uint32_t caller = ReturnAddressAt(c.rsp);
			if (Fresh(kSeat_S5b_UnequipCore, 250, event.actor, event.item, caller)) {
				Submit(event, kSeat_S5b_UnequipCore, caller);
			}
		}

		// rcx = Actor. Living actors are only counted.
		void OnMaskFunction(const StubContext& c)
		{
			const void* actor = Pointer(c.rcx);
			if (actor == Player() || Life(actor) == 0) {
				return;
			}
			Event event;
			SetActor(event, actor);
			const std::uint32_t caller = ReturnAddressAt(c.rsp);
			const std::uint32_t load = g_loadCount.load(std::memory_order_relaxed);
			if (Fresh(kSeat_MaskFunction, 60000, event.actor, event.state & 0x1E0000, event.mask, caller, load)) {
				event.x[0] = load;
				Submit(event, kSeat_MaskFunction, caller);
			}
		}

		// rcx = inventory list, rdx = index*. The engine holds the inventory write lock here.
		void OnTakeAllItem(const StubContext& c)
		{
			const void*         list = Pointer(c.rcx);
			const std::uint32_t index = At<std::uint32_t>(Pointer(c.rdx), 0);
			if (index >= At<std::uint32_t>(list, game::kList_Count)) {
				return;
			}
			const std::uint8_t* item = At<const std::uint8_t*>(list, game::kList_Items) + index * game::kItem_Size;
			Event               event;
			SetItem(event, At<const void*>(item, game::kItem_Object));
			event.x[0] = index;
			event.x[1] = At<std::uint32_t>(item, game::kItem_Flags);
			Submit(event, kSeat_S6_TakeAllItem, ReturnAddressAt(c.rsp));
		}

		// rcx = {Actor*, ...}, rdx = worn item
		void OnDropRoll(const StubContext& c)
		{
			Event event;
			SetActor(event, At<const void*>(Pointer(c.rcx), 0));
			SetItem(event, At<const void*>(Pointer(c.rdx), game::kItem_Object));
			Submit(event, kSeat_S7_DropRoll, ReturnAddressAt(c.rsp));
		}

		// rdx = Actor. First call inside DeathDropWornArmor: runs once per run of that function.
		void OnDeathDrop(const StubContext& c)
		{
			const void* actor = Pointer(c.rdx);
			Event       event;
			SetActor(event, actor);
			Track(actor);
			event.x[0] = At<std::uint32_t>(actor, game::kActor_Flags378);
			event.x[1] = g_loadCount.load(std::memory_order_relaxed);
			// DeathDropWornArmor has pushed 7 registers and reserved 0x80 bytes.
			Submit(event, kSeat_S8_DeathDrop, ReturnAddressAt(c.rsp + 8 + 0x80 + 7 * 8));
		}

		void SetMenu(Event& event, const void* menu)
		{
			event.x[0] = At<std::uint8_t>(menu, game::kMenu_Mode);
			event.x[1] = At<std::uint8_t>(menu, game::kMenu_D81);
			event.x[2] = At<std::uint32_t>(menu, game::kMenu_D7C);
			event.x[3] = At<std::uint32_t>(menu, game::kMenu_Container);
		}

		// rcx = ContainerMenu, rdx = item. Runs per item, one line per menu state.
		void OnContainerFilter(const StubContext& c)
		{
			Event event;
			SetMenu(event, Pointer(c.rcx));
			if (Fresh(kSeat_ContainerFilter, 10000, event.x[0], event.x[1], event.x[2], event.x[3])) {
				Submit(event, kSeat_ContainerFilter, ReturnAddressAt(c.rsp));
			}
		}

		// rcx = ContainerMenu
		void OnContainerTakeAll(const StubContext& c)
		{
			Event event;
			SetMenu(event, Pointer(c.rcx));
			Submit(event, kSeat_ContainerTakeAll, ReturnAddressAt(c.rsp));
		}

		// The argument is not the menu here (its +8 is the container handle), so only the call is noted.
		void OnContainerTakeResources(const StubContext& c)
		{
			Event event;
			event.x[3] = At<std::uint32_t>(Pointer(c.rcx), 8);
			Submit(event, kSeat_ContainerTakeResources, ReturnAddressAt(c.rsp));
		}

		// rcx = ContainerMenu, r8 = item, r9d = amount (-1 = all)
		void OnContainerTransfer(const StubContext& c)
		{
			const void* item = Pointer(c.r8);
			Event       event;
			SetMenu(event, Pointer(c.rcx));
			SetItem(event, item ? At<const void*>(item, game::kItem_Object) : nullptr);
			event.x[4] = item ? At<std::uint32_t>(item, game::kItem_Flags) : 0;
			event.x[5] = static_cast<std::uint32_t>(c.r9);
			Submit(event, kSeat_ContainerTransfer, ReturnAddressAt(c.rsp));
		}

		// Listener virtual: edx = event argument, +0x48 = target handle
		void OnQuickLootButton(const StubContext& c, std::uint32_t seat)
		{
			Event event;
			event.x[0] = static_cast<std::uint32_t>(c.rdx);
			event.x[3] = At<std::uint32_t>(Pointer(c.rcx), 0x48);
			Submit(event, seat, ReturnAddressAt(c.rsp));
		}

		// rcx = {.., +8 = reference**}, rdx = item
		void OnQuickLootCorpseTake(const StubContext& c)
		{
			const void* holder = At<const void*>(Pointer(c.rcx), 8);
			const void* reference = holder ? At<const void*>(holder, 0) : nullptr;
			const void* item = Pointer(c.rdx);
			Event       event;
			if (IsActor(reference)) {
				SetActor(event, reference);
			}
			SetItem(event, At<const void*>(item, game::kItem_Object));
			event.x[1] = At<std::uint32_t>(item, game::kItem_Flags);
			Submit(event, kSeat_QuickLootCorpseTake, ReturnAddressAt(c.rsp));
		}

		// rcx = Actor, r8 = parameters, first field = object
		void OnRemoveItem(const StubContext& c)
		{
			const void* actor = Pointer(c.rcx);
			if (actor == Player() || Life(actor) == 0) {
				return;
			}
			Event event;
			SetActor(event, actor);
			SetItem(event, At<const void*>(Pointer(c.r8), 0));
			Submit(event, kSeat_ActorRemoveItem, ReturnAddressAt(c.rsp));
		}

		// rcx = container reference, rdx = the NPC that is looting
		void OnBestLootable(const StubContext& c)
		{
			const void* container = Pointer(c.rcx);
			const void* looter = Pointer(c.rdx);
			if (!IsActor(container)) {
				return;
			}
			Event event;
			SetActor(event, container);
			event.x[0] = looter ? At<std::uint32_t>(looter, game::kForm_RefId) : 0;
			const std::uint32_t caller = ReturnAddressAt(c.rsp);
			if (Fresh(kSeat_BestLootable, 2000, event.actor, event.x[0], caller)) {
				Submit(event, kSeat_BestLootable, caller);
			}
		}

		// rcx = Actor, edx = requested state
		void OnSetLifeState(const StubContext& c)
		{
			const void* actor = Pointer(c.rcx);
			Event       event;
			SetActor(event, actor);
			event.x[0] = static_cast<std::uint32_t>(c.rdx);
			event.x[1] = At<std::uint32_t>(actor, game::kActor_Flags378);
			event.x[2] = actor == Player();
			Submit(event, kSeat_SetLifeState, ReturnAddressAt(c.rsp));
		}

		void Dispatch(const StubContext& c, std::uint32_t seat)
		{
			switch (seat) {
			case kSeat_LootableCount: OnLootableCount(c); break;
			case kSeat_S1_WornSubtract: OnWornSubtract(c); break;
			case kSeat_S5b_UnequipCore: OnUnequip(c); break;
			case kSeat_MaskFunction: OnMaskFunction(c); break;
			case kSeat_S6_TakeAllItem: OnTakeAllItem(c); break;
			case kSeat_S7_DropRoll: OnDropRoll(c); break;
			case kSeat_S8_DeathDrop: OnDeathDrop(c); break;
			case kSeat_ContainerFilter: OnContainerFilter(c); break;
			case kSeat_ContainerTakeAll: OnContainerTakeAll(c); break;
			case kSeat_ContainerTakeResources: OnContainerTakeResources(c); break;
			case kSeat_ContainerTransfer: OnContainerTransfer(c); break;
			case kSeat_QuickLootCorpse:
			case kSeat_QuickLootContainer: OnQuickLootButton(c, seat); break;
			case kSeat_QuickLootCorpseTake: OnQuickLootCorpseTake(c); break;
			case kSeat_ActorRemoveItem: OnRemoveItem(c); break;
			case kSeat_BestLootable: OnBestLootable(c); break;
			case kSeat_SetLifeState: OnSetLifeState(c); break;
			default: break;
			}
		}

		// Only our own reads are covered. A fault in the game's code still crashes the game as usual.
		int CountFault(std::uint32_t seat, unsigned long code)
		{
			if (code != EXCEPTION_ACCESS_VIOLATION) {
				return EXCEPTION_CONTINUE_SEARCH;
			}
			g_counters[seat].faults.fetch_add(1, std::memory_order_relaxed);
			return EXCEPTION_EXECUTE_HANDLER;
		}

		void ObserveItemOwner(const void* item, const void* owner)
		{
			const void* object = At<const void*>(item, game::kItem_Object);
			t_current.ownerItem = item;
			t_current.owner = owner ? At<std::uint32_t>(owner, game::kForm_RefId) : 0;
			t_current.ownerType = owner ? At<std::uint8_t>(owner, game::kForm_Type) : 0;
			Event event;
			SetItem(event, object);
			event.x[0] = t_current.owner;
			event.x[1] = t_current.ownerType;
			if (Fresh(kSeat_ItemOwner, 30000, event.item, event.x[0], event.x[1])) {
				Submit(event, kSeat_ItemOwner, 0);
			}
		}

		// ---- P6: read known corpses again after a load ----

		constexpr std::uint32_t    kSweepDelays[] = { 0, 3000, 15000 };
		// Written by the load message, read by the frame task. SFSE does not document which thread sends messages.
		std::atomic<std::uint64_t> g_loadTick{ 0 };
		std::atomic<std::uint32_t> g_nextSweep{ std::size(kSweepDelays) };
		bool                       g_mainThreadNoted = false;  // frame task only

		// Nothing holds the form once the lookup has returned, so these reads can hit freed memory.
		Reread ReadForm(Event& event, const void* form)
		{
			__try {
				if (!IsActor(form)) {
					return Reread::NotFound;
				}
				SetActor(event, form);
				return Reread::Found;
			} __except (CountFault(kCounter_Sweep, GetExceptionCode())) {
				return Reread::Unreadable;
			}
		}

		void ReadCorpse(std::uint32_t id, std::uint32_t delay)
		{
			using Lookup = const void* (*)(std::uint32_t);
			const auto  lookup = reinterpret_cast<Lookup>(reinterpret_cast<std::uint64_t>(g_image.base) + kSeats[kCheck_LookupForm].rva);
			const void* form = lookup(id);  // engine code, takes a lock: deliberately outside the fault guard
			Event       event;
			event.x[1] = static_cast<std::uint32_t>(ReadForm(event, form));
			event.actor = id;
			event.x[0] = delay;
			event.tick = GetTickCount64();
			event.thread = GetCurrentThreadId();
			event.seat = kEvent_Sweep;
			g_ring.Push(event);
		}

		// Only a read, for stage 2: other plugins replace this slot, so it is never written or required to be vanilla.
		void NoteMaskSlot()
		{
			const auto pointer = At<std::uint64_t>(g_image.base, kSeats[kCheck_MaskSlot].rva + kSeats[kCheck_MaskSlot].offset);
			Event      event;
			event.tick = GetTickCount64();
			event.thread = GetCurrentThreadId();
			event.seat = kEvent_MaskSlot;
			event.x[0] = static_cast<std::uint32_t>(pointer);
			event.x[1] = static_cast<std::uint32_t>(pointer >> 32);
			event.x[2] = ToRva(pointer);
			g_ring.Push(event);
		}
	}

	namespace probes
	{
		void Init(const ImageView& image)
		{
			g_image = image;
			g_ring.Reset();
		}

		void PushMarker(Marker marker)
		{
			Event event;
			event.tick = GetTickCount64();
			event.thread = GetCurrentThreadId();
			event.seat = kEvent_Marker;
			event.x[0] = static_cast<std::uint32_t>(marker);
			g_ring.Push(event);
		}

		void OnLoadFinished()
		{
			g_loadCount.fetch_add(1, std::memory_order_relaxed);
			g_loadTick.store(GetTickCount64(), std::memory_order_relaxed);
			g_nextSweep.store(0, std::memory_order_release);
		}

		void OnFrame()
		{
			if (!g_mainThreadNoted) {
				g_mainThreadNoted = true;
				PushMarker(Marker::MainThread);
				NoteMaskSlot();  // first frame after the data load: every plugin has had all its load messages
			}
			std::uint32_t sweep = g_nextSweep.load(std::memory_order_acquire);
			if (sweep >= std::size(kSweepDelays)) {
				return;
			}
			const std::uint64_t elapsed = GetTickCount64() - g_loadTick.load(std::memory_order_relaxed);
			if (elapsed < kSweepDelays[sweep] || !g_nextSweep.compare_exchange_strong(sweep, sweep + 1)) {
				return;  // not due yet, or another load just restarted the schedule
			}
			const std::uint32_t delay = static_cast<std::uint32_t>(elapsed);
			for (const auto& slot : g_tracked) {
				if (const std::uint32_t id = slot.load(std::memory_order_relaxed)) {
					ReadCorpse(id, delay);
				}
			}
		}
	}
}

extern "C" void SwlObserve(const swl::StubContext* context, std::uint32_t seat)
{
	swl::g_counters[seat].hits.fetch_add(1, std::memory_order_relaxed);
	__try {
		swl::Dispatch(*context, seat);
	} __except (swl::CountFault(seat, GetExceptionCode())) {
	}
}

extern "C" void* SwlItemOwner(void* item)
{
	void* owner = g_swlOriginalItemOwner(item);
	swl::g_counters[swl::kSeat_ItemOwner].hits.fetch_add(1, std::memory_order_relaxed);
	__try {
		swl::ObserveItemOwner(item, owner);
	} __except (swl::CountFault(swl::kSeat_ItemOwner, GetExceptionCode())) {
	}
	return owner;
}
