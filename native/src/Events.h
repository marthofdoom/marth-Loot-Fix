#pragma once
#include <cstdint>

// Log lines for bLogChecks=1 (Docs/PLAN-V1.md section 10) from threads other than the main thread. Hooks push a few
// numbers into a fixed ring (no lock, no allocation); the frame seat S10 writes the lines (main thread, once per
// engine frame). Nothing is pushed when
// bLogChecks is 0.
namespace swl::events
{
	enum class Kind : std::uint8_t
	{
		Unequip,  // S9 took a worn piece off before the removal: a = form, b = who takes it: 1 the player, 2 another actor, 0 anything else
		Life,     // S1 saw a worn piece on a non-player actor: a = life state
	};

	struct Event
	{
		Kind          kind{};
		std::uint32_t actor = 0;
		std::uint32_t a = 0;
		std::uint32_t b = 0;
	};

	void Push(Kind kind, std::uint32_t actor, std::uint32_t a, std::uint32_t b);

	// Main thread: writes the queued lines.
	void Drain();
}
