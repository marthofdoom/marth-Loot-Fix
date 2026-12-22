#include "SelfTest_internal.h"

#include "Eligible.h"
#include "MaskFix.h"

#include <Windows.h>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <iterator>

namespace swl::selftest
{
	namespace
	{
		using namespace game;

		constexpr std::uint32_t kPirate = 0x0005432B;  // LvlCrimsonFleet_Officer (DATA), suited
		constexpr std::uint32_t kReadyRow = 30;        // frames in a row with a process and a mask (4.2)
		constexpr std::uint64_t kReadyTimeout = 600;
		constexpr std::uint64_t kSettleFrames = 400;   // a death settles with the clothes job's line, or after this
		constexpr std::uint64_t kAfterSettle = 30;     // frames waited after the clothes line before reading
		constexpr std::uint64_t kMaskWait = 300;       // frames a mask change is waited for
		// The console kill is queued (plan 3.4): it runs at the next drain of the deferred-command queue, in the same or
		// the next main-loop pass. A body still alive this many frames after the kill line: the kill did not take.
		constexpr std::uint64_t kKillRunFrames = 120;

		// Bodies handed from one test to the next (T01 -> T02 -> T03).
		struct Bodies
		{
			std::uint32_t a = 0;
			bool          aReady = false;
			bool          aDead = false;
		};
		Bodies g_bodies;

		std::string Id8(std::uint32_t id) { return Hex8(id); }

		// 1 ready, 0 waiting, -1 timed out.
		int WaitReady(Ctx& c, void* actor)
		{
			const bool ok = HasProcess(actor) && CacheOf(actor) != 0;
			c.inRow = ok ? c.inRow + 1 : 0;
			if (c.inRow >= kReadyRow) {
				return 1;
			}
			return c.In() >= kReadyTimeout ? -1 : 0;
		}

		// Console lines are queued (Console): an effect is read at a later Tick. Frames a spawn's line is waited for
		// before the test is INVALID; an actor it makes later is still registered by Sweep and removed by Cleanup.
		constexpr std::uint64_t kSpawnWait = 300;
		constexpr std::uint32_t kPhaseSpawnWait = 100;

		// Phase 0 queues the placeatme, phase kPhaseSpawnWait waits for its ticket; then phase 1 with c.body set.
		// 1 while the spawn owns the step (also on the frame it resolved and set phase 1), 0 when it does not (phase 1
		// on), -1 when it failed (`why`; an actor it makes later is still registered by Sweep and removed by Cleanup).
		int SpawnPoll(Ctx& c, std::uint32_t base, std::string& why)
		{
			if (c.phase == 0) {
				c.ticket = SpawnIssue(base);
				if (c.ticket == kNoTicket) {
					why = "spawn: an earlier spawn is still open (" + Num(OpenSpawns()) + "); its actor is still registered and removed by the cleanup";
					return -1;
				}
				c.Step("spawn queued base=%08X ticket=%u", base, c.ticket);
				c.To(kPhaseSpawnWait);
				return 1;
			}
			if (c.phase != kPhaseSpawnWait) {
				return 0;
			}
			std::uint32_t id = 0;
			const int     r = SpawnResult(c.ticket, id, why);
			if (r == 0) {
				if (c.In() >= kSpawnWait) {
					why = "spawn: placeatme had not run after " + Num(kSpawnWait) + " frames (" + Num(ConsolePending()) +
					      " console lines queued); a late actor is still removed by the cleanup";
					return -1;
				}
				return 1;
			}
			if (r < 0) {
				why = "spawn: " + why;
				return -1;
			}
			c.body = id;
			c.Step("spawn id=%08X base=%08X frames=%llu", c.body, base, static_cast<unsigned long long>(c.In()));
			c.To(1);
			return 1;
		}

		// True while the spawn owns the step; a failed spawn ends the test INVALID.
		bool SpawnStep(Ctx& c, std::uint32_t base)
		{
			std::string why;
			const int   r = SpawnPoll(c, base, why);
			if (r < 0) {
				c.End(Result::Invalid, why);
			}
			return r != 0;
		}

		void KillNow(Ctx& c)
		{
			c.mark = LineMark();
			c.killFrame = c.frame;
			c.deathFrame = 0;
			c.life1 = 0;
			c.wornFrame = 0;
			c.wornLife = 0;
			c.flag = false;
			void* const living = Fixture(c.body);
			c.wornBefore = living && WornWith(Snap(living, false), kMask_Body);
			c.wornPrev = c.wornBefore;
			c.killQueued = KillQueues();
			Kill(c.body);
			// Both lines are only queued (Console): the life state below is still the living one. The console drain
			// later in this pass runs them; the kill, made there outside the deferred-command drain, queues once more
			// and runs at 0x1886508 in the same pass (4.3). SampleDeath notes the first frame a dead state shows.
			void* const actor = Fixture(c.body);
			c.Step("kill frame=%llu queued=%d life=%u mask=%s", static_cast<unsigned long long>(c.frame), c.killQueued, actor ? LifeOf(actor) : 99u,
				Hex2(c.mask).c_str());
		}

		// One frame after a kill: the facts of 6 ("FACT death"). worn.frame is the first not-worn -> worn change of body
		// apparel (apparel already worn at the kill is no such change), counted from the kill line like queue.frames.
		// True once the clothes job wrote its line for the body, or kSettleFrames passed, or the body is still alive
		// kKillRunFrames after the kill (KillDidNotTake then ends the test INVALID).
		bool SampleDeath(Ctx& c, void* actor, std::uint64_t settle = kSettleFrames)
		{
			const std::uint32_t life = LifeOf(actor);
			if (c.deathFrame == 0 && IsDeadState(life)) {
				c.deathFrame = c.frame;
			}
			c.life1 += life == 1 ? 1u : 0u;
			const bool worn = WornWith(Snap(actor, false), kMask_Body) != nullptr;
			if (!c.flag && worn && !c.wornPrev) {
				c.flag = true;
				c.wornFrame = c.frame - c.killFrame;
				c.wornLife = life;
			}
			c.wornPrev = worn;
			if (c.deathFrame == 0 && c.frame - c.killFrame >= kKillRunFrames) {
				return true;  // the queued kill never ran
			}
			return SawLine(c.mark, "clothes " + Id8(c.body) + " ") || c.In() >= settle;
		}

		std::string QueueFrames(const Ctx& c) { return c.deathFrame ? Num(c.deathFrame - c.killFrame) : std::string("none"); }

		void FactDeath(const Ctx& c)
		{
			if (c.flag) {
				Out("FACT death id=%08X queued=%d queue.frames=%s life1.frames=%u worn.before=%d worn.frame=%llu worn.life=%u", c.body, c.killQueued,
					QueueFrames(c).c_str(), c.life1, c.wornBefore, static_cast<unsigned long long>(c.wornFrame), c.wornLife);
			} else {
				Out("FACT death id=%08X queued=%d queue.frames=%s life1.frames=%u worn.before=%d worn.frame=none worn.life=none", c.body, c.killQueued,
					QueueFrames(c).c_str(), c.life1, c.wornBefore);
			}
		}

		// After the death settled: a kill that did not take is staging, not a verdict. True when it ended the test.
		bool KillDidNotTake(Ctx& c, void* actor)
		{
			const std::uint32_t life = LifeOf(actor);
			if (IsDeadState(life)) {
				return false;
			}
			FactDeath(c);
			c.End(Result::Invalid, "kill did not take (life " + Num(life) + ", queued " + Num(c.killQueued ? 1 : 0) + ")");
			return true;
		}

		void* BodyOr(Ctx& c, Result r, const char* why)
		{
			void* const actor = Fixture(c.body);
			if (!actor) {
				c.End(r, why);
			}
			return actor;
		}

		// ------------------------------------------------------------ T00 preflight

