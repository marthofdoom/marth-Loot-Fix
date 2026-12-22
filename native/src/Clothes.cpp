#include "Clothes.h"

#include "ClothesWatch.h"
#include "Eligible.h"
#include "Engine.h"
#include "Game.h"
#include "IdTable.h"
#include "LoadEpoch.h"
#include "Log.h"
#include "Queue.h"
#include "Settings.h"
#include "Strip.h"
#include "SuitFamily.h"

#include <algorithm>
#include <chrono>
#include <vector>

namespace swl::clothes
{
	DropRollFn g_dropRoll = nullptr;

	namespace
	{
		struct Death
		{
			std::uint32_t id = 0;
			std::uint32_t mask = 0;  // the cached mask when S7 ran: the one frozen at death
			std::uint32_t epoch = 0; // g_loadEpoch at the push: an item from before a save load is dropped at the pop
		};

		MpscQueue<Death, 1024> g_deaths;    // S7 pushes, the job pops
		MpscQueue<Death, 1024> g_rawNotes;  // S5 pushes {id, raw mask} for dying bodies, the job pops
		IdTable<256>           g_notes;     // main thread: the first raw mask per body, kept for 2 seconds and 120 frames
		std::uint64_t          g_frame = 0; // main thread: clothes-job frames run
		std::vector<void*>     g_pools[kPoolCount];

		std::uint64_t NowMs()
		{
			return static_cast<std::uint64_t>(
				std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count());
		}

		bool IsArmor(const void* form) { return form && game::FormType(form) == game::kType_Armor; }

		bool ArmorHas(void* armor, void* keyword) { return keyword && game::HasKeyword(armor, game::kArmor_Keywords, keyword); }

		void* Pick(const void* suit, std::uint32_t actorId)
		{
			const SuitFamilyEntry* family = FindSuit(game::FormId(suit));
			const std::vector<void*>* pool = family ? &g_pools[static_cast<std::uint32_t>(family->family)] : &g_pools[kPool_Default];
			if (pool->empty()) {
				pool = &g_pools[kPool_Default];
			}
			return pool->empty() ? nullptr : (*pool)[actorId % pool->size()];
		}

		struct Scan
		{
			void* suit = nullptr;          // a worn spacesuit body (its form)
			void* ownClothes = nullptr;    // the first body-apparel ARMO entry, worn or carried
			void* ownInstance = nullptr;
			bool  clothesWorn = false;
		};

		Scan ScanList(void* list)
		{
			using namespace game;
			Scan               s;
			const std::uint32_t count = At<std::uint32_t>(list, kList_Count);
			auto* const         items = static_cast<std::uint8_t*>(Ptr(list, kList_Items));
			for (std::uint32_t i = 0; items && i < count; ++i) {
				const std::uint8_t* entry = items + std::size_t{ i } * kEntry_Size;
				void* const         form = Ptr(entry, kEntry_Object);
				if (!IsArmor(form)) {
					continue;
				}
				const bool worn = IsWorn(entry);
				if (worn && !s.suit && ArmorHas(form, g_refs.suit)) {
					s.suit = form;
				}
				if (ArmorHas(form, g_refs.body)) {
					if (!s.ownClothes) {
						s.ownClothes = form;
						s.ownInstance = Ptr(entry, kEntry_Instance);
					}
					s.clothesWorn |= worn;
				}
			}
			return s;
		}

		// The entry the add put in the list: same form, not worn.
		bool FindAdded(void* list, void* form, engine::ObjectPair& pair)
		{
			using namespace game;
			const std::uint32_t count = At<std::uint32_t>(list, kList_Count);
			auto* const         items = static_cast<std::uint8_t*>(Ptr(list, kList_Items));
			for (std::uint32_t i = 0; items && i < count; ++i) {
				const std::uint8_t* entry = items + std::size_t{ i } * kEntry_Size;
				if (Ptr(entry, kEntry_Object) == form && !IsWorn(entry)) {
					pair = { form, Ptr(entry, kEntry_Instance) };
					return true;
				}
			}
			return false;
		}

