#pragma once
#include <cstdint>

// Fix round "clothes after the outfit reset" (Docs/PLAN-V1.md 3.5). A body killed before its 3D existed gets its
// outfit reset by the engine when its 3D is first built (self-test run 5, T09): 0xB5F8F0 deletes one copy of each
// outfit entry (0xB660B0), adds the outfit again and ends in 0x12D4B20, which unequips (0x12D4EDA) and equips again;
// afterwards only the outfit's pieces were worn, and the clothes the job had put on (and the weapon) were carried, not
// worn (which call took the clothes off is not settled by reading). So the clothes job keeps
// such a body after its clothes are on: it waits for the first 3D (the mask cache is filled only with 3D), lets the
// reset pass, and puts the clothes on again if they are carried and not worn. Bounded, main thread, no engine call here.
namespace swl::clothes
{
	inline constexpr std::uint32_t kWatchFor3D = 3600;    // frames the first 3D of a watched body is waited for
	inline constexpr std::uint32_t kWatchSettle = 60;     // frames after the first 3D before the clothes are looked at
	inline constexpr std::uint32_t kWatchEquipEvery = 15; // frames between equips while they are not worn
	inline constexpr std::uint32_t kWatchEquips = 4;      // equips at most, then the watch gives up

	struct Watch
	{
		std::uint32_t frames = 0;   // steps of the watch so far
		std::uint32_t drawnAt = 0;  // the step that first saw the body drawn
		std::uint32_t equips = 0;   // equips made by the watch
		bool          drawn = false;
	};

	enum class WatchAct : std::uint8_t
	{
		Wait,        // look again next frame
		Equip,       // put the carried clothes on, then look again
		DoneWorn,    // clothes worn after the reset
		DoneTaken,   // no body apparel carried any more (taken): nothing to put on
		DoneFailed,  // still not worn after kWatchEquips equips
		DoneNo3D,    // no 3D within kWatchFor3D frames
	};

	// One frame of the watch. drawn: the body has a mask now (cache non-zero); worn: body apparel is worn; carried: body
	// apparel is carried. Never asks for a second set: Equip puts on what is carried.
	inline WatchAct WatchStep(Watch& w, bool drawn, bool worn, bool carried)
	{
		++w.frames;
		if (!w.drawn) {
			if (!drawn) {
				return w.frames >= kWatchFor3D ? WatchAct::DoneNo3D : WatchAct::Wait;
			}
			w.drawn = true;
			w.drawnAt = w.frames;
		}
		const std::uint32_t since = w.frames - w.drawnAt;
		if (since < kWatchSettle) {
			return WatchAct::Wait;
		}
		if (worn) {
			return WatchAct::DoneWorn;
		}
		if (!carried) {
			return WatchAct::DoneTaken;
		}
		if ((since - kWatchSettle) % kWatchEquipEvery != 0) {
			return WatchAct::Wait;
		}
		if (w.equips >= kWatchEquips) {
			return WatchAct::DoneFailed;
		}
		++w.equips;
		return WatchAct::Equip;
	}

	inline const char* WatchActName(WatchAct a)
	{
		switch (a) {
		case WatchAct::DoneWorn: return "worn";
		case WatchAct::DoneTaken: return "taken";
		case WatchAct::DoneFailed: return "FAILED not worn";
		case WatchAct::DoneNo3D: return "no 3D";
		default: return "?";
		}
	}
}