		void T00(Ctx& c)
		{
			bool all = true;
			// The engine's main thread id (0x5E71700, stored once at startup), not the drain lock owner 0x5F43DC8 that
			// run 1 compared against (got=1160 want=0). Tick steps only there, so this guards the gate itself.
			all &= c.Check("main.thread", OnMainThread(), Num(GetCurrentThreadId()), Num(EngineMainThread()));
			Out("FACT kill.route queued=%d defers=%d drain.owner=%u thread=%u", KillQueues(), KillDefersFlag(), DrainOwner(), GetCurrentThreadId());
			all &= c.Check("mod.installed", g_flags.installed, g_flags.installed ? "1" : "0", "1");
			all &= c.Check("table.verified", g_flags.verified, g_flags.verified ? "1" : "0", "1");
			void* const         player = Player();
			const std::uint32_t handle = player ? At<std::uint32_t>(player, kRefr_Handle) : 0;
			all &= c.Check("player.handle", player && handle == PlayerHandleGlobal(), Hex8(handle), Hex8(PlayerHandleGlobal()));
			c.abortRun = !all;
			c.EndByChecks();
		}

		// ------------------------------------------------------------ T01 alive

		void T01(Ctx& c)
		{
			if (c.phase == 0) {
				g_bodies = {};
			}
			if (SpawnStep(c, kPirate)) {
				g_bodies.a = c.body;
				return;
			}
			void* const actor = BodyOr(c, Result::Invalid, "the pirate no longer resolves");
			if (!actor) {
				return;
			}
			const int ready = WaitReady(c, actor);
			if (ready < 0) {
				c.End(Result::Invalid, "no process or mask after 600 frames");
				return;
			}
			if (ready == 0) {
				return;
			}
			const Snapshot s = Snap(actor, true);
			const Item*    suit = WornWith(s, kMask_Suit);
			if (!suit) {
				c.End(Result::Invalid, "the pirate wears no suit");
				return;
			}
			const bool helmet = WornWith(s, kMask_Helmet) != nullptr, pack = WornWith(s, kMask_Pack) != nullptr;
			c.Step("ready mask=%s helmet=%d pack=%d frames=%llu", Hex2(s.cache).c_str(), helmet, pack, static_cast<unsigned long long>(c.In()));
			c.Check("mask.suit", (s.cache & kMask_Suit) != 0, Hex2(s.cache), "bit 01");
			c.Check("mask.helmet.only.worn", !(s.cache & kMask_Helmet) || helmet, Hex2(s.cache) + (helmet ? " helmet" : " no helmet"), "02 only with a helmet");
			c.Check("mask.pack.only.worn", !(s.cache & kMask_Pack) || pack, Hex2(s.cache) + (pack ? " pack" : " no pack"), "04 only with a pack");
			c.Check("not.eligible", !Eligible(actor), Eligible(actor) ? "eligible" : "not eligible", "not eligible");
			c.Check("suit.lootable", suit->lootable + 1 == suit->total, Num(suit->lootable), Num(suit->total - 1));
			g_bodies.aReady = true;
			c.EndByChecks("mask " + Hex2(s.cache));
		}

		// ------------------------------------------------------------ T02 death.suit

		void T02(Ctx& c)
		{
			if (c.phase == 0) {
				c.body = g_bodies.a;
				void* const actor = g_bodies.aReady ? Fixture(c.body) : nullptr;
				if (!actor) {
					c.End(Result::Invalid, "no living pirate from T01");
					return;
				}
				c.before = Snap(actor, true);
				c.mask = c.before.cache;
				KillNow(c);
				c.To(1);
				return;
			}
			void* const actor = BodyOr(c, Result::Fail, "the body no longer resolves");
			if (!actor) {
				return;
			}
			if (c.phase == 1) {
				if (SampleDeath(c, actor)) {
					c.To(2);
				}
				return;
			}
			if (c.In() < kAfterSettle) {
				SampleDeath(c, actor);
				return;
			}
			if (KillDidNotTake(c, actor)) {
				return;
			}
			const Snapshot    after = Snap(actor, true);
			const std::string id = Id8(c.body);
			std::string       line;
			const bool clothes = SawLine(c.mark, "clothes " + id + " added=", "equipped=1", &line) || SawLine(c.mark, "clothes " + id + " kept=", "equipped=1", &line) ||
			                     SawLine(c.mark, "clothes " + id + " kept=", "(worn)", &line);
			if (!clothes) {
				SawLine(c.mark, "clothes " + id + " ", nullptr, &line);
			}
			c.Check("clothes.line", clothes, line.empty() ? "none" : line, "added= or kept= with equipped=1");
			std::string strip;
			c.Check("no.strip", !SawLine(c.mark, "strip " + id + " item=", nullptr, &strip), strip.empty() ? "none" : strip, "none");
			c.Check("cache.unchanged", after.cache == c.mask, Hex2(after.cache), Hex2(c.mask));

			std::uint32_t worn = 0, unlisted = 0, bodyEntries = 0, bodyWorn = 0;
			std::string   notListed;
			for (const Item& it : after.items) {
				if (it.type != kType_Armor) {
					continue;
				}
				if (it.worn) {
					++worn;
					if (!it.listed) {
						++unlisted;
						notListed += " " + Hex8(it.form);
					}
				}
				if (it.bits & kMask_Body) {
					++bodyEntries;
					bodyWorn += it.worn ? 1u : 0u;
				}
			}
			c.Check("worn.listed", worn > 0 && unlisted == 0, Num(worn - unlisted) + "/" + Num(worn) + notListed, "every worn piece");
			c.Check("one.clothes.worn", bodyEntries == 1 && bodyWorn == 1, Num(bodyEntries) + " entries " + Num(bodyWorn) + " worn", "1 entries 1 worn");

			std::uint32_t rose = 0;
			std::string   which;
			for (const Item& it : c.before.items) {
				if (it.type == kType_Armor && it.worn && CarriedOf(after, it.form) > CarriedOf(c.before, it.form)) {
					++rose;
					which += " " + Hex8(it.form);
				}
			}
			c.Check("no.copy", rose == 0, Num(rose) + which, "0");
			FactDeath(c);
			g_bodies.aDead = true;
			c.EndByChecks("mask " + Hex2(c.mask) + ", life1 " + Num(c.life1) + " frames");
		}

		// ------------------------------------------------------------ T03 loot.order

		bool WasWorn(const Snapshot& s, std::uint32_t form)
		{
			for (const Item& it : s.items) {
				if (it.form == form && it.worn) {
					return true;
				}
			}
			return false;
		}

		// The plan's literal sequence (suit, helmet, pack, clothes taken from a body that wore all four). Not graded:
		// the checks use RuleForTheDead for the set actually worn.
		void FactSequence(const Ctx& c)
		{
			static constexpr char kLiteral[] = "07 0E 1C 18 18";
			Out("FACT loot.order cache=%s literal=%s held=%d", c.text.c_str(), kLiteral, c.text == kLiteral);
		}