		bool ClothesWornNow(void* actor)
		{
			engine::InventoryLock lock(actor);
			void* const           list = game::Ptr(actor, game::kRefr_Inventory);
			return list && ScanList(list).clothesWorn;
		}

		// As the console's EquipItem does it (worker 0x19A47D0 under the core 0x19A20C0): now, not handed to the AI
		// process; preventRemoval 0, so the clothes stay takeable.
		void Equip(void* actor, const engine::ObjectPair& pair)
		{
			engine::g.equip(*engine::g.equipManager, actor, &pair, nullptr, false, false, true, false, false);
		}

		// One body from its death until its clothes are settled. Main thread only.
		struct Job
		{
			std::uint32_t id = 0;
			std::uint32_t mask = 0;     // the mask at death: S5's first raw note, else S7's read (0 = none known)
			std::uint32_t tries = 0;    // frames this job has run
			std::uint32_t form = 0;     // the clothes added or kept (0 = not decided yet)
			std::uint32_t deadSteps = 0;  // steps in a row, with no mask known, that found the body past dying (life 2, 5)
			std::uint32_t stripTry = 0;   // job.tries when the strip decision was made (the equip retry counts from it)
			bool          seenDead = false;  // a step has found the body past dying (the life-1 duration is logged once)
			bool          sawDying = false;  // a step has read life state 1 (fix round 6: the "job ended while dying" line needs it)
			bool          stripped = false;  // the strip decision is made (it ran, or there was nothing to strip)
			bool          added = false;
			bool          undrawn = false;   // no mask cached at the strip decision: no 3D yet (fix round "clothes after
			                                 // the outfit reset": the engine resets the outfit when the 3D comes)
			bool          watching = false;  // the clothes are settled; the job now watches the first 3D (ClothesWatch.h)
			Watch         watch;
		};

		constexpr std::uint32_t kDyingWait = 600;   // frames a body still dying (life 1) with no mask known is waited for
		constexpr std::uint32_t kEquipEvery = 15;   // frames between equip attempts while the clothes are not worn
		constexpr std::uint32_t kEquipTries = 300;  // frames after the strip decision after which a body that will not
		                                            // wear its clothes is left
		constexpr std::size_t   kMaxJobs = 256;

		std::vector<Job> g_jobs;  // main thread only

		// Moves the deaths S7 queued, and the raw masks S5 noted, into the job.
		void PopDeaths()
		{
			std::uint64_t stale = 0;  // pushed before the last save load (LoadEpoch.h): dropped
			Death         death;
			while (g_deaths.Pop(death)) {
				if (!g_loadEpoch.Current(death.epoch)) {
					++stale;
					continue;
				}
				// S7 runs once per worn piece: one job per body, the first non-zero mask kept.
				const auto it = std::find_if(g_jobs.begin(), g_jobs.end(), [&](const Job& j) { return j.id == death.id; });
				if (it != g_jobs.end()) {
					it->mask = it->mask ? it->mask : death.mask;
					continue;
				}
				if (g_jobs.size() == kMaxJobs) {
					if (g_settings.logChecks) {
						log::Line("clothes %08X skipped: %zu bodies already waiting", death.id, kMaxJobs);
					}
					continue;
				}
				Job job;
				job.id = death.id;
				job.mask = death.mask;
				g_jobs.push_back(job);
			}
			// After the deaths: a note pushed before the corrected store that S7 then read is in the queue by now.
			const std::uint64_t now = NowMs();
			Death               note;
			while (g_rawNotes.Pop(note)) {
				if (!g_loadEpoch.Current(note.epoch)) {
					++stale;
					continue;
				}
				g_notes.Add(note.id, note.mask, now, g_frame);  // the first note for a body is kept
			}
			g_notes.Tick(now, g_frame);
			if (g_settings.logChecks) {
				if (stale) {
					log::Line("clothes: %llu deaths and raw mask notes from before the load dropped", static_cast<unsigned long long>(stale));
				}
				if (const std::uint64_t dropped = g_rawNotes.TakeDropped()) {
					// A body whose note was lost uses S7's read.
					log::Line("clothes: %llu raw mask notes dropped (queue full)", static_cast<unsigned long long>(dropped));
				}
				if (const std::uint64_t evicted = g_notes.TakeEvicted()) {
					log::Line("clothes: %llu raw mask notes evicted (table of 256 full)", static_cast<unsigned long long>(evicted));
				}
				if (const std::uint64_t dropped = g_deaths.TakeDropped()) {
					log::Line("clothes: %llu deaths dropped (queue full)", static_cast<unsigned long long>(dropped));
				}
			}
		}

