#pragma once
#include <cstddef>
#include <cstdint>

// Death (Docs/PLAN-V1.md 3.5, 3.7): S7 replaces the 10% copy of worn armour for eligible bodies and queues them with
// the mask they died with; the job (main thread) first removes the suit, helmet and pack the body wore hidden
// (Strip.h), then gives a body that still wears a suit, with no clothes at all, one set of ordinary clothes and
// keeps trying until the engine has them worn.
namespace swl::clothes
{
	using DropRollFn = std::uint32_t (*)(void* context, void* item);

	extern DropRollFn g_dropRoll;  // S7 callee

	std::uint32_t DropRoll(void* context, void* item);  // S7

	// After data load: resolves and checks the pools. Returns how many usable forms there are in all.
	std::uint32_t ResolvePools();

	// Main thread, once per engine frame (the frame seat S10).
	void RunClothesJob();

	// Main thread: a death of this actor is queued whose hidden-gear strip has not been decided yet. The repair job
	// stores nothing for it until then (fix round 3, review finding 5).
	bool StripPending(std::uint32_t id);

	// Any thread, lock-free (S5): the mask function's raw result for a dying body (life state 1) when the corrected
	// result differs or the cache is still 0. The first note for a body is the mask it died with.
	void NoteRawMask(std::uint32_t id, std::uint32_t mask);

	// Main thread, never while RunClothesJob runs (Main.cpp, at SFSE's PreLoadGame or at the next frame seat): drops
	// every clothes job (strip, clothes, watch) and every raw mask note; gives how many (fix round "pending state
	// cleared on load", LoadEpoch.h). The rings are not touched here: their items carry the epoch and are dropped at
	// the pop.
	void ClearOnLoad(std::size_t& jobs, std::size_t& notes);
}