		void T03(Ctx& c)
		{
			if (c.phase == 0) {
				c.body = g_bodies.a;
				void* const actor = g_bodies.aDead ? Fixture(c.body) : nullptr;
				if (!actor) {
					c.End(Result::Invalid, "no body from T02");
					return;
				}
				const Snapshot s = Snap(actor, false);
				for (const std::uint32_t bit : { kMask_Suit, kMask_Helmet, kMask_Pack, kMask_Body }) {
					const Item* it = WornWith(s, bit);
					if (it && std::find(c.order.begin(), c.order.end(), it->form) == c.order.end()) {
						c.order.push_back(it->form);
					}
				}
				if (c.order.empty()) {
					c.End(Result::Invalid, "the body wears nothing to take");
					return;
				}
				c.text = Hex2(s.cache);
				c.step = 0;
				c.To(1);
				return;
			}
			void* const actor = BodyOr(c, Result::Fail, "the body no longer resolves");
			if (!actor) {
				return;
			}
			const std::string n = "take" + Num(c.step + 1) + ".";
			if (c.phase == 1) {
				c.form = c.order[c.step];
				c.before = Snap(actor, false);
				c.mask = c.before.cache;
				c.flag = WasWorn(c.before, c.form);
				c.playerBefore = PlayerCount(c.form);
				c.mark = LineMark();
				std::uint32_t count = 0;
				const Take    t = TakeItem(actor, c.form, Player(), count);
				c.Step("take item=%08X worn=%d %s count=%u", c.form, c.flag, TakeName(t), count);
				if (t == Take::NoHandle) {
					c.End(Result::Invalid, "take: the engine gave no stack handle");  // engine side, not the mod's
					return;
				}
				if (t != Take::Taken) {
					c.Check((n + "taken").c_str(), false, TakeName(t), "taken");
					if (++c.step < c.order.size()) {
						c.To(1);
					} else {
						FactSequence(c);
						c.EndByChecks("cache " + c.text);
					}
					return;
				}
				NoteTaken(c.form, count);
				c.count = count;
				c.To(2);
				return;
			}
			const std::uint32_t want = RuleForTheDead(c.mask, mask::ReadWorn(actor));
			const std::uint32_t cache = CacheOf(actor);
			const std::string   s9 = "S9 unequip " + Id8(c.body) + " item=" + Hex8(c.form) + " by=player";
			const bool          s9Seen = SawLine(c.mark, s9);
			if (!((cache == want && (s9Seen || !c.flag)) || c.In() >= kMaskWait)) {
				return;
			}
			const Snapshot after = Snap(actor, false);
			c.Check((n + "cache").c_str(), cache == want, Hex2(cache), Hex2(want));
			c.Check((n + "gone.from.body").c_str(), CarriedOf(after, c.form) + c.count == CarriedOf(c.before, c.form), Num(CarriedOf(after, c.form)),
				Num(CarriedOf(c.before, c.form) - c.count));
			const std::uint32_t player = PlayerCount(c.form);
			c.Check((n + "player.got").c_str(), player == c.playerBefore + c.count, Num(player), Num(c.playerBefore + c.count));
			if (c.flag) {
				c.Check((n + "s9.line").c_str(), s9Seen, s9Seen ? "seen" : "none", s9);
			}
			std::uint32_t changed = 0;
			for (const Item& was : c.before.items) {
				if (was.form == c.form) {
					continue;
				}
				for (const Item& now : after.items) {
					if (now.object == was.object && now.instance == was.instance && (now.worn != 0) != (was.worn != 0)) {
						++changed;
					}
				}
			}
			c.Check((n + "rest.worn.unchanged").c_str(), changed == 0, Num(changed), "0");
			c.text += " " + Hex2(cache);
			if (++c.step < c.order.size()) {
				c.To(1);
			} else {
				FactSequence(c);
				c.EndByChecks("cache " + c.text);
			}
		}

		// ------------------------------------------------------------ T04 corpse.console

		void T04(Ctx& c)
		{
			if (SpawnStep(c, kPirate)) {
				return;
			}
			void* const actor = BodyOr(c, c.phase < 2 ? Result::Invalid : Result::Fail, "the body no longer resolves");
			if (!actor) {
				return;
			}
			switch (c.phase) {
			case 1:
				{
					const int ready = WaitReady(c, actor);
					if (ready < 0) {
						c.End(Result::Invalid, "no process or mask after 600 frames");
					} else if (ready > 0) {
						c.mask = CacheOf(actor);
						KillNow(c);
						c.To(2);
					}
					return;
				}
			case 2:
				if (SampleDeath(c, actor)) {
					c.To(3);
				}
				return;
			case 3:
				{
					if (c.In() < kAfterSettle) {
						SampleDeath(c, actor);
						return;
					}
					if (KillDidNotTake(c, actor)) {
						return;
					}
					FactDeath(c);
					const Snapshot s = Snap(actor, false);
					const Item*    clothes = WornWith(s, kMask_Body);
					if (!clothes) {
						c.End(Result::Invalid, "no clothes worn after the death");
						return;
					}
					c.form = clothes->form;
					c.mask = s.cache;
					c.mark = LineMark();
					Select(c.body);
					Console("unequipall");
					c.Step("unequipall mask=%s clothes=%08X", Hex2(c.mask).c_str(), c.form);
					c.To(4);
					return;
				}
			case 4:
				{
					const std::uint32_t cache = CacheOf(actor);
					if (cache != 0x18 && c.In() < kMaskWait) {
						return;
					}
					c.Check("unequipall.cache", cache == 0x18, Hex2(cache), "18");
					const std::uint32_t life = LifeOf(actor);
					const std::string   id = Id8(c.body);
					std::string         line;
					if (life == 1) {
						// Run 3: the body was still dying (life 1) here. The repair job keeps S5's request while the body is
						// dying (MaskFix.cpp RunRepairJob) and writes "mask ... by=engine" only once it finds the body past
						// dying with the cache already right; the cache of 18 above is the engine's own store of S5's value.
						// So no line can be there yet; what holds is that the mod wrote nothing to this cache.
						const bool wrote = SawLine(c.mark, "repair " + id + " ", nullptr, &line) || SawLine(c.mark, "mask " + id + " ", nullptr, &line);
						c.Check("engine.line", !wrote, wrote ? line : "none (life 1: the repair job waits)", "no mask or repair line while dying");
					} else {
						const std::string want = "mask " + id + " " + Hex2(c.mask) + "->18 by=engine";
						const bool        seen = SawLine(c.mark, want, nullptr, &line);
						if (!seen && !SawLine(c.mark, "mask " + id + " ", nullptr, &line)) {
							SawLine(c.mark, "repair " + id + " ", nullptr, &line);
						}
						c.Check("engine.line", seen, line.empty() ? "none" : line, want);
					}
					c.Step("unequipall life=%u", life);
					c.mark = LineMark();
					Select(c.body);
					Console("equipitem %X", c.form);
					c.To(5);
					return;
				}
			case 5:
				{
					const Snapshot s = Snap(actor, false);
					c.flag = WasWorn(s, c.form);
					if (c.flag || c.In() >= kMaskWait) {
						c.Step("equipitem worn=%d frames=%llu", c.flag, static_cast<unsigned long long>(c.In()));
						c.To(6);
					}
					return;
				}
			default:
				{
					if (c.In() < 60) {
						return;
					}
					const Snapshot s = Snap(actor, false);
					const bool     worn = WasWorn(s, c.form);
					c.Check("equip.clothes.worn", worn, worn ? "worn" : "not worn", "worn");
					c.Check("equip.cache.still.18", s.cache == 0x18, Hex2(s.cache), "18");
					c.EndByChecks();
					return;
				}
			}
		}

		// ============================================================ ST-B: hidden gear at death (T05 to T10)

		constexpr std::uint32_t kClothes = 0x0001D1D7;  // Clothes_Miner_Jumpsuit (DATA), body apparel
		// AVIF editor ids (DATA): ActorShouldForceHideSpacesuit_AV 0xB120E, ActorShouldForceHideSpacesuitHelmet_AV
		// 0xB120D. The mask function's condition forms test them with GetActorValue (plan 4.4).
		constexpr char kHideSuitAv[] = "ActorShouldForceHideSpacesuit_AV";
		constexpr char kHideHelmetAv[] = "ActorShouldForceHideSpacesuitHelmet_AV";
		constexpr std::uint64_t kStageWait = 300;      // frames an additem, equipitem or unequipitem on the living is waited for
		constexpr std::uint64_t kPollPlace = 120;      // plan 4.4 step 1
		constexpr std::uint64_t kPollAv = 60;          // step 2: does the value alone refresh the mask?
		constexpr std::uint64_t kPollNudge = 120;      // step 2: after the unequip and equip
		// T09: with no mask known the clothes job waits while the body is dying for up to 600 frames (Clothes.cpp
		// kDyingWait) and under tcai a console-killed body stays at life 1 (run 3), so the job's line comes after ~600.
		constexpr std::uint64_t kNoMaskSettle = 900;
		constexpr std::uint32_t kPhaseTake = 200;      // T05: the take after the death checks (above the spawn's 100)