		void LogClothes(const Job& job, bool worn)
		{
			if (g_settings.logChecks) {
				log::Line("clothes %08X %s=%08X equipped=%d tries=%u", job.id, job.added ? "added" : "kept", job.form, worn ? 1 : 0, job.tries);
			}
		}

		// Carried clothes not worn: wear them (never a second set).
		void EquipCarried(void* actor)
		{
			engine::ObjectPair pair{};
			{
				engine::InventoryLock lock(actor);
				void* const           list = game::Ptr(actor, game::kRefr_Inventory);
				const Scan            scan = list ? ScanList(list) : Scan{};
				if (!scan.ownClothes || scan.clothesWorn) {
					return;
				}
				pair = { scan.ownClothes, scan.ownInstance };
				game::AddRef(pair.instance);
			}
			Equip(actor, pair);
			game::Release(pair.instance);
		}

		// The clothes decision (Docs/PLAN-V1.md 3.5 steps 2 to 6). Returns true when nothing more is to be done.
		bool Decide(void* actor, Job& job)
		{
			using namespace game;
			const bool            logChecks = g_settings.logChecks;
			engine::InventoryLock lock(actor);
			void* const           list = Ptr(actor, kRefr_Inventory);
			if (!list) {
				lock.Unlock();
				if (logChecks) {
					log::Line("clothes %08X skipped: no inventory", job.id);
				}
				return true;
			}
			const Scan scan = ScanList(list);
			if (!scan.suit) {
				lock.Unlock();
				if (logChecks) {
					log::Line("clothes %08X none: no suit worn", job.id);
				}
				return true;
			}
			if (scan.clothesWorn) {
				job.form = FormId(scan.ownClothes);  // for the watch of a body with no 3D yet
				job.added = false;
				lock.Unlock();
				if (logChecks) {
					log::Line("clothes %08X kept=%08X (worn)", job.id, FormId(scan.ownClothes));
				}
				return true;
			}
			if (scan.ownClothes) {
				// Carried but not worn (a death-list roll, or a set from an earlier death): wear it, never add a second.
				job.form = FormId(scan.ownClothes);
				job.added = false;
				lock.Unlock();
				EquipCarried(actor);
				return false;
			}

			void* const form = Pick(scan.suit, job.id);
			if (!form) {
				lock.Unlock();
				if (logChecks) {
					log::Line("clothes %08X none: no usable clothes form", job.id);
				}
				return true;
			}

			// As DeathDropWornArmor adds its copies (0x18DA7B8 to 0x18DA8C1) and AddObject does (0x6432DA to 0x643327).
			alignas(16) std::uint8_t item[kEntry_Size]{};
			engine::g.makeItem(item, actor, form, nullptr, 1);
			engine::g.addEntry(list, item, false, true);
			engine::ObjectPair pair{};
			const bool         added = FindAdded(list, form, pair);
			AddRef(pair.instance);
			engine::g.destroyStacks(item + kEntry_StackCount, true);
			void* const temporary = Ptr(item, kEntry_Instance);
			Put<void*>(item, kEntry_Instance, nullptr);
			Release(temporary);
			lock.Unlock();
			engine::g.inventoryChanged(actor);
			job.form = FormId(form);
			job.added = true;
			if (added) {
				Equip(actor, pair);
			}
			Release(pair.instance);
			return false;
		}

		// A mask is cached: the body's 3D has been built (only writers with 3D, or the repair job when the mask function
		// gives non-zero, which it does only with 3D, fill it; 0x18E56CD).
		bool Drawn(void* actor)
		{
			const std::uint32_t* const cache = game::MaskCache(actor);
			return cache && game::ReadMask(cache) != 0;
		}

