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

	// Main thread, never while RunRepairJob runs (Main.cpp, at SFSE's PreLoadGame or at the next frame seat): drops
	// every pending repair request; gives how many (fix round "pending state cleared on load", LoadEpoch.h). Queued
	// requests carry the epoch and are dropped at the pop.
	std::size_t ClearOnLoad();
}