		enum class Want : std::uint8_t
		{
			AllHidden,   // suit, helmet and pack bits clear (T05, T06, T07)
			HelmetOnly,  // mask 15: suit, pack and head shown, the helmet not (T08)
		};
		enum class Spare : std::uint8_t
		{
			None,
			After,   // T07 "found": additem one more of the worn suit's form after the spawn (appended after the worn entry)
			Before,  // T07 "earlier": then unequipitem and equipitem the suit, to get the worn entry behind the spare
		};
		// What the strip does with a hidden piece, by the layout of its object's entries (LootSearch.h FindStripEntry):
		// computed here from the snapshot, not by calling the mod's code.
		enum class Expect : std::uint8_t
		{
			Found,        // removed
			EarlierCopy,  // refused: an entry of the same object is before the worn one
			WornStack,    // refused: the worn entry holds more than one
		};
		const char* ExpectName(Expect e)
		{
			switch (e) {
			case Expect::Found: return "found";
			case Expect::EarlierCopy: return "earlier.copy";
			case Expect::WornStack: return "worn.stack";
			}
			return "?";
		}

		struct HideSpec
		{
			const char* tag;      // check name prefix ("" or "found." / "earlier.")
			bool        clothes;  // route "place" first: additem and equipitem the clothes (T05)
			Want        want;
			Spare       spare;
		};

		// One staged body (plan 4.4) from the spawn to the checks after its death. Phases of Ctx: 0 and 100 spawn, 1
		// ready, 2 spare layout, 3 clothes, 4 hide, 5 kill, 6 settle, 7 checks.
		struct Hide
		{
			HideSpec      spec{};
			std::uint32_t sub = 0;    // step inside a phase
			std::uint64_t stageFrame = 0;  // frame the staging began (after ready)
			std::uint32_t nudge = 0;  // step inside a nudge
			std::uint32_t avSet = 0;  // 1 suit value set, 2 helmet value set
			bool          nudged = false;
			std::string   route = "none";
			bool          avAlone = false;
			std::uint32_t nudgeForm = 0;
			std::uint32_t staged = 0;  // the cache when staging took: the mask the body dies with
			// T07
			std::uint32_t suitForm = 0;
			std::uint32_t carried = 0;
			Expect        expect = Expect::Found;
			const void*   wornInstance = nullptr;
			const void*   spareInstance = nullptr;
			std::string   layout;
			// at the kill
			Snapshot                   before;
			std::vector<std::uint32_t> playerForms, playerCounts;
			std::uint64_t              tap = 0;
			std::string                why;  // INVALID reason
		};

		enum class Act : std::uint8_t
		{
			AvSuit,
			AvHelmet,
			Nudge,
			Poll,
		};
		struct ActStep
		{
			Act           act;
			std::uint64_t frames;
		};
		// Plan 4.4 step 2, for the suit and then (if its bit stays set) the helmet. Step 3 (route "force", writing a
		// condition form) is not built: staging that does not take is INVALID.
		constexpr ActStep kHideAll[] = { { Act::AvSuit, 0 }, { Act::Poll, kPollAv }, { Act::Nudge, 0 }, { Act::Poll, kPollNudge },
			{ Act::AvHelmet, 0 }, { Act::Poll, kPollAv }, { Act::Nudge, 0 }, { Act::Poll, kPollNudge } };
		constexpr ActStep kHideHelmet[] = { { Act::AvHelmet, 0 }, { Act::Poll, kPollAv }, { Act::Nudge, 0 }, { Act::Poll, kPollNudge } };

		bool StagedMask(const Hide& h, std::uint32_t cache)
		{
			return cache != 0 && (h.spec.want == Want::AllHidden ? (cache & 7) == 0 : (cache & 0x1F) == 0x15);
		}

		bool WornForm(const Snapshot& s, std::uint32_t form)
		{
			for (const Item& it : s.items) {
				if (it.form == form && it.worn) {
					return true;
				}
			}
			return false;
		}

		const char* PieceName(std::uint32_t bits) { return (bits & kMask_Suit) ? "suit" : (bits & kMask_Helmet) ? "helmet" : "pack"; }

		// The entries of one object, in list order: which is worn, and what the strip will do with the worn one.
		Expect LayoutOf(const Snapshot& s, const void* object, Hide& h)
		{
			std::uint32_t n = 0, wornAt = 0, wornTotal = 0;
			bool          seenWorn = false, earlier = false;
			h.wornInstance = h.spareInstance = nullptr;
			for (const Item& it : s.items) {
				if (it.object != object) {
					continue;
				}
				++n;
				if (!seenWorn && it.worn) {
					seenWorn = true;
					wornAt = n - 1;
					wornTotal = it.total;
					h.wornInstance = it.instance;
					continue;
				}
				if (!seenWorn) {
					earlier = true;
				}
				if (!h.spareInstance) {
					h.spareInstance = it.instance;
				}
			}
			const Expect e = !seenWorn ? Expect::Found : wornTotal != 1 ? Expect::WornStack : earlier ? Expect::EarlierCopy : Expect::Found;
			h.layout = "entries=" + Num(n) + " worn.at=" + (seenWorn ? Num(wornAt) : std::string("none")) + " worn.total=" + Num(wornTotal) +
			           " earlier=" + (earlier ? "1" : "0") + " expect=" + ExpectName(e);
			return e;
		}

		// The strip's verdict on one body (T05 to T08): every worn suit, helmet or pack none of whose bits is set in the
		// mask it died with gets one `strip <id> item=` line; a removed one is gone by exactly one, no longer worn, its
		// removal call wrote no world reference (out handle 0), and nothing of it reached the player; a refused one is
		// all still there. No other piece gets a line.
		void CheckStrip(Ctx& c, const Hide& h, const Snapshot& after)
		{
			const std::string              p = h.spec.tag;
			const std::string              id = Id8(c.body);
			const std::vector<std::string> lines = LinesSince(c.mark, "strip " + id + " item=");
			std::uint32_t                  want = 0;
			for (const Item& it : h.before.items) {
				if (it.type != kType_Armor || !it.worn || !PieceHidden(it.bits, h.staged)) {
					continue;
				}
				++want;
				const Expect      e = h.spec.spare != Spare::None && it.form == h.suitForm ? h.expect : Expect::Found;
				const std::string n = p + PieceName(it.bits) + ".";
				const std::string start = "strip " + id + " item=" + Hex8(it.form) + " bit=";
				std::string       line;
				for (const std::string& l : lines) {
					if (l.compare(0, start.size(), start) == 0) {
						line = l;
						break;
					}
				}
				const std::uint32_t was = CarriedOf(h.before, it.form), now = CarriedOf(after, it.form);
				std::uint32_t       out = kNoHandle;
				const bool          called = StripTapOf(h.tap, c.body, it.form, out);
				if (e == Expect::Found) {
					c.Check((n + "line").c_str(), !line.empty() && line.find("FAILED") == std::string::npos, line.empty() ? "none" : line, start + "<n>");
					c.Check((n + "removed.one").c_str(), now + 1 == was, Num(now), Num(was - 1));
					c.Check((n + "not.worn").c_str(), !WornForm(after, it.form), WornForm(after, it.form) ? "worn" : "not worn", "not worn");
					c.Check((n + "no.world.ref").c_str(), called && out == 0, called ? Hex8(out) : "no removal call", "out handle 00000000");
				} else {
					const char* text = e == Expect::EarlierCopy ? "FAILED: an entry of the same object is before the worn one" : "FAILED: worn entry holds";
					c.Check((n + "refused.line").c_str(), line.find(text) != std::string::npos, line.empty() ? "none" : line, text);
					// Nothing deleted: the same total and every entry of the object still there (instances compared).
					std::uint32_t missing = 0;
					for (const Item& w : h.before.items) {
						if (w.object != it.object) {
							continue;
						}
						bool there = false;
						for (const Item& a : after.items) {
							there |= a.object == w.object && a.instance == w.instance;
						}
						missing += there ? 0u : 1u;
					}
					c.Check((n + "nothing.deleted").c_str(), now == was && missing == 0, Num(now) + " carried, " + Num(missing) + " entries gone",
						Num(was) + " carried, 0 entries gone");
					c.Check((n + "still.worn").c_str(), WornForm(after, it.form), WornForm(after, it.form) ? "worn" : "not worn", "worn");
					c.Check((n + "no.removal.call").c_str(), !called, called ? "called, out " + Hex8(out) : "none", "none");
				}
				std::uint32_t playerWas = 0;
				for (std::size_t i = 0; i < h.playerForms.size(); ++i) {
					playerWas = h.playerForms[i] == it.form ? h.playerCounts[i] : playerWas;
				}
				const std::uint32_t player = PlayerCount(it.form);
				c.Check((n + "player.unchanged").c_str(), player == playerWas, Num(player), Num(playerWas));
			}
			c.Check((p + "strip.lines").c_str(), lines.size() == want, Num(lines.size()) + (lines.empty() ? "" : " (" + lines.back() + ")"), Num(want));
		}