		// The clothes phase is over. A body that had no 3D at the strip decision and has clothes is watched until its
		// first 3D and the engine's outfit reset that comes with it are past (fix round "clothes after the outfit reset").
		bool EndOrWatch(Job& job)
		{
			if (!job.undrawn || job.form == 0) {
				return true;
			}
			job.watching = true;
			return false;
		}

		// One frame of the watch (ClothesWatch.h). Returns true when the job is finished.
		bool StepWatch(void* actor, Job& job)
		{
			const bool    drawn = Drawn(actor);
			bool          worn = false;
			bool          carried = false;
			std::uint32_t form = job.form;
			if (job.watch.drawn || drawn) {  // before the first 3D the inventory is not looked at (WatchStep waits)
				engine::InventoryLock lock(actor);
				void* const           list = game::Ptr(actor, game::kRefr_Inventory);
				const Scan            scan = list ? ScanList(list) : Scan{};
				worn = scan.clothesWorn;
				carried = scan.ownClothes != nullptr;
				form = scan.ownClothes ? game::FormId(scan.ownClothes) : form;
			}
			const WatchAct act = WatchStep(job.watch, drawn, worn, carried);
			if (act == WatchAct::Wait) {
				return false;
			}
			if (act == WatchAct::Equip) {
				EquipCarried(actor);  // what is carried, never a second set
				return false;
			}
			if (g_settings.logChecks) {
				log::Line("clothes %08X after 3D: %s form=%08X re-equips=%u frames=%u", job.id, WatchActName(act), form, job.watch.equips,
				          job.watch.frames);
			}
			return true;
		}

		// One frame of one job. Returns true when the job is finished.
		bool Step(Job& job)
		{
			using namespace game;
			++job.tries;
			void* const actor = engine::g.lookupForm(job.id);
			if (!actor || FormType(actor) != kType_Actor || !Eligible(actor)) {
				if (g_settings.logChecks) {
					log::Line("clothes %08X skipped: not a dead human any more", job.id);
				}
				return true;
			}

			const bool dying = LifeState(At<std::uint32_t>(actor, kActor_State)) == 1;
			job.sawDying |= dying;
			if (!dying && !job.seenDead) {
				job.seenDead = true;
				if (g_settings.logChecks) {
					// For the self-test: how long the dying tail (life state 1) lasted after the death was queued.
					log::Line("dying %08X life1=%u frames", job.id, job.tries - 1);
				}
			}
			if (job.watching) {
				return StepWatch(actor, job);
			}

			if (!job.stripped) {
				// S5's first raw note wins over S7's read: an engine writer may have stored S5's corrected value before
				// S7 read the cache, and the note was pushed before that store (fix round 2, review finding 2).
				if (std::uint32_t noted = 0; g_notes.Take(job.id, noted)) {
					job.mask = noted;
				}
				if (job.mask == 0) {
					// Neither a note nor S7's read (fix round 3, review finding 5). The cache is never read here: after
					// the death it holds whatever S5 returned later (from 7 once the body is past dying), not the death
					// mask. S5 notes every non-zero result at life state 1 while the cache is 0, and every writer stores
					// an S5 result, so with no note the cache stayed 0 while the body was dying: the mask function was
					// not asked, or returned 0 (only without 3D, 0x18E56CD). ApplyWornVisibility runs only after a
					// writer's store, so no part was hidden by a mask at death. Nothing is stripped; the body is drawn
					// later from 7, which shows everything it wears.
					// Fix round 4 (review finding 3): wait while dying up to kDyingWait frames (a note may still come);
					// decide on the second step in a row past dying.
					job.deadSteps = dying ? 0 : job.deadSteps + 1;
					if (job.deadSteps == 1 || (job.deadSteps == 0 && job.tries < kDyingWait)) {
						return false;  // still dying, or dead for only one step: look again next frame
					}
					if (g_settings.logChecks) {
						if (job.deadSteps >= 2) {
							log::Line("strip %08X none: no mask at death (no 3D while dying), tries=%u", job.id, job.tries);
						} else {
							log::Line("strip %08X none: still dying after %u frames, no mask known, tries=%u", job.id, kDyingWait, job.tries);
						}
					}
				} else {
					strip::StripHidden(actor, job.mask);
				}
				job.stripped = true;
				job.stripTry = job.tries;
				job.undrawn = !Drawn(actor);
			}
			if (!g_settings.giveClothes) {
				return true;
			}

			if (job.form == 0 && Decide(actor, job)) {
				return EndOrWatch(job);
			}
			const bool worn = ClothesWornNow(actor);
			if (worn || job.tries - job.stripTry >= kEquipTries) {
				LogClothes(job, worn);
				return EndOrWatch(job);
			}
			// Not on the strip-decision frame itself (fix round 5): Decide already equipped this frame; first retry at +15.
			if (job.tries != job.stripTry && (job.tries - job.stripTry) % kEquipEvery == 0) {
				EquipCarried(actor);  // the engine did not take the equip yet (death still being processed)
			}
			return false;
		}
	}

