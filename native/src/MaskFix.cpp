#include "MaskFix.h"

#include "Clothes.h"
#include "Eligible.h"
#include "Engine.h"
#include "Game.h"
#include "LoadEpoch.h"
#include "Log.h"
#include "Queue.h"
#include "RetryList.h"
#include "Settings.h"

namespace swl::mask
{
	MaskFn g_original = nullptr;

	namespace
	{
		MpscQueue<RepairRequest, 4096> g_requests;  // S5 pushes, the job pops
		RetryList                      g_pending;   // main thread only

		bool Wears(void* actor, void* keyword)
		{
			return keyword && engine::g.wornCount(actor, keyword, false, true, nullptr) != 0;
		}

		std::uint32_t LifeOf(const void* actor) { return game::LifeState(game::At<std::uint32_t>(actor, game::kActor_State)); }

		// What the engine does after storing a new mask (0x19A23B4 to 0x19A23EC). The store is a compare-exchange from
		// the value the job read: if anything stored in between (an engine writer, or the saved mask being restored on
		// a loader thread), nothing is stored and the job looks again next frame. Process and second object are
		// re-read right before the store (fix round 4, PLAN-V1 3.3): the mask function and ReadWorn ran since the job
		// took the cache pointer, and if the cache is no longer the one read (process rebuilt or dropped), nothing is
		// stored and the job looks again next frame.
		bool StoreAndApply(void* actor, std::uint32_t* cache, std::uint32_t expected, std::uint32_t mask)
		{
			if (game::MaskCache(actor) != cache) {
				return false;
			}
			if (!reinterpret_cast<std::atomic<std::uint32_t>*>(cache)->compare_exchange_strong(expected, mask, std::memory_order_relaxed)) {
				return false;
			}
			engine::g.applyWornVisibility(actor);
			reinterpret_cast<std::atomic<std::uint64_t>*>(static_cast<std::uint8_t*>(actor) + game::kRefr_RefCount)
				->fetch_add(game::kRefAdd3DUpdate);
			void* held = actor;
			engine::g.queue3DUpdate(&held);
			if (held) {
				engine::g.releaseRef(held);
			}
			return true;
		}
	}

	Worn ReadWorn(void* actor)
	{
		Worn w;
		w.suit = Wears(actor, g_refs.suit);
		w.helmet = Wears(actor, g_refs.helmet);
		w.pack = Wears(actor, g_refs.pack);
		w.body = Wears(actor, g_refs.body);
		w.head = Wears(actor, g_refs.head);
		return w;
	}

	// Hot (many calls a second, many threads): no logging, no allocation, no lock of ours.
	std::uint32_t Hook(void* actor)
	{
		const std::uint32_t m = g_original(actor);
		if (m == 0 || !Eligible(actor)) {
			return m;  // 0: no cached mask on the dead and no 3D (vfunc +0x560 null, 0x18E56CD): nothing is drawn
		}
		const std::uint32_t  life = LifeOf(actor);
		std::uint32_t* const cache = game::MaskCache(actor);
		const std::uint32_t  now = cache ? game::ReadMask(cache) : 0;
		const std::uint32_t  c = RuleForTheDead(cache ? MaskBase(m, now, life) : m, ReadWorn(actor));
		if (life == 1 && (c != m || now == 0)) {
			// Dying, and what S7 reads from the cache may not be the mask the body dies with: either the engine may
			// store c (not m) before S7 reads, or the cache is still 0 (fix round 3, review finding 5). Note the raw
			// value first. Only S5 makes the values the writers store, so this note precedes any such store. With a
			// non-zero cache and c == m no note is needed: the dead early-out returned the cache, so m is what S7 reads.
			clothes::NoteRawMask(game::FormId(actor), m);
		}
		if (cache && now != c) {
			g_requests.Push(RepairRequest{ game::FormId(actor), now, g_loadEpoch.Now() });
		}
		return c;
	}

	std::size_t ClearOnLoad() { return g_pending.Clear(); }

	void RunRepairJob()
	{
		RepairRequest request;
		std::uint64_t stale = 0;  // pushed before the last save load (LoadEpoch.h): dropped
		while (g_requests.Pop(request)) {
			if (!g_loadEpoch.Current(request.epoch)) {
				++stale;
				continue;
			}
			g_pending.Add(request);
		}
		const bool logChecks = g_settings.logChecks;
		if (stale && logChecks) {
			log::Line("repair: %llu requests from before the load dropped", static_cast<unsigned long long>(stale));
		}
		if (const std::uint64_t dropped = g_requests.TakeDropped() + g_pending.TakeDropped(); dropped && logChecks) {
			log::Line("repair: %llu requests dropped (queue full)", static_cast<unsigned long long>(dropped));
		}
		if (g_pending.Size() == 0) {
			return;
		}

		const std::uint32_t expired = g_pending.Tick([&](RetryList::Entry& entry) {
			const std::uint32_t id = entry.request.id;
			void* const         actor = engine::g.lookupForm(id);
			if (!actor || game::FormType(actor) != game::kType_Actor || !Eligible(actor)) {
				return false;  // not loaded or not dead (yet)
			}
			const std::uint32_t life = LifeOf(actor);
			if (life == 1 || clothes::StripPending(id)) {
				// Dying, or the hidden-gear strip of this death has not run yet: the death path strips first, with the
				// mask of this death; store nothing before it (fix round 3, review finding 5).
				return false;
			}
			std::uint32_t* const cache = game::MaskCache(actor);
			if (!cache) {
				return false;
			}
			const std::uint32_t now = game::ReadMask(cache);
			if (now == 0) {
				// No mask (the process was rebuilt on a cell return): fill it as the engine's writers do, with what S5
				// returns for this body (the mask function's result through the rule, from the start 7). When the
				// function returns 0 (no 3D), S5 returns 0 too and nothing is drawn: nothing to store (review finding 6).
				const std::uint32_t m = g_original(actor);
				if (m == 0) {
					return true;
				}
				const std::uint32_t c = RuleForTheDead(MaskBase(m, 0, life), ReadWorn(actor));
				if (!StoreAndApply(actor, cache, 0, c)) {
					return false;
				}
				if (logChecks) {
					log::Line("repair %08X 00->%02X tries=%u", id, c, entry.tries);
				}
				return true;
			}
			const std::uint32_t c = RuleForTheDead(now, ReadWorn(actor));
			if (c == now) {
				if (logChecks && entry.request.before != now) {
					log::Line("mask %08X %02X->%02X by=engine", id, entry.request.before, now);
				}
				return true;
			}
			if (!StoreAndApply(actor, cache, now, c)) {
				return false;
			}
			if (logChecks) {
				log::Line("repair %08X %02X->%02X tries=%u", id, now, c, entry.tries);
			}
			return true;
		});
		if (expired && logChecks) {
			log::Line("repair: %u requests expired after %u frames (not loaded, not dead, still dying, strip pending or no cache)", expired,
			          RetryList::kMaxTries);
		}
	}
}