		// The death's own checks after the settle, before any take (T05 to T08).
		void CheckDeath(Ctx& c, const Hide& h, void* actor)
		{
			const std::string p = h.spec.tag;
			const std::string id = Id8(c.body);
			const Snapshot    after = Snap(actor, true);
			CheckStrip(c, h, after);
			c.Check((p + "cache.unchanged").c_str(), after.cache == h.staged, Hex2(after.cache), Hex2(h.staged));
			std::string line;
			if (h.spec.want == Want::HelmetOnly) {
				// T08: the suit is shown and stays: the clothes job adds and wears one set under it.
				for (const std::uint32_t bit : { kMask_Suit, kMask_Pack }) {
					const Item* it = WornWith(after, bit);
					c.Check((p + (bit == kMask_Suit ? "suit" : "pack") + ".worn.listed").c_str(), it && it->listed,
						it ? (it->listed ? "worn, listed" : "worn, not listed") : "not worn", "worn, listed");
				}
				const bool added = SawLine(c.mark, "clothes " + id + " added=", "equipped=1", &line);
				if (!added) {
					SawLine(c.mark, "clothes " + id + " ", nullptr, &line);
				}
				c.Check((p + "clothes.added.worn").c_str(), added, line.empty() ? "none" : line, "clothes " + id + " added=<form> equipped=1");
				c.Check((p + "cache.15").c_str(), after.cache == 0x15, Hex2(after.cache), "15");
				return;
			}
			const bool suitStays = h.spec.spare != Spare::None && h.expect != Expect::Found;
			if (h.spec.clothes) {
				// T05: the clothes the body wore stay, nothing is added.
				const bool added = SawLine(c.mark, "clothes " + id + " added=", nullptr, &line);
				c.Check((p + "no.clothes.added").c_str(), !added, added ? line : "none", "no clothes " + id + " added=");
				const Item* worn = WornWith(after, kMask_Body);
				c.Check((p + "clothes.listed").c_str(), worn && worn->listed, worn ? (worn->listed ? "worn, listed" : "worn, not listed") : "not worn",
					"worn, listed");
			} else if (!suitStays) {
				// T06 (and T07 when the suit went): no suit left, so the clothes job adds nothing.
				const bool none = SawLine(c.mark, "clothes " + id + " none: no suit worn", nullptr, &line);
				if (!none) {
					SawLine(c.mark, "clothes " + id + " ", nullptr, &line);
				}
				c.Check((p + "clothes.none").c_str(), none, line.empty() ? "none" : line, "clothes " + id + " none: no suit worn");
				if (h.spec.spare == Spare::None) {
					c.Check((p + "cache.18").c_str(), after.cache == 0x18, Hex2(after.cache), "18");
				}
			}
			if (h.spec.spare != Spare::None && h.expect == Expect::Found) {
				// T07 found: the spare is what is left of the suit's form, unworn.
				std::uint32_t entries = 0, worn = 0;
				const void*   instance = nullptr;
				for (const Item& it : after.items) {
					if (it.form == h.suitForm) {
						++entries;
						worn += it.worn ? 1u : 0u;
						instance = it.instance;
					}
				}
				c.Check((p + "spare.left").c_str(), CarriedOf(after, h.suitForm) == 1 && entries == 1 && worn == 0 && instance == h.spareInstance,
					Num(CarriedOf(after, h.suitForm)) + " carried, " + Num(entries) + " entries, " + Num(worn) + " worn, " +
						(instance == h.spareInstance ? "the spare's instance" : "another instance"),
					"1 carried, 1 entries, 0 worn, the spare's instance");
			}
		}

		// Plan 4.4 staging, one frame. 1 staged (h.staged set), 0 running, -1 INVALID (h.why).
		int StageHide(Ctx& c, Hide& h, void* actor)
		{
			const std::uint32_t cache = CacheOf(actor);
			if (StagedMask(h, cache)) {
				h.staged = cache;
				return 1;
			}
			const ActStep* steps = h.spec.want == Want::AllHidden ? kHideAll : kHideHelmet;
			const std::size_t count = h.spec.want == Want::AllHidden ? std::size(kHideAll) : std::size(kHideHelmet);
			if (h.sub >= count) {
				h.why = "staging did not hide: mask " + Hex2(cache) + " after setav" + ((h.avSet & 1) ? " suit" : "") + ((h.avSet & 2) ? " helmet" : "") +
				        (h.nudged ? " and the nudge" : " (no nudge: nothing to unequip)") + "; route force not built";
				return -1;
			}
			const ActStep& a = steps[h.sub];
			switch (a.act) {
			case Act::AvSuit:
			case Act::AvHelmet:
				Select(c.body);
				Console("setav %s 1", a.act == Act::AvSuit ? kHideSuitAv : kHideHelmetAv);
				h.avSet |= a.act == Act::AvSuit ? 1u : 2u;
				h.route = "av";
				c.Step("setav %s 1 mask=%s", a.act == Act::AvSuit ? kHideSuitAv : kHideHelmetAv, Hex2(cache).c_str());
				++h.sub;
				c.To(4);
				return 0;
			case Act::Poll:
				if (c.In() >= a.frames) {
					++h.sub;
					c.To(4);
				}
				return 0;
			case Act::Nudge:
				break;
			}
			// The equip core is a mask writer (0x19A2386 to 0x19A23DC): unequipitem and equipitem one worn piece.
			if (h.nudgeForm == 0) {
				++h.sub;
				c.To(4);
				return 0;
			}
			const bool worn = WornForm(Snap(actor, false), h.nudgeForm);
			switch (h.nudge) {
			case 0:
				Select(c.body);
				Console("unequipitem %X", h.nudgeForm);
				c.Step("nudge unequipitem %08X mask=%s", h.nudgeForm, Hex2(cache).c_str());
				h.nudge = 1;
				h.nudged = true;
				c.To(4);
				return 0;
			case 1:
				if (worn && c.In() < kStageWait) {
					return 0;
				}
				Select(c.body);
				Console("equipitem %X", h.nudgeForm);
				c.Step("nudge equipitem %08X unequipped=%d frames=%llu", h.nudgeForm, !worn, static_cast<unsigned long long>(c.In()));
				h.nudge = 2;
				c.To(4);
				return 0;
			default:
				if (!worn && c.In() < kStageWait) {
					return 0;
				}
				if (!worn) {
					h.why = "nudge: " + Hex8(h.nudgeForm) + " not worn again after equipitem (" + Num(kStageWait) + " frames)";
					return -1;
				}
				h.nudge = 0;
				++h.sub;
				c.To(4);
				return 0;
			}
		}