	// Death thread, read lock held: a test and a queue push only. The mask is read here, at life state 1 in the death
	// drop. An engine writer may already have stored S5's corrected value by then; S5 noted the raw one before any such
	// store (NoteRawMask), and the job prefers that note.
	std::uint32_t DropRoll(void* context, void* item)
	{
		void* const object = item ? game::Ptr(item, game::kEntry_Object) : nullptr;
		if (IsArmor(object)) {
			void* const actor = game::Ptr(context, 0);
			if (Eligible(actor)) {
				const std::uint32_t* cache = game::MaskCache(actor);
				g_deaths.Push(Death{ game::FormId(actor), cache ? game::ReadMask(cache) : 0, g_loadEpoch.Now() });
				return 1;  // no copy: the worn piece itself is loot now
			}
		}
		return g_dropRoll(context, item);
	}

	std::uint32_t ResolvePools()
	{
		std::uint32_t usable = 0;
		for (std::uint32_t p = 0; p < kPoolCount; ++p) {
			g_pools[p].clear();
			for (const std::uint32_t id : g_settings.pools[p]) {
				void* const form = engine::g.lookupForm(id);
				if (!IsArmor(form) || !game::IsPlayable(form) || !ArmorHas(form, g_refs.body)) {
					log::Line("clothes: %s: %08X is not a playable ARMO with the body-apparel keyword, dropped", kPoolKeys[p], id);
					continue;
				}
				g_pools[p].push_back(form);
			}
			usable += static_cast<std::uint32_t>(g_pools[p].size());
		}
		return g_pools[kPool_Default].empty() ? 0 : usable;
	}

	void NoteRawMask(std::uint32_t id, std::uint32_t mask) { g_rawNotes.Push(Death{ id, mask, g_loadEpoch.Now() }); }

	void ClearOnLoad(std::size_t& jobs, std::size_t& notes)
	{
		jobs = g_jobs.size();
		g_jobs.clear();  // keeps the capacity: no free, no allocation
		notes = g_notes.Clear();
	}

	bool StripPending(std::uint32_t id)
	{
		return std::any_of(g_jobs.begin(), g_jobs.end(), [&](const Job& j) { return j.id == id && !j.stripped; });
	}

	void RunClothesJob()
	{
		++g_frame;
		PopDeaths();
		std::size_t kept = 0;
		for (std::size_t i = 0; i < g_jobs.size(); ++i) {
			Job& job = g_jobs[i];
			if (!Step(job)) {
				g_jobs[kept++] = job;
			} else if (job.sawDying && !job.seenDead && g_settings.logChecks) {
				// For the self-test (fix round 5): the dying tail outlasted the job, so the line above was never written.
				// Only for a job that read life state 1 (fix round 6): one ended before reading it says nothing.
				log::Line("dying %08X life1>=%u (job ended while dying)", job.id, job.tries);
			}
		}
		g_jobs.resize(kept);
	}
}
