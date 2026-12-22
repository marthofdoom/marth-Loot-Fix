#pragma once
#include <atomic>
#include <cstdint>

// Fix round "pending state cleared on load" (Docs/PLAN-V1.md 3.5, "Across a save load"). A clothes job, a raw mask
// note or a repair request is about one body of the world it was made in. After a save load the same form id may name another body
// (dynamic FF ids are handed out again), so nothing pending may cross a load. On SFSE's PreLoadGame message the
// epoch moves on and the main-thread lists are emptied (Main.cpp, OnPreLoadGame). The hooks stamp what they push into
// the rings with the epoch (one atomic load: no lock, no allocation, no log); the jobs drop a popped item whose stamp is
// not the current epoch, so an item pushed before the message but popped after it is dropped too.
// Fix round "runs 12-14: the load watch triggers the hang": this covers the clothes jobs and raw notes only (S7 deaths,
// S5 notes). Repair requests are not stamped and cross a load (MaskFix.h, PendingRepairs); the frame seat's watch
// moves the epoch only once the load has run (LoadWatch.h, ClearsPending).
namespace swl
{
	class LoadEpoch
	{
	public:
		std::uint32_t Now() const { return now_.load(std::memory_order_acquire); }
		void          Next() { now_.fetch_add(1, std::memory_order_acq_rel); }
		bool          Current(std::uint32_t stamp) const { return stamp == Now(); }

	private:
		std::atomic<std::uint32_t> now_{ 0 };
	};

	inline constinit LoadEpoch g_loadEpoch;  // constant-initialised: usable from any hook at any time

	// Where the main-thread lists are emptied. In the message handler only when it runs on the engine's main thread
	// and not from inside the jobs (the lists are the jobs'); otherwise (another thread, an unknown main thread, or a
	// message from inside a job's engine call) at the next frame seat S10, before any job step.
	enum class ClearAt : std::uint8_t
	{
		Now,
		FrameSeat,
	};

	inline ClearAt WhereToClear(std::uint32_t mainThread, std::uint32_t thread, bool inJobsOnThisThread)
	{
		return mainThread != 0 && thread == mainThread && !inJobsOnThisThread ? ClearAt::Now : ClearAt::FrameSeat;
	}
}