		enum class Run : std::uint8_t
		{
			Running,
			Done,     // the death checks are made
			Invalid,  // h.why
		};

		// One hidden-gear body from the spawn to its death checks (T05 to T08).
		Run HideStep(Ctx& c, Hide& h)
		{
			{
				const int r = SpawnPoll(c, kPirate, h.why);
				if (r < 0) {
					return Run::Invalid;
				}
				if (r > 0) {
					return Run::Running;
				}
			}
			void* const actor = Fixture(c.body);
			if (!actor) {
				h.why = "the body no longer resolves";
				if (c.phase < 6) {
					return Run::Invalid;  // before the kill: staging
				}
				c.Check((std::string(h.spec.tag) + "body.resolves").c_str(), false, "gone", Hex8(c.body));
				return Run::Done;
			}
			switch (c.phase) {
			case 1:
				{
					const int ready = WaitReady(c, actor);
					if (ready < 0) {
						h.why = "no process or mask after 600 frames";
						return Run::Invalid;
					}
					if (ready == 0) {
						return Run::Running;
					}
					const Snapshot s = Snap(actor, false);
					if (!WornWith(s, kMask_Suit) || (h.spec.want == Want::HelmetOnly && !(WornWith(s, kMask_Helmet) && WornWith(s, kMask_Pack)))) {
						h.why = h.spec.want == Want::HelmetOnly ? "the pirate does not wear suit, helmet and pack" : "the pirate wears no suit";
						return Run::Invalid;
					}
					const Item* pack = WornWith(s, kMask_Pack);
					const Item* helmet = WornWith(s, kMask_Helmet);
					h.nudgeForm = h.spec.clothes ? kClothes : pack ? pack->form : helmet ? helmet->form : 0;
					c.Step("ready mask=%s nudge=%08X", Hex2(s.cache).c_str(), h.nudgeForm);
					h.sub = 0;
					h.stageFrame = c.frame;
					c.To(h.spec.spare != Spare::None ? 2 : h.spec.clothes ? 3 : 4);
					return Run::Running;
				}
			case 2:
				{
					// T07: a second copy of the worn suit's form.
					const Snapshot s = Snap(actor, false);
					const bool     worn = h.suitForm && WornForm(s, h.suitForm);
					switch (h.sub) {
					case 0:
						{
							const Item* suit = WornWith(s, kMask_Suit);
							h.suitForm = suit->form;
							h.carried = CarriedOf(s, h.suitForm);
							Select(c.body);
							Console("additem %X 1", h.suitForm);
							c.Step("spare additem %08X carried=%u", h.suitForm, h.carried);
							h.sub = 1;
							c.To(2);
							return Run::Running;
						}
					case 1:
						if (CarriedOf(s, h.suitForm) != h.carried + 1) {
							if (c.In() >= kStageWait) {
								h.why = "additem of the spare did not take (carried " + Num(CarriedOf(s, h.suitForm)) + ")";
								return Run::Invalid;
							}
							return Run::Running;
						}
						if (h.spec.spare == Spare::After) {
							h.sub = 9;
							break;
						}
						Select(c.body);
						Console("unequipitem %X", h.suitForm);
						c.Step("spare unequipitem %08X", h.suitForm);
						h.sub = 2;
						c.To(2);
						return Run::Running;
					case 2:
						if (worn && c.In() < kStageWait) {
							return Run::Running;
						}
						if (worn) {
							h.why = "unequipitem of the suit did not take";
							return Run::Invalid;
						}
						Select(c.body);
						Console("equipitem %X", h.suitForm);
						c.Step("spare equipitem %08X", h.suitForm);
						h.sub = 3;
						c.To(2);
						return Run::Running;
					case 3:
						if (!worn && c.In() < kStageWait) {
							return Run::Running;
						}
						if (!worn) {
							h.why = "equipitem of the suit did not take";
							return Run::Invalid;
						}
						h.sub = 9;
						break;
					default:
						break;
					}
					const Item* suit = WornWith(s, kMask_Suit);
					h.expect = LayoutOf(s, suit ? suit->object : nullptr, h);
					c.Step("spare layout suit=%08X %s", h.suitForm, h.layout.c_str());
					h.sub = 0;
					c.To(4);
					return Run::Running;
				}
			case 3:
				{
					// Route "place" (plan 4.4 step 1): clothes on the living; in a breathable place the suit bit clears.
					const Snapshot s = Snap(actor, false);
					switch (h.sub) {
					case 0:
						h.carried = CarriedOf(s, kClothes);
						Select(c.body);
						Console("additem %X 1", kClothes);
						c.Step("clothes additem %08X", kClothes);
						h.sub = 1;
						c.To(3);
						return Run::Running;
					case 1:
						if (CarriedOf(s, kClothes) <= h.carried) {
							if (c.In() >= kStageWait) {
								h.why = "additem of the clothes did not take";
								return Run::Invalid;
							}
							return Run::Running;
						}
						Select(c.body);
						Console("equipitem %X", kClothes);
						c.Step("clothes equipitem %08X", kClothes);
						h.sub = 2;
						c.To(3);
						return Run::Running;
					case 2:
						if (!WornForm(s, kClothes)) {
							if (c.In() >= kStageWait) {
								h.why = "equipitem of the clothes did not take";
								return Run::Invalid;
							}
							return Run::Running;
						}
						c.Step("clothes worn frames=%llu mask=%s", static_cast<unsigned long long>(c.In()), Hex2(s.cache).c_str());
						h.sub = 3;
						c.To(3);
						return Run::Running;
					default:
						if (StagedMask(h, s.cache)) {
							h.route = "place";
							h.staged = s.cache;
							c.To(5);
							return Run::Running;
						}
						if (c.In() >= kPollPlace) {
							h.sub = 0;
							c.To(4);
						}
						return Run::Running;
					}
				}
			case 4:
				{
					const int r = StageHide(c, h, actor);
					if (r < 0) {
						return Run::Invalid;
					}
					if (r > 0) {
						h.avAlone = h.route == "av" && !h.nudged;
						c.To(5);
					}
					return Run::Running;
				}
			case 5:
				{
					// Staged: verify once more, then the snapshot and the kill in the same frame.
					h.before = Snap(actor, true);
					if (!StagedMask(h, h.before.cache)) {
						h.why = "the staged mask did not hold: " + Hex2(h.before.cache);
						return Run::Invalid;
					}
					h.staged = h.before.cache;
					c.Step("staged route=%s mask=%s frames=%llu", h.route.c_str(), Hex2(h.staged).c_str(), static_cast<unsigned long long>(c.frame - h.stageFrame));
					Out("FACT hide route=%s av.alone=%d id=%08X mask=%s", h.route.c_str(), h.avAlone, c.body, Hex2(h.staged).c_str());
					h.playerForms.clear();
					h.playerCounts.clear();
					for (const Item& it : h.before.items) {
						if (it.type == kType_Armor && it.worn) {
							h.playerForms.push_back(it.form);
							h.playerCounts.push_back(PlayerCount(it.form));
						}
					}
					h.tap = StripTapMark();
					c.mask = h.staged;
					c.inRow = 0;
					KillNow(c);
					c.To(6);
					return Run::Running;
				}
			case 6:
				if (SampleDeath(c, actor)) {
					c.To(7);
				}
				return Run::Running;
			default:
				{
					if (c.In() < kAfterSettle) {
						SampleDeath(c, actor);
						return Run::Running;
					}
					FactDeath(c);
					const std::uint32_t life = LifeOf(actor);
					if (!IsDeadState(life)) {
						h.why = "kill did not take (life " + Num(life) + ", queued " + Num(c.killQueued ? 1 : 0) + ")";
						return Run::Invalid;
					}
					CheckDeath(c, h, actor);
					return Run::Done;
				}
			}
		}

