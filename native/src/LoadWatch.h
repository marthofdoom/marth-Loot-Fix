#pragma once
#include <cstddef>
#include <cstdint>

// Fix round "run 6: load detection" (Docs/PLAN-V1.md 3.5, "Across a save load"). SFSE 0.2.21 sends no PreLoadGame
// (READ in sfse_1_16_244.dll: its dispatcher is called only with PostLoad, PostPostLoad, PostDataLoad and
// PostPostDataLoad), so the frame seat S10 watches the engine's save/load manager itself, every run, before any job.
//
// READ in Starfield.exe 1.16.244.0. The manager is the object at [0x5E6D6E8] (id 883588). Its request word +0x50 is
// handled only by 0x18501B0 (id 98691), which the main-loop pass reaches at 0x18889CB -> 0x18844B0 -> 0x18846B5, after
// the seat 0x1888504 of the same pass. 0x18501B0 tests the load requests as a group (0x1850222: test [+0x50], 0x40D4)
// and starts every load through 0x1841460 (id 98640; its other caller 0x1842110 is called from 0x18501B0 only), from
// the bits 0x4 (0x18507CF), 0x10 (0x1842110), 0x40 (0x185087B), 0x80 (0x18508B2) and 0x4000 (0x185090E; the console
// `load` sets it at 0x1851F47). 0x1841460 first stores the time it starts (QueryPerformanceCounter in ns) at +0x950
// (0x184150D); a save stores the same field when it starts (0x183C5FD, in 0x183C590, id 98622).
//
// So, per frame seat: a load request in +0x50 arms the watch (the load runs later in this pass or a later one);
// +0x950 moving while armed is that load having run. +0x950 moving with no load request seen is a save, or a load
// requested and run inside one pass after the seat (INFERRED possible for a menu's request; not READ where menus run):
// taken as a load only if no other request was seen either and the main loop stopped for kUnseenLoadGapMs or more
// (a load stops it: run 6 OBSERVED 3165 ms for a small save; the save before it did not stop the seat at all).
//
// Fix round "runs 12-14: the load watch triggers the hang" (_local/HANDOFF-V1.md). A request alone clears nothing:
// until the load has run, the world the jobs act on is still the one the deaths and requests were made in (no frame
// seat runs during the load, PLAN-THREADING.md 6), so the jobs go on as they did before the watch (7f94b2e). Only a
// load that has run (Loaded, GapLoad) moves the epoch and empties the clothes jobs and raw notes; repair requests are
// never dropped (MaskFix.h, PendingRepairs). OBSERVED: with the old clears T16's second coc hung in 5 of 6 trips,
// without the watch in 0 of 17; the clears were the only engine-visible difference (the marker's clothes job on the
// load-request frame, and the repair job's reads of the reloaded bodies).
namespace swl
{
	inline constexpr std::size_t   kSaveLoad_Requests = 0x50;   // u32
	inline constexpr std::size_t   kSaveLoad_OpStart = 0x950;   // u64: when the last save or load started, ns
	inline constexpr std::uint32_t kLoadRequestBits = 0x40D4;   // 0x1850226
	inline constexpr std::uint64_t kUnseenLoadGapMs = 2000;

	enum class LoadSeen : std::uint8_t
	{
		None,
		Requested,   // a load request appeared: armed, nothing cleared (the load has not run: the world is the old one)
		Loaded,      // the requested load ran since the last seat: clear (what came in during the load too)
		GapLoad,     // a save/load started with no request seen, and the main loop stopped: taken as a load
		NotALoad,    // a save/load started with no load request seen and no long stop: a save; nothing cleared
	};

	struct LoadWatch
	{
		bool          have = false;
		bool          armed = false;  // a load request was seen and its load has not started yet
		bool          other = false;  // a request other than a load was in the word at the last seat
		std::uint64_t stamp = 0;
	};

	// The seat moves the epoch and empties the clothes jobs and raw notes only for a load that has run.
	inline bool ClearsPending(LoadSeen seen) { return seen == LoadSeen::Loaded || seen == LoadSeen::GapLoad; }

	// requests: the word +0x50; stamp: +0x950; gapMs: wall time since the previous frame seat run.
	inline LoadSeen WatchLoad(LoadWatch& w, std::uint32_t requests, std::uint64_t stamp, std::uint64_t gapMs)
	{
		const bool load = (requests & kLoadRequestBits) != 0;
		const bool other = (requests & ~kLoadRequestBits) != 0;
		if (!w.have) {
			w.have = true;
			w.stamp = stamp;
			w.armed = load;
			w.other = other;
			return load ? LoadSeen::Requested : LoadSeen::None;
		}
		const bool started = stamp != w.stamp;
		const bool wasArmed = w.armed, hadOther = w.other;
		w.stamp = stamp;
		w.other = other;
		if (started) {
			w.armed = load;  // still (or again) a load request: the next start is that one
			if (wasArmed) {
				return LoadSeen::Loaded;
			}
			if (!hadOther && gapMs >= kUnseenLoadGapMs) {
				return LoadSeen::GapLoad;
			}
			return load ? LoadSeen::Requested : LoadSeen::NotALoad;
		}
		if (load && !wasArmed) {
			w.armed = true;
			return LoadSeen::Requested;
		}
		if (!load) {
			w.armed = false;  // the request went without a load (0x18501B0 dropped it)
		}
		return LoadSeen::None;
	}
}
