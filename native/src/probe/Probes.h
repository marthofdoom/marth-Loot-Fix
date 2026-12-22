#pragma once
#include "Ring.h"
#include "ProbeSeats.h"

#include <atomic>
#include <cstdint>

namespace swl
{
	// Registers at the seat, as saved by Stubs.asm.
	struct StubContext
	{
		std::uint64_t rax, rcx, rdx, r8, r9, r10, r11;
		std::uint64_t rsp;  // points at the return address
		std::uint8_t  xmm[6][16];
	};
	static_assert(sizeof(StubContext) == 0xA0);

	// Events that do not come from a patched seat.
	enum : std::uint32_t
	{
		kEvent_Marker = 1000,  // x[0] = Marker
		kEvent_Sweep = 1001,   // corpse re-read after a load: x[0] = ms after the load, x[1] = Reread
		kEvent_MaskSlot = 1002,  // what the mask vtable slot holds: x[0], x[1] = pointer low, high, x[2] = its RVA, 0 = not in the game
	};

	enum class Marker : std::uint32_t
	{
		DataLoaded,
		SaveStarting,
		LoadStarting,
		LoadFinished,
		MainThread,
	};

	enum class Reread : std::uint32_t
	{
		NotFound,
		Found,
		Unreadable,  // reading it faulted
	};

	inline constexpr std::size_t kRingCapacity = 8192;

	struct SeatCounters
	{
		std::atomic<std::uint64_t> hits{ 0 };    // times the seat ran
		std::atomic<std::uint64_t> capped{ 0 };  // lines dropped by the per-second cap
		std::atomic<std::uint64_t> faults{ 0 };  // access violations caught inside our observer
	};

	// One per seat, plus one for the corpse re-read after a load.
	inline constexpr std::uint32_t kCounter_Sweep = kHookSeatCount;
	inline constexpr std::uint32_t kCounterCount = kHookSeatCount + 1;

	extern Ring<kRingCapacity> g_ring;
	extern SeatCounters        g_counters[kCounterCount];

	namespace probes
	{
		// Before any patch is written.
		void Init(const ImageView& image);

		void PushMarker(Marker marker);

		// Main thread: a save finished loading. Schedules the corpse sweeps.
		void OnLoadFinished();

		// Main thread, every frame. Cheap unless a sweep is due.
		void OnFrame();
	}
}

extern "C"
{
	// Continuation of each stub: the gateway for an Entry seat, the original callee for a CallSite seat.
	extern std::uint64_t       g_swlNext[swl::kStubSeatCount];
	extern const std::uint64_t g_swlStubs[swl::kStubSeatCount];

	void SwlObserve(const swl::StubContext* context, std::uint32_t seat);

	// C++ wrapper. Returns exactly what the original returned.
	extern void* (*g_swlOriginalItemOwner)(void* item);
	void* SwlItemOwner(void* item);
}