		Hide g_hide[2];

		// ------------------------------------------------------------ T05 hidden.suit

		void T05(Ctx& c)
		{
			Hide& h = g_hide[0];
			if (c.phase == 0 && c.step == 0) {
				h = Hide{};
				h.spec = { "", true, Want::AllHidden, Spare::None };
				c.step = 1;
			}
			if (c.phase < kPhaseTake) {
				const Run r = HideStep(c, h);
				if (r == Run::Invalid) {
					c.End(c.bad ? Result::Fail : Result::Invalid, h.why);
				} else if (r == Run::Done) {
					c.To(kPhaseTake);
				}
				return;
			}
			void* const actor = BodyOr(c, Result::Fail, "the body no longer resolves");
			if (!actor) {
				return;
			}
			if (c.phase == kPhaseTake) {
				// Take the clothes, as quick loot does (4.5): then nothing is worn and the body shows its skin.
				const Item* clothes = WornWith(Snap(actor, false), kMask_Body);
				if (!clothes) {
					c.Check("take.clothes.worn", false, "not worn", "worn");
					c.EndByChecks("route " + h.route);
					return;
				}
				c.form = clothes->form;
				c.before = Snap(actor, false);
				c.mask = c.before.cache;
				c.playerBefore = PlayerCount(c.form);
				c.mark = LineMark();
				std::uint32_t count = 0;
				const Take    t = TakeItem(actor, c.form, Player(), count);
				c.Step("take item=%08X %s count=%u", c.form, TakeName(t), count);
				if (t != Take::Taken) {
					c.Check("take.taken", false, TakeName(t), "taken");
					c.EndByChecks("route " + h.route);
					return;
				}
				NoteTaken(c.form, count);
				c.count = count;
				c.To(kPhaseTake + 1);
				return;
			}
			const std::uint32_t cache = CacheOf(actor);
			const bool          s9 = SawLine(c.mark, "S9 unequip " + Id8(c.body) + " item=" + Hex8(c.form) + " by=player");
			if (!((cache == 0x18 && s9) || c.In() >= kMaskWait)) {
				return;
			}
			const Snapshot after = Snap(actor, false);
			std::uint32_t  worn = 0;
			std::string    which;
			for (const Item& it : after.items) {
				if (it.type == kType_Armor && it.worn) {
					++worn;
					which += " " + Hex8(it.form);
				}
			}
			c.Check("take.s9.line", s9, s9 ? "seen" : "none", "S9 unequip " + Id8(c.body) + " item=" + Hex8(c.form) + " by=player");
			c.Check("take.cache.18", cache == 0x18, Hex2(cache), "18");
			c.Check("take.nothing.worn", worn == 0, Num(worn) + which, "0");
			const std::uint32_t player = PlayerCount(c.form);
			c.Check("take.player.got", player == c.playerBefore + c.count, Num(player), Num(c.playerBefore + c.count));
			c.EndByChecks("route " + h.route + ", mask " + Hex2(h.staged));
		}

		// ------------------------------------------------------------ T06 hidden.noclothes, T08 hidden.helmet

		void OneHidden(Ctx& c, const HideSpec& spec)
		{
			Hide& h = g_hide[0];
			if (c.phase == 0 && c.step == 0) {
				h = Hide{};
				h.spec = spec;
				c.step = 1;
			}
			const Run r = HideStep(c, h);
			if (r == Run::Invalid) {
				c.End(c.bad ? Result::Fail : Result::Invalid, h.why);
			} else if (r == Run::Done) {
				c.EndByChecks("route " + h.route + ", mask " + Hex2(h.staged));
			}
		}

		void T06(Ctx& c) { OneHidden(c, { "", false, Want::AllHidden, Spare::None }); }
		void T08(Ctx& c) { OneHidden(c, { "", false, Want::HelmetOnly, Spare::None }); }

		// ------------------------------------------------------------ T07 hidden.spare

		// Two bodies in turn: "found" (spare after the worn suit: the strip removes the worn one, the spare stays) and
		// "earlier" (the worn suit behind a spare: the strip refuses and deletes nothing). The layout each one actually
		// got decides what is expected of it; a case whose layout is not the one asked for leaves the row INVALID
		// unless a check failed.
		void T07(Ctx& c)
		{
			const std::uint32_t k = c.step >= 2 ? 1u : 0u;  // step: 0 new, 1 found running, 2 earlier new, 3 earlier running
			Hide&               h = g_hide[k];
			if (c.step == 0 || c.step == 2) {
				h = Hide{};
				h.spec = k == 0 ? HideSpec{ "found.", false, Want::AllHidden, Spare::After } : HideSpec{ "earlier.", false, Want::AllHidden, Spare::Before };
				c.phase = 0;
				c.phaseFrame = c.frame;
				c.inRow = 0;
				++c.step;
			}
			const Run r = HideStep(c, h);
			if (r == Run::Running) {
				return;
			}
			if (r == Run::Invalid) {
				h.why = h.why.empty() ? "invalid" : h.why;
			} else {
				const Expect asked = k == 0 ? Expect::Found : Expect::EarlierCopy;
				h.why = h.expect == asked ? "" : std::string("layout ") + ExpectName(h.expect) + ", not " + ExpectName(asked) + " (" + h.layout + ")";
			}
			if (k == 0) {
				c.step = 2;
				return;
			}
			std::string reason;
			bool        invalid = false;
			for (std::uint32_t i = 0; i < 2; ++i) {
				const Hide& x = g_hide[i];
				reason += std::string(i ? "; " : "") + (i ? "earlier: " : "found: ") + (x.why.empty() ? std::string(ExpectName(x.expect)) + " ok" : x.why);
				invalid |= !x.why.empty();
			}
			if (c.bad == 0 && invalid) {
				c.End(Result::Invalid, reason);
			} else {
				c.EndByChecks(reason);
			}
		}

		// ------------------------------------------------------------ T09 death.no3d

