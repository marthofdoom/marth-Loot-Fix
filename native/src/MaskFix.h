#pragma once
#include "MaskRule.h"

#include <cstddef>
#include <cstdint>

// The body (Docs/PLAN-V1.md 3.3): S5 corrects the mask the engine computes for the dead, and the repair job (main
// thread, every frame) stores the corrected mask where the engine asked for it but did not store it.
namespace swl::mask
{
	using MaskFn = std::uint32_t (*)(void* actor);

	extern MaskFn g_original;  // S5 gateway

	std::uint32_t Hook(void* actor);  // S5

	// What the body wears now (WornCount for the five worn-visibility keywords).
	Worn ReadWorn(void* actor);

	// Main thread, once per engine frame (the frame seat S10).
	void RunRepairJob();

	// Main thread: how many repair requests are pending (for the load line). Fix round "runs 12-14: the load watch
	// triggers the hang": repair requests cross a save load, queued or pending, as they did before the load watch
	// (7f94b2e). A request says only "look at this id"; every try re-reads the live body (form, dead human, life, strip
	// pending, cache) and applies the rule to what that body wears now, so after a load it is at worst a look at
	// another dead human that the rule then treats as its own.
	std::size_t PendingRepairs();
}