		void T09(Ctx& c)
		{
			if (SpawnStep(c, kPirate) && c.phase != 1) {
				return;  // phase 1 was set this frame: kill in the same Tick as the spawn's resolution (plan 4.9)
			}
			void* const actor = BodyOr(c, c.phase < 2 ? Result::Invalid : Result::Fail, "the body no longer resolves");
			if (!actor) {
				return;
			}
			if (c.phase == 1) {
				c.before = Snap(actor, true);
				c.mask = c.before.cache;
				c.Step("before the kill: process=%d cache=%s items=%zu", c.before.process, Hex2(c.before.cache).c_str(), c.before.items.size());
				if (c.before.process && c.before.cache != 0) {
					c.End(Result::Invalid, "not staged: the cache is already " + Hex2(c.before.cache) + " one frame after the spawn");
					return;
				}
				c.count = static_cast<std::uint32_t>(StripTapMark());
				KillNow(c);
				c.To(2);
				return;
			}
			if (c.phase == 2) {
				if (SampleDeath(c, actor, kNoMaskSettle)) {
					c.To(3);
				}
				return;
			}
			if (c.In() < kAfterSettle) {
				SampleDeath(c, actor, kNoMaskSettle);
				return;
			}
			if (KillDidNotTake(c, actor)) {
				return;
			}
			FactDeath(c);
			const std::string id = Id8(c.body);
			const Snapshot    after = Snap(actor, true);
			std::string       none;
			const bool        noMask = SawLine(c.mark, "strip " + id + " none:", nullptr, &none);
			const std::vector<std::string> lines = LinesSince(c.mark, "strip " + id + " item=");
			// Every piece named by a strip line without FAILED is gone by one, with no world reference; every other piece
			// the body carried at the kill (or got since: the outfit may come with the 3D) is still there.
			std::vector<std::uint32_t> removed;
			std::uint32_t              notListed = 0;
			for (const std::string& l : lines) {
				const std::size_t at = l.find("item=");
				const auto        form = static_cast<std::uint32_t>(std::strtoul(l.c_str() + at + 5, nullptr, 16));
				if (l.find("FAILED") != std::string::npos) {
					continue;
				}
				removed.push_back(form);
				std::uint32_t out = kNoHandle;
				const bool    called = StripTapOf(c.count, c.body, form, out);
				c.Check(("removed." + Hex8(form) + ".not.worn").c_str(), !WornForm(after, form), WornForm(after, form) ? "worn" : "not worn", "not worn");
				c.Check(("removed." + Hex8(form) + ".no.world.ref").c_str(), called && out == 0, called ? Hex8(out) : "no removal call", "out handle 00000000");
			}
			std::uint32_t changed = 0;
			std::string   which;
			for (const Item& it : c.before.items) {
				if (it.type == kType_Armor && std::find(removed.begin(), removed.end(), it.form) == removed.end() &&
				    CarriedOf(after, it.form) < CarriedOf(c.before, it.form)) {
					++changed;
					which += " " + Hex8(it.form);
				}
			}
			c.Check("nothing.else.removed", changed == 0, Num(changed) + which, "0");
			std::uint32_t worn = 0;
			std::string   unlisted;
			for (const Item& it : after.items) {
				if (it.type == kType_Armor && it.worn) {
					++worn;
					if (!it.listed) {
						++notListed;
						unlisted += " " + Hex8(it.form);
					}
				}
			}
			c.Check("worn.listed", notListed == 0, Num(worn - notListed) + "/" + Num(worn) + unlisted, "every worn piece");
			const std::uint32_t life = LifeOf(actor);
			std::string         kind = noMask ? none.substr(none.find("none:")) : lines.empty() ? "mask known, nothing hidden" : Num(lines.size()) + " strip lines";
			if (noMask && !lines.empty()) {
				c.Check("one.decision", false, "a none line and " + Num(lines.size()) + " strip lines", "one or the other");
			}
			if (noMask && life != 1 && after.cache != 0) {
				// Past dying, no mask at death: the body is drawn from 7 (MaskBase), which shows everything it wears.
				const std::uint32_t want = RuleForTheDead(0x07, mask::ReadWorn(actor));
				c.Check("cache.rule.from.7", after.cache == want, Hex2(after.cache), Hex2(want));
			} else {
				c.Step("cache=%s life=%u (not graded: %s)", Hex2(after.cache).c_str(), life, life == 1 ? "still dying, the engine's value" : noMask ? "no cache" : "a mask was known");
			}
			c.EndByChecks(kind + ", cache at kill " + Hex2(c.mask));
		}

		// ------------------------------------------------------------ T10 resurrect

		std::uint32_t CountWith(const Snapshot& s, std::uint32_t bit)
		{
			std::uint32_t n = 0;
			for (const Item& it : s.items) {
				n += it.type == kType_Armor && (it.bits & bit) ? it.total : 0u;
			}
			return n;
		}

		void T10(Ctx& c)
		{
			if (SpawnStep(c, kPirate)) {
				return;
			}
			void* const actor = BodyOr(c, c.phase < 2 ? Result::Invalid : Result::Fail, "the body no longer resolves");
			if (!actor) {
				return;
			}
			switch (c.phase) {
			case 1:
				{
					const int ready = WaitReady(c, actor);
					if (ready < 0) {
						c.End(Result::Invalid, "no process or mask after 600 frames");
					} else if (ready > 0) {
						c.mask = CacheOf(actor);
						KillNow(c);
						c.To(2);
					}
					return;
				}
			case 2:
				if (SampleDeath(c, actor)) {
					c.To(3);
				}
				return;
			case 3:
				if (c.In() < kAfterSettle) {
					SampleDeath(c, actor);
					return;
				}
				if (KillDidNotTake(c, actor)) {
					return;
				}
				FactDeath(c);
				c.before = Snap(actor, false);  // after the first death
				Select(c.body);
				Console("resurrect");
				c.Step("resurrect life=%u suits=%u clothes=%u", LifeOf(actor), CountWith(c.before, kMask_Suit), CountWith(c.before, kMask_Body));
				c.inRow = 0;
				c.To(4);
				return;
			case 4:
				{
					if (LifeOf(actor) != 0) {
						c.inRow = 0;
						if (c.In() >= kStageWait) {
							c.End(Result::Invalid, "resurrect did not take (life " + Num(LifeOf(actor)) + " after " + Num(kStageWait) + " frames)");
						}
						return;
					}
					const int ready = WaitReady(c, actor);
					if (ready < 0) {
						c.End(Result::Invalid, "alive again, but no process or mask after 600 frames");
					} else if (ready > 0) {
						const Snapshot s = Snap(actor, false);
						Out("FACT resurrect suits.before=%u suits.after=%u clothes.before=%u clothes.after=%u", CountWith(c.before, kMask_Suit),
							CountWith(s, kMask_Suit), CountWith(c.before, kMask_Body), CountWith(s, kMask_Body));
						c.before = s;  // at the second death
						c.mask = s.cache;
						KillNow(c);
						c.To(5);
					}
					return;
				}
			case 5:
				if (SampleDeath(c, actor)) {
					c.To(6);
				}
				return;
			default:
				{
					if (c.In() < kAfterSettle) {
						SampleDeath(c, actor);
						return;
					}
					if (KillDidNotTake(c, actor)) {
						return;
					}
					FactDeath(c);
					const Snapshot      after = Snap(actor, false);
					const std::string   id = Id8(c.body);
					const std::uint32_t carried = CountWith(c.before, kMask_Body), now = CountWith(after, kMask_Body);
					std::string         line;
					const bool          kept = SawLine(c.mark, "clothes " + id + " kept=", nullptr, &line);
					const bool          added = !kept && SawLine(c.mark, "clothes " + id + " added=", nullptr, &line);
					if (!kept && !added) {
						SawLine(c.mark, "clothes " + id + " ", nullptr, &line);
					}
					c.Check("second.death.line", kept || (added && carried == 0), line.empty() ? "none" : line + " (carried " + Num(carried) + ")",
						"kept=, or added= only with no body apparel carried");
					c.Check("one.set.per.death", now <= carried + 1 && (carried == 0 || now == carried), Num(carried) + " -> " + Num(now),
						carried == 0 ? "at most 1" : Num(carried));
					c.EndByChecks(std::string(kept ? "kept" : added ? "added" : "no line") + ", clothes carried " + Num(carried) + " -> " + Num(now));
					return;
				}
			}
		}
	}

	const TestDef kTests[] = {
		{ "T00", "preflight", &T00, nullptr },
		{ "T01", "alive", &T01, nullptr },
		{ "T02", "death.suit", &T02, "T01" },
		{ "T03", "loot.order", &T03, "T02" },
		{ "T04", "corpse.console", &T04, nullptr },
		{ "T05", "hidden.suit", &T05, nullptr },
		{ "T06", "hidden.noclothes", &T06, nullptr },
		{ "T07", "hidden.spare", &T07, nullptr },
		{ "T08", "hidden.helmet", &T08, nullptr },
		{ "T09", "death.no3d", &T09, nullptr },
		{ "T10", "resurrect", &T10, nullptr },
	};
	const std::size_t kTestCount = std::size(kTests);
}
