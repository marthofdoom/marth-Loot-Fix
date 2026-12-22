#include "SelfTest_internal.h"

#include "ClothesWatch.h"
#include "Eligible.h"
#include "MaskFix.h"

#include <Windows.h>

#include <algorithm>
#include <chrono>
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
					On(c.body, "unequipall");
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
					On(c.body, "equipitem %X", c.form);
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
		// T09, fix round "clothes after the outfit reset": frames the clothes job's watch line is waited for after the
		// settle (first 3D, then clothes::kWatchSettle, then at most kWatchEquips equips kWatchEquipEvery apart).
		constexpr std::uint64_t kWatchWait = 900;
		static_assert(kWatchWait > clothes::kWatchSettle + clothes::kWatchEquips * clothes::kWatchEquipEvery + 600);
		constexpr std::uint32_t kPhaseTake = 200;      // T05: the take after the death checks (above the spawn's 100)

		enum class Want : std::uint8_t
		{
			AllHidden,   // suit, helmet and pack bits clear (T05, T06, T07)
			HelmetOnly,  // mask 15: suit, pack and head shown, the helmet not (T08)
		};
		enum class Spare : std::uint8_t
		{
			None,
			Stack,    // T07 body 1: additem one more of the worn suit's form; it stacks into the worn entry (run 4)
			Restack,  // T07 body 2: then unequipitem and equipitem the suit (run 4: the whole stack is worn again)
		};
		// What the strip does with a hidden piece, by the layout of its object's entries (LootSearch.h FindStripEntry):
		// computed here from the snapshot at the kill, not by calling the mod's code.
		enum class Expect : std::uint8_t
		{
			Found,        // removed: one copy, unworn after
			Stacked,      // one copy of the worn stack deleted (owner ruling 2026-12-21), then the rest unequipped: unworn loot
			EarlierCopy,  // refused: an entry of the same object is before the worn one
			NotWorn,      // refused: no worn entry of the pair, or its stacks sum to 0 (review finding 1)
		};
		const char* ExpectName(Expect e)
		{
			switch (e) {
			case Expect::Found: return "found";
			case Expect::Stacked: return "stacked";
			case Expect::EarlierCopy: return "earlier.copy";
			case Expect::NotWorn: return "not.worn";
			}
			return "?";
		}

		struct HideSpec
		{
			const char*   tag;      // check name prefix ("" or "stack." / "restack.")
			bool          clothes;  // route "place" first: additem and equipitem the clothes (T05)
			Want          want;
			Spare         spare;
			std::uint32_t exact;    // the staged mask the test needs exactly (T06: 18), 0 any
		};

		// The entries of one worn piece's object at the kill, in list order, as FindStripEntry reads them: the first worn
		// entry of the pair {object, instance}, its stack total, any entry of the object before it.
		struct Layout
		{
			Expect      expect = Expect::Found;
			const void* wornInstance = nullptr;
			const void* spareInstance = nullptr;  // the first other entry of the object after the worn one
			std::uint32_t total = 0;
			std::uint32_t stacks = 0;  // the worn entry's stack count (review finding 3: one stack of 2 or two of 1)
			std::string text;
		};

		Layout LayoutOf(const Snapshot& s, const Item& piece)
		{
			Layout        l;
			std::uint32_t n = 0, wornAt = 0;
			bool          seenWorn = false, earlier = false;
			for (const Item& it : s.items) {
				if (it.object != piece.object) {
					continue;
				}
				++n;
				if (!seenWorn && it.instance == piece.instance && it.worn) {
					seenWorn = true;
					wornAt = n - 1;
					l.total = it.total;
					l.stacks = it.stacks;
					l.wornInstance = it.instance;
					continue;
				}
				if (!seenWorn) {
					earlier = true;
				} else if (!l.spareInstance) {
					l.spareInstance = it.instance;
				}
			}
			l.expect = earlier ? Expect::EarlierCopy : l.total > 1 ? Expect::Stacked : l.total == 1 ? Expect::Found : Expect::NotWorn;
			l.text = "entries=" + Num(n) + " worn.at=" + (seenWorn ? Num(wornAt) : std::string("none")) + " worn.total=" + Num(l.total) +
			         " worn.stacks=" + Num(l.stacks) +
			         " earlier=" + (earlier ? "1" : "0") + " expect=" + ExpectName(l.expect);
			return l;
		}

		// One staged body (plan 4.4) from the spawn to the checks after its death. Phases of Ctx: 0 and 100 spawn, 1
		// ready, 2 spare, 3 clothes, 4 hide, 5 kill, 6 settle, 7 checks.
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
			Layout        suit;        // the worn suit's layout at the kill (review F3)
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

		// A worn suit, helmet or pack the strip treats as hidden under `mask` (Strip.cpp FindHidden).
		bool HiddenPiece(const Item& it, std::uint32_t mask)
		{
			return it.type == kType_Armor && it.worn && (it.bits & (kMask_Suit | kMask_Helmet | kMask_Pack)) && PieceHidden(it.bits, mask);
		}

		// The strip's verdict on one body (T05 to T08): every worn suit, helmet or pack none of whose bits is set in the
		// mask it died with gets one `strip <id> item=` line. What is expected of each comes from its own layout at the
		// kill (review F3): found: gone by exactly one, no longer worn; stacked: one copy gone, the rest unequipped (fix
		// round "stacked spare unequipped"); both: the removal call wrote no world reference (out handle 0). Earlier copy
		// or a worn entry of 0 copies: refused, all still there. Nothing
		// of any piece reached the player, and no other form lost anything (review F2).
		void CheckStrip(Ctx& c, const Hide& h, const Snapshot& after)
		{
			const std::string              p = h.spec.tag;
			const std::string              id = Id8(c.body);
			const std::vector<std::string> lines = LinesSince(c.mark, "strip " + id + " item=");
			std::uint32_t                  want = 0;
			std::vector<std::uint32_t>     hiddenForms;
			for (const Item& it : h.before.items) {
				if (!HiddenPiece(it, h.staged)) {
					continue;
				}
				++want;
				hiddenForms.push_back(it.form);
				const Layout      l = LayoutOf(h.before, it);
				const std::string n = p + PieceName(it.bits) + ".";
				const std::string start = "strip " + id + " item=" + Hex8(it.form) + " bit=";
				std::string       line;
				for (const std::string& x : lines) {
					if (x.compare(0, start.size(), start) == 0) {
						line = x;
						break;
					}
				}
				c.Step("layout %s%s %s", n.c_str(), Hex8(it.form).c_str(), l.text.c_str());
				const std::uint32_t was = CarriedOf(h.before, it.form), now = CarriedOf(after, it.form);
				std::uint32_t       out = kNoHandle;
				const bool          called = StripTapOf(h.tap, c.body, it.form, out);
				const bool          worn = WornForm(after, it.form);
				const bool          failed = line.find("FAILED") != std::string::npos;
				switch (l.expect) {
				case Expect::Found:
					c.Check((n + "line").c_str(), !line.empty() && !failed && line.find(" one of ") == std::string::npos, line.empty() ? "none" : line,
						start + "<n>");
					c.Check((n + "removed.one").c_str(), now + 1 == was, Num(now), Num(was - 1));
					c.Check((n + "not.worn").c_str(), !worn, worn ? "worn" : "not worn", "not worn");
					c.Check((n + "no.world.ref").c_str(), called && out == 0, called ? Hex8(out) : "no removal call", "out handle 00000000");
					break;
				case Expect::Stacked:
					{
						const std::string text = " one of " + Num(l.total) + " copies deleted, the spare unequipped";
						c.Check((n + "line").c_str(), !failed && line.find(text) != std::string::npos, line.empty() ? "none" : line, start + "<n>" + text);
						c.Check((n + "removed.one").c_str(), now + 1 == was, Num(now), Num(was - 1));
						// The rest of the stack: still carried (removed.one), and no entry of the object worn any more.
						c.Check((n + "rest.unworn").c_str(), !worn && now != 0, Num(now) + " carried, " + (worn ? "worn" : "not worn"),
							Num(was - 1) + " carried, not worn");
						c.Check((n + "no.world.ref").c_str(), called && out == 0, called ? Hex8(out) : "no removal call", "out handle 00000000");
						break;
					}
				case Expect::EarlierCopy:
				case Expect::NotWorn:
					{
						const char* text = l.expect == Expect::EarlierCopy ? "FAILED: an entry of the same object is before the worn one" :
						                                                     "FAILED: no worn entry of it left";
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
						c.Check((n + "still.worn").c_str(), worn, worn ? "worn" : "not worn", "worn");
						c.Check((n + "no.removal.call").c_str(), !called, called ? "called, out " + Hex8(out) : "none", "none");
						break;
					}
				}
				std::uint32_t playerWas = 0;
				for (std::size_t i = 0; i < h.playerForms.size(); ++i) {
					playerWas = h.playerForms[i] == it.form ? h.playerCounts[i] : playerWas;
				}
				const std::uint32_t player = PlayerCount(it.form);
				c.Check((n + "player.unchanged").c_str(), player == playerWas, Num(player), Num(playerWas));
			}
			c.Check((p + "strip.lines").c_str(), lines.size() == want, Num(lines.size()) + (lines.empty() ? "" : " (" + lines.back() + ")"), Num(want));
			// Review F2: no other form lost anything (the clothes job may add, never remove).
			std::uint32_t      fell = 0;
			std::string        which;
			std::vector<std::uint32_t> seen;
			for (const Item& it : h.before.items) {
				if (std::find(hiddenForms.begin(), hiddenForms.end(), it.form) != hiddenForms.end() ||
				    std::find(seen.begin(), seen.end(), it.form) != seen.end()) {
					continue;
				}
				seen.push_back(it.form);
				if (CarriedOf(after, it.form) < CarriedOf(h.before, it.form)) {
					++fell;
					which += " " + Hex8(it.form) + " " + Num(CarriedOf(h.before, it.form)) + "->" + Num(CarriedOf(after, it.form));
				}
			}
			c.Check((p + "nothing.else.removed").c_str(), fell == 0, Num(fell) + which, "0");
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
			// Stacked: the rest of the suit is unequipped by the strip, so no suit is worn and no clothes are added.
			const bool suitStays = h.spec.spare != Spare::None && (h.suit.expect == Expect::EarlierCopy || h.suit.expect == Expect::NotWorn);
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
				if (h.spec.exact) {
					// Review F8: the cache the body died with, which staging required to be exactly this.
					c.Check((p + "cache." + Hex2(h.spec.exact)).c_str(), after.cache == h.staged, Hex2(after.cache), Hex2(h.staged));
				}
			}
			if (h.spec.spare != Spare::None && h.suit.expect == Expect::Found) {
				// T07, a separate spare after the worn suit: the spare is what is left of the suit's form, unworn.
				std::uint32_t entries = 0, worn = 0;
				const void*   instance = nullptr;
				for (const Item& it : after.items) {
					if (it.form == h.suitForm) {
						++entries;
						worn += it.worn ? 1u : 0u;
						instance = it.instance;
					}
				}
				c.Check((p + "spare.left").c_str(), CarriedOf(after, h.suitForm) == 1 && entries == 1 && worn == 0 && instance == h.suit.spareInstance,
					Num(CarriedOf(after, h.suitForm)) + " carried, " + Num(entries) + " entries, " + Num(worn) + " worn, " +
						(instance == h.suit.spareInstance ? "the spare's instance" : "another instance"),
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
				On(c.body, "setav %s 1", a.act == Act::AvSuit ? kHideSuitAv : kHideHelmetAv);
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
				On(c.body, "unequipitem %X", h.nudgeForm);
				c.Step("nudge unequipitem %08X mask=%s", h.nudgeForm, Hex2(cache).c_str());
				h.nudge = 1;
				h.nudged = true;
				c.To(4);
				return 0;
			case 1:
				if (worn && c.In() < kStageWait) {
					return 0;
				}
				On(c.body, "equipitem %X", h.nudgeForm);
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
							On(c.body, "additem %X 1", h.suitForm);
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
						if (h.spec.spare == Spare::Stack) {
							h.sub = 9;
							break;
						}
						On(c.body, "unequipitem %X", h.suitForm);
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
						On(c.body, "equipitem %X", h.suitForm);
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
					// Reported only: the expectation comes from the layout at the kill (phase 5).
					c.Step("spare layout suit=%08X %s", h.suitForm, suit ? LayoutOf(s, *suit).text.c_str() : "no worn suit");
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
						On(c.body, "additem %X 1", kClothes);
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
						On(c.body, "equipitem %X", kClothes);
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
					if (h.spec.exact && h.staged != h.spec.exact) {
						h.why = "staged mask " + Hex2(h.staged) + ", the test needs exactly " + Hex2(h.spec.exact);  // review F8
						return Run::Invalid;
					}
					// Review F1: something the strip must act on is still worn at the kill (all hidden: a suit; T08: a helmet).
					const std::uint32_t needBit = h.spec.want == Want::HelmetOnly ? kMask_Helmet : kMask_Suit;
					bool                hiddenWorn = false;
					for (const Item& it : h.before.items) {
						hiddenWorn |= HiddenPiece(it, h.staged) && (it.bits & needBit) != 0;
					}
					if (!hiddenWorn) {
						h.why = std::string("staged, but no hidden ") + (needBit == kMask_Helmet ? "helmet" : "suit") + " is worn at the kill (mask " +
						        Hex2(h.staged) + ")";
						return Run::Invalid;
					}
					if (const Item* suit = WornWith(h.before, kMask_Suit)) {
						h.suit = LayoutOf(h.before, *suit);  // review F3: at the kill
					}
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
				h.spec = { "", true, Want::AllHidden, Spare::None, 0 };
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
				if (t == Take::NoHandle) {
					c.End(Result::Invalid, "take: the engine gave no stack handle");  // engine side, as T03 (review F9)
					return;
				}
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

		void T06(Ctx& c) { OneHidden(c, { "", false, Want::AllHidden, Spare::None, 0x18 }); }
		void T08(Ctx& c) { OneHidden(c, { "", false, Want::HelmetOnly, Spare::None, 0 }); }

		// ------------------------------------------------------------ T07 hidden.spare

		// Two bodies in turn, each with a second copy of its worn suit's form. Run 4: `additem` of that form stacks into
		// the worn entry (entries=1, worn.total=2), and `unequipitem` + `equipitem` wear the whole stack again. The
		// engine's entry equality (0x63F060: object, flag 0x20, quest item, playability, instance data, extras; not the
		// worn bits) merges any copy the console can add, so a separate spare entry (the strip's "found with a spare
		// after it" and "earlier copy" layouts) cannot be staged from the console: those stay HostTest cases. Body 1
		// ("stack") must die with the stacked layout and is graded on it (owner ruling 2026-12-21: one copy deleted, then
		// the rest unequipped: unworn loot). Body 2 ("restack") is graded on whatever layout it has at the kill, which it names.
		void T07(Ctx& c)
		{
			const std::uint32_t k = c.step >= 2 ? 1u : 0u;  // step: 0 new, 1 stack running, 2 restack new, 3 restack running
			Hide&               h = g_hide[k];
			if (c.step == 0 || c.step == 2) {
				h = Hide{};
				h.spec = k == 0 ? HideSpec{ "stack.", false, Want::AllHidden, Spare::Stack, 0 } : HideSpec{ "restack.", false, Want::AllHidden, Spare::Restack, 0 };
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
			} else if (k == 0 && h.suit.expect != Expect::Stacked) {
				h.why = std::string("layout ") + ExpectName(h.suit.expect) + ", not stacked (" + h.suit.text + ")";
			}
			if (k == 0) {
				c.step = 2;
				return;
			}
			std::string reason;
			bool        invalid = false;
			for (std::uint32_t i = 0; i < 2; ++i) {
				const Hide& x = g_hide[i];
				reason += std::string(i ? "; " : "") + (i ? "restack: " : "stack: ") + (x.why.empty() ? std::string(ExpectName(x.suit.expect)) + " ok" : x.why);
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
				c.removeMark = RemoveTapMark();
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
			const std::string id = Id8(c.body);
			// Fix round "clothes after the outfit reset": the clothes job watches a body that had no 3D at its decision
			// until the first 3D and the outfit reset are past; grade after the watch's line (bounded).
			std::uint32_t given = 0;
			std::string   watchLine;
			const bool    hasClothes = ClothesGivenOf(c.body, given);
			const bool    watched = SawLine(c.mark, "clothes " + id + " after 3D:", nullptr, &watchLine);
			if (hasClothes && !watched && c.In() < kAfterSettle + kWatchWait) {
				SampleDeath(c, actor, kNoMaskSettle);
				return;
			}
			FactDeath(c);
			const Snapshot    after = Snap(actor, true);
			std::string       none;
			const bool        noMask = SawLine(c.mark, "strip " + id + " none:", nullptr, &none);
			// Review F4: the job must have decided (its clothes line, or the strip's "none:"); else nothing was graded.
			if (!noMask && !SawLine(c.mark, "clothes " + id + " ")) {
				c.End(Result::Invalid, "the clothes job wrote no line for the body in " + Num(kNoMaskSettle) + " frames (no clothes and no strip none: line)");
				return;
			}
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
				if (l.find(" one of ") != std::string::npos) {
					// A stacked piece (one copy of the worn stack deleted): the rest is unequipped, still carried.
					c.Check(("removed." + Hex8(form) + ".rest.unworn").c_str(), !WornForm(after, form) && CarriedOf(after, form) != 0,
						Num(CarriedOf(after, form)) + " carried, " + (WornForm(after, form) ? "worn" : "not worn"), "carried, not worn");
				} else {
					c.Check(("removed." + Hex8(form) + ".not.worn").c_str(), !WornForm(after, form), WornForm(after, form) ? "worn" : "not worn", "not worn");
				}
				c.Check(("removed." + Hex8(form) + ".no.world.ref").c_str(), called && out == 0, called ? Hex8(out) : "no removal call", "out handle 00000000");
			}
			// Run 5: a body killed before its 3D gets its outfit again from the engine, after the mod's job: the outfit
			// reset 0xB5F8F0 calls 0xB660B0 (0xB5FA6F), which collects the entries marked as outfit items (extra 0x86,
			// 0xB7B7B0) and removes one copy of each through Actor::RemoveItem (call at 0xB661CA, return 0xB661D0; count
			// 1, reason 0, no destination: deleted, no world reference), then the outfit is added again (its levelled
			// lists rolled anew) and equipped (0x18F8170). Run 4 saw the same three removals; there the pack rolled the
			// same form, in run 5 another (00066824 -> 00066825). Not the mod's: S9 sees them (by=other) and only
			// unequips what leaves. Exempt only a piece whose loss is covered by such removals of it and whose kind
			// (worn-visibility bits) is worn again by a form the body did not carry at the kill.
			constexpr std::uint32_t        kOutfitRemoveReturn = 0xB661D0;
			const std::vector<RemoveNote> calls = RemoveTapSince(c.removeMark, c.body);
			std::string                   seen;
			for (const RemoveNote& n : calls) {
				seen += " " + Hex8(n.form) + " n=" + Num(n.count) + " reason=" + Num(n.reason) + " to=" + Hex8(n.destination) + " from=" + Hex8(n.caller);
			}
			c.Step("S9 removals since the kill: %zu%s%s", calls.size(), seen.c_str(), RemoveTapComplete() ? "" : " (tap full: incomplete)");
			std::uint32_t changed = 0;
			std::string   which;
			for (const Item& it : c.before.items) {
				if (it.type != kType_Armor || std::find(removed.begin(), removed.end(), it.form) != removed.end() ||
				    CarriedOf(after, it.form) >= CarriedOf(c.before, it.form)) {
					continue;
				}
				const std::uint32_t fell = CarriedOf(c.before, it.form) - CarriedOf(after, it.form);
				std::uint32_t       byOutfit = 0;
				for (const RemoveNote& n : calls) {
					byOutfit += n.form == it.form && n.caller == kOutfitRemoveReturn && n.reason == 0 && n.destination == 0 ? n.count : 0u;
				}
				const Item* again = nullptr;
				for (const Item& a : after.items) {
					if (!again && a.type == kType_Armor && a.worn && (a.bits & it.bits) != 0 && CarriedOf(c.before, a.form) == 0) {
						again = &a;
					}
				}
				if (RemoveTapComplete() && byOutfit >= fell && again) {
					c.Step("engine outfit reset: %s fell by %u (%u removed from %s, reason 0, no destination), the outfit added %s again, worn",
						Hex8(it.form).c_str(), fell, byOutfit, Hex8(kOutfitRemoveReturn).c_str(), Hex8(again->form).c_str());
					continue;
				}
				++changed;
				which += " " + Hex8(it.form);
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
			// Owner ruling: the body is drawn whole. After the engine's outfit reset (run 5) the clothes the job gave are
			// worn again, not only carried.
			if (hasClothes) {
				if (watched) {
					c.Check("clothes.after.3d.line", watchLine.find(": worn ") != std::string::npos, watchLine, "clothes " + id + " after 3D: worn ...");
				} else {
					c.Step("no watch line for %s (the body had a mask at the clothes decision, or the watch did not end in %llu frames)", id.c_str(),
						static_cast<unsigned long long>(kWatchWait));
				}
				c.Check("clothes.worn.after.reset", WornForm(after, given),
					Hex8(given) + " " + Num(CarriedOf(after, given)) + " carried, " + (WornForm(after, given) ? "worn" : "not worn"), Hex8(given) + " worn");
			}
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
				On(c.body, "resurrect");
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
		// ============================================================ ST-C (T11 to T16)

		constexpr std::uint32_t kCitizen = 0x001591EA;  // LvlCitizen_UC (DATA)
		constexpr std::uint32_t kGuard = 0x000BDA71;    // LvlCitizen_UC_BECrew_Security (DATA)
		constexpr std::uint32_t kHat = 0x00030B4B;      // Clothes_Matteo_Hat (DATA), ArmorTypeApparelHead
		constexpr std::uint64_t kStateWait = 300;       // frames a life state change is waited for (plan 4.7, 4.8)
		constexpr std::uint64_t kWatchFrames = 600;     // T15 after the load, T16 after the return
		constexpr std::uint64_t kInWorldFrames = 120;   // in the world, frames in a row (plan 4.10)
		constexpr std::uint64_t kTravelFrames = 300;    // T16: frames in a row in the world after a coc (plan 4.11)
		constexpr std::uint64_t kTravelSeconds = 180;   // T16: a coc that has not arrived after this is INVALID
		constexpr std::uint64_t kLoadSeconds = 60;      // T15: save, then load, each (plan 4.10)
		constexpr std::uint64_t kLoadGapMs = 1000;      // T15: a Tick this long after the last one: the load ran

		using Clock = std::chrono::steady_clock;
		std::uint64_t SecondsSince(Clock::time_point t)
		{
			return static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::seconds>(Clock::now() - t).count());
		}

		// A second spawn inside one test (phases issue -> wait -> next). 1 done (id set, phase next), 0 waiting, -1 why.
		int SpawnMore(Ctx& c, std::uint32_t base, std::uint32_t issue, std::uint32_t wait, std::uint32_t next, std::uint32_t& id, std::string& why)
		{
			if (c.phase == issue) {
				c.ticket = SpawnIssue(base);
				if (c.ticket == kNoTicket) {
					why = "spawn: an earlier spawn is still open";
					return -1;
				}
				c.Step("spawn queued base=%08X ticket=%u", base, c.ticket);
				c.To(wait);
				return 0;
			}
			const int r = SpawnResult(c.ticket, id, why);
			if (r == 0) {
				if (c.In() >= kSpawnWait) {
					why = "spawn: placeatme had not run after " + Num(kSpawnWait) + " frames; a late actor is still removed by the cleanup";
					return -1;
				}
				return 0;
			}
			if (r < 0) {
				why = "spawn: " + why;
				return -1;
			}
			c.Step("spawn id=%08X base=%08X frames=%llu", id, base, static_cast<unsigned long long>(c.In()));
			c.inRow = 0;
			c.To(next);
			return 1;
		}

		// ------------------------------------------------------------ T11 unconscious, T12 bleedout

		// Plan 4.7 / 4.8: the living actor is put in the state by a console line; the test reports the life state it
		// reaches and checks that the mod treats it as living: not Eligible, the worn suit's listing unchanged
		// (LootableCount = total - 1, as T01), the mask unchanged, no strip or clothes line.
		void StateTest(Ctx& c, const char* command, const char* fact)
		{
			if (SpawnStep(c, kPirate)) {
				return;
			}
			void* const actor = BodyOr(c, c.phase < 3 ? Result::Invalid : Result::Fail, "the actor no longer resolves");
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
						c.before = Snap(actor, true);
						c.mask = c.before.cache;
						if (!WornWith(c.before, kMask_Suit)) {
							c.End(Result::Invalid, "the pirate wears no suit");
							return;
						}
						c.mark = LineMark();
						On(c.body, "%s", command);
						c.Step("%s life=%u mask=%s", command, LifeOf(actor), Hex2(c.mask).c_str());
						c.To(2);
					}
					return;
				}
			case 2:
				{
					const std::uint32_t life = LifeOf(actor);
					if (life != 0) {
						c.count = life;
						c.Step("life %u after %llu frames", life, static_cast<unsigned long long>(c.In()));
						c.To(3);
					} else if (c.In() >= kStateWait) {
						Out("FACT %s life=0", fact);
						c.End(Result::Invalid, std::string(command) + " did not change the life state in " + Num(kStateWait) + " frames");
					}
					return;
				}
			default:
				{
					if (c.In() < kAfterSettle) {
						return;
					}
					const std::uint32_t life = LifeOf(actor);
					const Snapshot      s = Snap(actor, true);
					Out("FACT %s life=%u", fact, life);
					const Item* suit = WornWith(s, kMask_Suit);
					c.Check("life.held", life == c.count, Num(life), Num(c.count));
					c.Check("not.eligible", !Eligible(actor), Eligible(actor) ? "eligible" : "not eligible", "not eligible");
					c.Check("suit.lootable", suit && suit->lootable + 1 == suit->total, suit ? Num(suit->lootable) : "no worn suit",
						suit ? Num(suit->total - 1) : "total - 1");
					c.Check("mask.unchanged", s.cache == c.mask, Hex2(s.cache), Hex2(c.mask));
					const std::string id = Id8(c.body);
					std::string       line;
					const bool        wrote = SawLine(c.mark, "strip " + id + " ", nullptr, &line) || SawLine(c.mark, "clothes " + id + " ", nullptr, &line);
					c.Check("no.mod.lines", !wrote, wrote ? line : "none", "no strip or clothes line");
					c.EndByChecks("life " + Num(life) + (IsDeadState(life) ? " (a dead state)" : ""));
					return;
				}
			}
		}

		void T11(Ctx& c) { StateTest(c, "setunconscious 1", "unconscious"); }
		void T12(Ctx& c) { StateTest(c, "forcebleedout", "bleedout"); }

		// ------------------------------------------------------------ T13 npc.take

		// Plan 4.5 with a living spawned actor as the destination: J dies, K lives; J's suit is taken into K.
		struct NpcTake
		{
			std::uint32_t k = 0;
			std::uint32_t kBefore = 0;
		};
		NpcTake g_npc;

		void T13(Ctx& c)
		{
			if (c.phase == 0) {
				g_npc = {};
			}
			if (SpawnStep(c, kPirate)) {
				return;
			}
			void* const actor = BodyOr(c, c.phase < 4 ? Result::Invalid : Result::Fail, "the body no longer resolves");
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
				c.To(10);
				[[fallthrough]];
			case 10:
			case 11:
				{
					std::string why;
					const int   r = SpawnMore(c, kPirate, 10, 11, 12, g_npc.k, why);
					if (r < 0) {
						c.End(Result::Invalid, "taker " + why);
					}
					return;
				}
			case 12:
				{
					void* const taker = Fixture(g_npc.k);
					if (!taker) {
						c.End(Result::Invalid, "the taker no longer resolves");
						return;
					}
					const int ready = WaitReady(c, taker);
					if (ready < 0) {
						c.End(Result::Invalid, "the taker has no process or mask after 600 frames");
						return;
					}
					if (ready == 0) {
						return;
					}
					const Snapshot s = Snap(actor, false);
					const Item*    suit = WornWith(s, kMask_Suit);
					if (!suit) {
						c.End(Result::Invalid, "the body wears no suit to take");
						return;
					}
					c.form = suit->form;
					c.mask = s.cache;
					c.before = s;
					g_npc.kBefore = CarriedOf(Snap(taker, false), c.form);
					c.playerBefore = PlayerCount(c.form);
					c.mark = LineMark();
					std::uint32_t count = 0;
					const Take    t = TakeItem(actor, c.form, taker, count);
					c.Step("take item=%08X into=%08X %s count=%u", c.form, g_npc.k, TakeName(t), count);
					if (t == Take::NoHandle) {
						c.End(Result::Invalid, "take: the engine gave no stack handle");
						return;
					}
					if (t != Take::Taken) {
						c.Check("taken", false, TakeName(t), "taken");
						c.EndByChecks();
						return;
					}
					c.count = count;
					c.To(13);
					return;
				}
			default:
				{
					const std::uint32_t want = RuleForTheDead(c.mask, mask::ReadWorn(actor));
					const std::uint32_t cache = CacheOf(actor);
					const std::string   s9 = "S9 unequip " + Id8(c.body) + " item=" + Hex8(c.form) + " by=npc";
					const bool          s9Seen = SawLine(c.mark, s9);
					if (!((cache == want && s9Seen) || c.In() >= kMaskWait)) {
						return;
					}
					void* const    taker = Fixture(g_npc.k);
					const Snapshot after = Snap(actor, false);
					c.Check("s9.line", s9Seen, s9Seen ? "seen" : "none", s9);
					c.Check("cache", cache == want, Hex2(c.mask) + "->" + Hex2(cache), Hex2(c.mask) + "->" + Hex2(want));
					if (c.mask == 0x07) {
						c.Check("cache.0E", cache == 0x0E, Hex2(cache), "0E");
					}
					c.Check("gone.from.body", CarriedOf(after, c.form) + c.count == CarriedOf(c.before, c.form), Num(CarriedOf(after, c.form)),
						Num(CarriedOf(c.before, c.form) - c.count));
					const std::uint32_t held = taker ? CarriedOf(Snap(taker, false), c.form) : 0;
					c.Check("taker.holds", taker && held == g_npc.kBefore + c.count, taker ? Num(held) : "taker gone", Num(g_npc.kBefore + c.count));
					const std::uint32_t player = PlayerCount(c.form);
					c.Check("player.unchanged", player == c.playerBefore, Num(player), Num(c.playerBefore));
					c.EndByChecks("cache " + Hex2(c.mask) + "->" + Hex2(cache));
					return;
				}
			}
		}

		// ------------------------------------------------------------ T14 civilians

		// L (citizen, given the hat when it wears no head apparel) and M (guard), each spawned, readied and killed in turn;
		// then every worn piece of each is taken as quick loot takes it. Clothes and hat listed; with no suit worn the
		// clothes job writes `none: no suit worn`; after the takes the cache is 18 and nothing is worn.
		struct Civilian
		{
			std::uint32_t id = 0;
			std::uint32_t mask = 0;      // at the kill
			bool          suit = false;  // a suit worn at the kill
			std::uint64_t mark = 0;      // lines from its kill on
			std::string   why;
		};
		struct Civilians
		{
			Civilian                   b[2];
			std::uint32_t              i = 0;  // body being staged or checked
			std::vector<std::uint32_t> order;  // forms to take from b[i]
			std::uint32_t              take = 0;
		};
		Civilians g_civ;

		void T14(Ctx& c)
		{
			// Phases per body (base 20 * body): +0 issue, +1 wait, +2 ready, +3 hat additem, +4 hat equip, +5 hat worn, +6
			// settle, +7 after settle. Then 60.. takes.
			if (c.phase == 0) {
				g_civ = {};
				c.To(20);
			}
			if (c.phase >= 20 && c.phase < 60) {
				const std::uint32_t k = c.phase / 20 - 1, p = c.phase % 20;
				Civilian&           b = g_civ.b[k];
				const std::uint32_t base = k == 0 ? kCitizen : kGuard;
				if (p <= 1) {
					std::string why;
					const int   r = SpawnMore(c, base, 20 * (k + 1), 20 * (k + 1) + 1, 20 * (k + 1) + 2, b.id, why);
					if (r < 0) {
						c.End(Result::Invalid, std::string(k ? "M " : "L ") + why);
					} else if (r > 0) {
						c.body = b.id;
					}
					return;
				}
				void* const actor = BodyOr(c, p < 6 ? Result::Invalid : Result::Fail, "the body no longer resolves");
				if (!actor) {
					return;
				}
				const Snapshot s = Snap(actor, false);
				switch (p) {
				case 2:
					{
						const int ready = WaitReady(c, actor);
						if (ready < 0) {
							c.End(Result::Invalid, std::string(k ? "M" : "L") + ": no process or mask after 600 frames");
							return;
						}
						if (ready == 0) {
							return;
						}
						c.Step("%s ready id=%08X mask=%s head=%d body=%d suit=%d", k ? "M" : "L", b.id, Hex2(s.cache).c_str(), WornWith(s, kMask_Head) != nullptr,
							WornWith(s, kMask_Body) != nullptr, WornWith(s, kMask_Suit) != nullptr);
						if (k == 0 && !WornWith(s, kMask_Head)) {
							c.count = CarriedOf(s, kHat);
							On(b.id, "additem %X 1", kHat);
							c.To(20 * (k + 1) + 3);
							return;
						}
						c.To(20 * (k + 1) + 5);
						return;
					}
				case 3:
					if (CarriedOf(s, kHat) <= c.count) {
						if (c.In() >= kStageWait) {
							c.End(Result::Invalid, "L: additem of the hat did not take");
						}
						return;
					}
					On(b.id, "equipitem %X", kHat);
					c.To(20 * (k + 1) + 4);
					return;
				case 4:
					if (!WornForm(s, kHat)) {
						if (c.In() >= kStageWait) {
							c.End(Result::Invalid, "L: equipitem of the hat did not take");
						}
						return;
					}
					c.Step("L hat worn frames=%llu mask=%s", static_cast<unsigned long long>(c.In()), Hex2(s.cache).c_str());
					c.To(20 * (k + 1) + 5);
					return;
				case 5:
					b.mask = s.cache;
					b.suit = WornWith(s, kMask_Suit) != nullptr;
					c.mask = b.mask;
					KillNow(c);
					b.mark = c.mark;
					c.To(20 * (k + 1) + 6);
					return;
				case 6:
					if (SampleDeath(c, actor)) {
						c.To(20 * (k + 1) + 7);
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
						const Snapshot    after = Snap(actor, true);
						const std::string n = k ? "M." : "L.";
						const std::string id = Id8(b.id);
						std::uint32_t     worn = 0, unlisted = 0;
						std::string       which;
						for (const Item& it : after.items) {
							if (it.type == kType_Armor && it.worn) {
								++worn;
								if (!it.listed) {
									++unlisted;
									which += " " + Hex8(it.form);
								}
							}
						}
						c.Check((n + "worn.listed").c_str(), worn > 0 && unlisted == 0, Num(worn - unlisted) + "/" + Num(worn) + which, "every worn piece");
						const Item* clothes = WornWith(after, kMask_Body);
						const Item* head = WornWith(after, kMask_Head);
						c.Check((n + "clothes.listed").c_str(), clothes && clothes->listed, clothes ? (clothes->listed ? "listed" : "not listed") : "not worn",
							"worn, listed");
						if (k == 0) {
							c.Check((n + "hat.listed").c_str(), head && head->listed, head ? (head->listed ? "listed" : "not listed") : "not worn", "worn, listed");
						}
						if (!b.suit) {
							std::string line;
							const bool  none = SawLine(b.mark, "clothes " + id + " none: no suit worn", nullptr, &line);
							if (!none) {
								SawLine(b.mark, "clothes " + id + " ", nullptr, &line);
							}
							c.Check((n + "clothes.none").c_str(), none, line.empty() ? "none" : line, "clothes " + id + " none: no suit worn");
						} else {
							c.Step("%s wore a suit at the kill (mask %s): no `none: no suit worn` expected", k ? "M" : "L", Hex2(b.mask).c_str());
						}
						if (k == 0) {
							c.To(40);
						} else {
							g_civ.i = 0;
							c.To(60);
						}
						return;
					}
				}
			}
			// Takes: every worn ARMO of b[i], clothes and hat first, each as quick loot takes it, the cache waited for.
			Civilian&   b = g_civ.b[g_civ.i];
			void* const actor = Fixture(b.id);
			const std::string n = g_civ.i ? "M." : "L.";
			if (!actor) {
				c.Check((n + "body.resolves").c_str(), false, "gone", Hex8(b.id));
				c.EndByChecks();
				return;
			}
			c.body = b.id;
			if (c.phase == 60) {
				const Snapshot s = Snap(actor, false);
				g_civ.order.clear();
				for (const std::uint32_t bit : { kMask_Body, kMask_Head, kMask_Suit, kMask_Helmet, kMask_Pack }) {
					const Item* it = WornWith(s, bit);
					if (it && std::find(g_civ.order.begin(), g_civ.order.end(), it->form) == g_civ.order.end()) {
						g_civ.order.push_back(it->form);
					}
				}
				for (const Item& it : s.items) {
					if (it.type == kType_Armor && it.worn && std::find(g_civ.order.begin(), g_civ.order.end(), it.form) == g_civ.order.end()) {
						g_civ.order.push_back(it.form);
					}
				}
				g_civ.take = 0;
				c.To(g_civ.order.empty() ? 63 : 61);
				return;
			}
			if (c.phase == 61) {
				c.form = g_civ.order[g_civ.take];
				c.before = Snap(actor, false);
				c.mask = c.before.cache;
				c.flag = WasWorn(c.before, c.form);
				c.playerBefore = PlayerCount(c.form);
				c.mark = LineMark();
				std::uint32_t count = 0;
				const Take    t = TakeItem(actor, c.form, Player(), count);
				c.Step("%stake item=%08X %s count=%u", n.c_str(), c.form, TakeName(t), count);
				if (t == Take::NoHandle) {
					c.End(Result::Invalid, "take: the engine gave no stack handle");
					return;
				}
				if (t == Take::Taken) {
					NoteTaken(c.form, count);
					c.count = count;
					c.To(62);
					return;
				}
				c.Check((n + Hex8(c.form) + ".taken").c_str(), false, TakeName(t), "taken");
				c.To(++g_civ.take < g_civ.order.size() ? 61 : 63);
				return;
			}
			if (c.phase == 62) {
				const std::uint32_t want = RuleForTheDead(c.mask, mask::ReadWorn(actor));
				const std::uint32_t cache = CacheOf(actor);
				const std::string   s9 = "S9 unequip " + Id8(b.id) + " item=" + Hex8(c.form) + " by=player";
				const bool          s9Seen = SawLine(c.mark, s9);
				if (!((cache == want && (s9Seen || !c.flag)) || c.In() >= kMaskWait)) {
					return;
				}
				const std::string t = n + Hex8(c.form) + ".";
				c.Check((t + "cache").c_str(), cache == want, Hex2(cache), Hex2(want));
				const std::uint32_t player = PlayerCount(c.form);
				c.Check((t + "player.got").c_str(), player == c.playerBefore + c.count, Num(player), Num(c.playerBefore + c.count));
				if (c.flag) {
					c.Check((t + "s9.line").c_str(), s9Seen, s9Seen ? "seen" : "none", s9);
				}
				c.To(++g_civ.take < g_civ.order.size() ? 61 : 63);
				return;
			}
			// 63: after the last take of this body.
			const Snapshot s = Snap(actor, false);
			std::uint32_t  worn = 0;
			std::string    which;
			for (const Item& it : s.items) {
				if (it.type == kType_Armor && it.worn) {
					++worn;
					which += " " + Hex8(it.form);
				}
			}
			c.Check((n + "nothing.worn").c_str(), worn == 0, Num(worn) + which, "0");
			c.Check((n + "cache.18").c_str(), s.cache == 0x18, Hex2(s.cache), "18");
			if (g_civ.i == 0) {
				g_civ.i = 1;
				c.To(60);
				return;
			}
			c.EndByChecks("L " + Hex2(g_civ.b[0].mask) + (g_civ.b[0].suit ? " suit" : "") + ", M " + Hex2(g_civ.b[1].mask) + (g_civ.b[1].suit ? " suit" : ""));
		}

		// ------------------------------------------------------------ bodies (T15, T16)

		// One registered fixture as it is now: dead bodies only (T15 and T16 look at "every body"), ids kept, the
		// process pointer only to compare.
		struct Body
		{
			std::uint32_t id = 0;
			const void*   process = nullptr;
			Snapshot      snap;
		};

		std::vector<Body> DeadBodies(bool listing)
		{
			std::vector<Body> out;
			for (const std::uint32_t id : FixtureIds()) {
				void* const actor = Fixture(id);
				if (!actor || Disabled(actor) || !IsDeadState(LifeOf(actor))) {
					continue;
				}
				Body b;
				b.id = id;
				b.process = Ptr(actor, kActor_Process);
				b.snap = Snap(actor, listing);
				out.push_back(std::move(b));
			}
			return out;
		}

		// Per form: carried total, worn copies' entries, listed entries. Entries are compared by form, not pointer: a
		// load or a cell reload may make new entry and instance objects.
		std::string FormSummary(const Snapshot& s, bool listing)
		{
			std::vector<std::uint32_t> forms;
			for (const Item& it : s.items) {
				if (std::find(forms.begin(), forms.end(), it.form) == forms.end()) {
					forms.push_back(it.form);
				}
			}
			std::sort(forms.begin(), forms.end());
			std::string out;
			for (const std::uint32_t f : forms) {
				std::uint32_t worn = 0, listed = 0;
				for (const Item& it : s.items) {
					if (it.form == f) {
						worn += it.worn ? 1u : 0u;
						listed += it.listed ? 1u : 0u;
					}
				}
				out += " " + Hex8(f) + "x" + Num(CarriedOf(s, f)) + (worn ? "w" + Num(worn) : "") + (listing && listed ? "l" + Num(listed) : "");
			}
			return out.empty() ? " (empty)" : out;
		}

		// Every body of `was` against now: inventory per form (and listing), the cache when the body has a process now.
		void CheckBodies(Ctx& c, const std::vector<Body>& was, bool listing, std::uint64_t mark, const char* tag)
		{
			for (const Body& b : was) {
				const std::string n = std::string(tag) + Id8(b.id) + ".";
				void* const       actor = Fixture(b.id);
				if (!actor) {
					c.Check((n + "resolves").c_str(), false, "gone", Hex8(b.id));
					continue;
				}
				const Snapshot    now = Snap(actor, listing);
				const std::string before = FormSummary(b.snap, listing), after = FormSummary(now, listing);
				c.Check((n + "inventory").c_str(), before == after, after, before);
				if (now.process) {
					c.Check((n + "cache").c_str(), now.cache == b.snap.cache, Hex2(now.cache), Hex2(b.snap.cache));
				} else {
					c.Step("%scache not graded: no process now (cache %s before)", n.c_str(), Hex2(b.snap.cache).c_str());
				}
				std::string line;
				const bool  repair = SawLine(mark, "repair " + Id8(b.id) + " ", nullptr, &line);
				c.Check((n + "no.repair").c_str(), !repair, repair ? line : "none", "no repair line");
				// Fix round "clothes after the outfit reset": every body the clothes job gave or kept clothes for still
				// wears them, unless they were taken (not carried any more).
				std::uint32_t given = 0;
				if (ClothesGivenOf(b.id, given)) {
					if (CarriedOf(now, given) == 0) {
						c.Step("%sclothes %s taken (not carried)", n.c_str(), Hex8(given).c_str());
					} else {
						c.Check((n + "clothes.worn").c_str(), WornForm(now, given), Hex8(given) + (WornForm(now, given) ? " worn" : " carried, not worn"),
							Hex8(given) + " worn");
					}
				}
			}
		}

		// ------------------------------------------------------------ T15 save.load

		// Plan 4.10. The profile has no save of its own: the run makes one (kRunSave), kills the marker N and loads it in
		// the same Tick, waits for the load (N alive again, the player in the world 120 frames in a row), watches 600
		// frames and checks. The run survives the load: this DLL's state is in memory; fixtures are found again by id
		// (OBSERVED, game run 1: dynamic references keep their ids across a load); nothing is selected (lines carry the
		// reference). The save's files are deleted at Finish, after T16, not here (fix round "run 7: hang after coc": run 7 deleted
		// them here and the next test's second coc never finished its loading screen; run 6 deleted nothing and passed.
		// INFERRED, not READ: whether the engine reads the loaded save again on a cell's return). INFERRED (plan 2.2): tgm, tcai
		// and tdetect are session state, not saved, and stay as they were across the load.
		struct SaveLoad
		{
			std::vector<Body> bodies;
			Snapshot          marker;  // N at the save
			GameMessages      msg;     // at the save line, then at the load line
			Clock::time_point since;
			bool              seen = false;  // the load ran
			bool              markerDied = false;
			std::uint32_t     noCell = 0;
			std::string       signals;
			std::uint64_t     loadMs = 0;
			std::uint64_t     loadMark = 0;  // the line mark at the load command (fix round "run 6: load detection")
		};
		SaveLoad g_sl;

		void T15(Ctx& c)
		{
			if (c.phase == 0) {
				g_sl = SaveLoad{};
			}
			if (SpawnStep(c, kPirate)) {
				return;
			}
			void* const actor = Fixture(c.body);
			switch (c.phase) {
			case 1:
				{
					if (!actor) {
						c.End(Result::Invalid, "the marker no longer resolves");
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
					g_sl.bodies = DeadBodies(true);
					g_sl.marker = Snap(actor, false);
					g_sl.msg = Messages();
					g_sl.since = Clock::now();
					Console("save %s", kRunSave);
					NoteRunSave();
					c.Step("save %s bodies=%zu marker=%08X", kRunSave, g_sl.bodies.size(), c.body);
					c.inRow = 0;
					c.To(2);
					return;
				}
			case 2:
				{
					// The save: its SFSE message, or 600 frames; then nothing queued and the player in the world 120 frames.
					const bool saved = Messages().saves > g_sl.msg.saves || c.In() >= 600;
					c.inRow = saved && ConsolePending() == 0 && PlayerInWorld() ? c.inRow + 1 : 0;
					if (c.inRow < kInWorldFrames) {
						if (SecondsSince(g_sl.since) >= kLoadSeconds) {
							c.End(Result::Invalid, "save: not done after " + Num(kLoadSeconds) + " s");
						}
						return;
					}
					if (!actor || LifeOf(actor) != 0) {
						c.End(Result::Invalid, "the marker is not alive at the load");
						return;
					}
					c.Step("saved frames=%llu message=%d", static_cast<unsigned long long>(c.In()), Messages().saves > g_sl.msg.saves);
					// Plan 4.10 step 2: kill the marker and load in the same Tick; touch nothing more in this one.
					g_sl.msg = Messages();
					g_sl.since = Clock::now();
					c.mark = LineMark();
					g_sl.loadMark = c.mark;
					Kill(c.body);
					Console("load %s", kRunSave);
					c.To(3);
					return;
				}
			case 3:
				{
					// Until the load is seen, the line mark follows each Tick: the mod logs only from the frame seat, before
					// this Tick, so lines from the first Tick after the load on are the ones after it.
					if (!g_sl.seen) {
						const GameMessages m = Messages();
						const bool         alive = actor && LifeOf(actor) == 0;
						g_sl.markerDied |= actor && IsDeadState(LifeOf(actor));
						g_sl.noCell += PlayerInWorld() ? 0u : 1u;
						std::string signals;
						signals += m.loads > g_sl.msg.loads ? " message" : "";
						// A gap alone is not the load while the marker is still dead from the kill (a hitch before it).
						signals += TickGapMs() >= kLoadGapMs && !(g_sl.markerDied && !alive) ? " gap=" + Num(TickGapMs()) + "ms" : "";
						signals += g_sl.markerDied && alive ? " revived" : "";
						signals += !PlayerInWorld() ? " nocell" : "";
						if (signals.empty()) {
							c.mark = LineMark();
							if (SecondsSince(g_sl.since) >= kLoadSeconds) {
								c.End(Result::Invalid, "load: not seen after " + Num(kLoadSeconds) + " s (no PostLoadGame message, no gap, the marker not revived)");
							}
							return;
						}
						g_sl.seen = true;
						g_sl.signals = signals;
						g_sl.loadMs = static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - g_sl.since).count());
						c.Step("load seen:%s after %llu ms", signals.c_str(), static_cast<unsigned long long>(g_sl.loadMs));
						c.inRow = 0;
					}
					g_sl.noCell += PlayerInWorld() ? 0u : 1u;
					const bool ok = actor && LifeOf(actor) == 0 && PlayerInWorld();
					c.inRow = ok ? c.inRow + 1 : 0;
					if (c.inRow >= kInWorldFrames) {
						c.To(4);
					} else if (SecondsSince(g_sl.since) >= kLoadSeconds) {
						c.End(Result::Invalid, std::string("load: ") + (actor ? "the marker is not alive (life " + Num(LifeOf(actor)) + ")" : "the marker does not resolve") +
						                           " or the player not in the world after " + Num(kLoadSeconds) + " s");
					}
					return;
				}
			default:
				{
					if (c.In() < kWatchFrames) {
						return;
					}
					Out("FACT load nocell.frames=%u seconds=%llu signals=%s", g_sl.noCell, static_cast<unsigned long long>(g_sl.loadMs / 1000), g_sl.signals.c_str() + 1);
					if (!actor) {
						c.Check("marker.resolves", false, "gone", Hex8(c.body));
						c.EndByChecks();
						return;
					}
					const Snapshot now = Snap(actor, false);
					c.Check("marker.alive", now.life == 0, Num(now.life), "0");
					c.Check("marker.inventory", FormSummary(now, false) == FormSummary(g_sl.marker, false), FormSummary(now, false), FormSummary(g_sl.marker, false));
					const std::string id = Id8(c.body);
					std::string       line;
					const bool        strip = SawLine(c.mark, "strip " + id + " ", nullptr, &line);
					c.Check("marker.no.strip", !strip, strip ? line : "none", "no strip line after the load");
					line.clear();
					const bool added = SawLine(c.mark, "clothes " + id + " added=", nullptr, &line);
					c.Check("marker.no.clothes.added", !added, added ? line : "none", "no clothes added line after the load");
					// Fix round "run 6: load detection": the pending state was cleared for this load (the frame seat's watch of
					// the save/load manager, or SFSE's PreLoadGame if it ever sends one).
					std::string cleared;
					for (const std::string& l : LinesSince(g_sl.loadMark, "load: cleared ")) {
						cleared += (cleared.empty() ? "" : " | ") + l;
					}
					c.Check("load.cleared", !cleared.empty(), cleared.empty() ? "none" : cleared, "a load: cleared line after the load command");
					CheckBodies(c, g_sl.bodies, true, c.mark, "body.");
					c.EndByChecks(Num(g_sl.bodies.size()) + " bodies, load" + g_sl.signals);
					return;
				}
			}
		}

		// ------------------------------------------------------------ T16 cell.return

		// Plan 4.11: coc to sAwayCell, in the world there 300 frames (and 5 s); coc back to sHomeCell, in the world in
		// the start cell 300 frames; then sample every frame for 600 frames. Every body: inventory, listing and cache as
		// before. Reported per body: process rebuilt (pointer compared, never followed), frames with a process and cache
		// 0, the first non-zero cache, repair lines.
		struct CellReturn
		{
			std::vector<Body>          bodies;
			std::uint32_t              home = 0;
			Clock::time_point          since;
			std::string                why;  // the away trip failed: INVALID once back
			std::vector<std::uint32_t> cache0, firstMask;
			std::vector<std::uint64_t> firstFrame;
		};
		CellReturn g_cr;

		void T16(Ctx& c)
		{
			switch (c.phase) {
			case 0:
				{
					g_cr = CellReturn{};
					g_cr.bodies = DeadBodies(true);
					g_cr.home = CellIdOf(Player());
					g_cr.cache0.assign(g_cr.bodies.size(), 0);
					g_cr.firstMask.assign(g_cr.bodies.size(), 0);
					g_cr.firstFrame.assign(g_cr.bodies.size(), 0);
					if (g_cr.bodies.empty()) {
						c.End(Result::Invalid, "no dead body to look at");
						return;
					}
					g_cr.since = Clock::now();
					Console("coc %s", AwayCell().c_str());
					c.Step("coc %s from cell %08X bodies=%zu", AwayCell().c_str(), g_cr.home, g_cr.bodies.size());
					c.inRow = 0;
					c.To(1);
					return;
				}
			case 1:
			case 2:
				{
					const bool          away = c.phase == 1;
					const std::uint32_t cell = CellIdOf(Player());
					const bool          there = ConsolePending() == 0 && PlayerInWorld() && (away ? cell != g_cr.home && cell != 0 : cell == g_cr.home);
					c.inRow = there ? c.inRow + 1 : 0;
					const bool timedOut = SecondsSince(g_cr.since) >= kTravelSeconds;
					if ((c.inRow < kTravelFrames || SecondsSince(g_cr.since) < 5) && !timedOut) {
						return;
					}
					if (away) {
						if (timedOut) {
							g_cr.why = "coc " + AwayCell() + " did not arrive in " + Num(kTravelSeconds) + " s (cell " + Hex8(cell) + ")";
						}
						c.Step("away cell=%08X after %llu s%s", cell, static_cast<unsigned long long>(SecondsSince(g_cr.since)), timedOut ? " (timed out)" : "");
						g_cr.since = Clock::now();
						Console("coc %s", HomeCell().c_str());
						c.inRow = 0;
						c.To(2);
						return;
					}
					if (timedOut) {
						c.End(Result::Invalid, "coc " + HomeCell() + " did not bring the player back to " + Hex8(g_cr.home) + " in " + Num(kTravelSeconds) + " s (cell " +
						                           Hex8(cell) + ")" + (g_cr.why.empty() ? "" : "; " + g_cr.why));
						return;
					}
					c.Step("home cell=%08X after %llu s", cell, static_cast<unsigned long long>(SecondsSince(g_cr.since)));
					if (!g_cr.why.empty()) {
						c.End(Result::Invalid, g_cr.why);
						return;
					}
					c.mark = LineMark();
					c.To(3);
					return;
				}
			default:
				{
					for (std::size_t i = 0; i < g_cr.bodies.size(); ++i) {
						void* const actor = Fixture(g_cr.bodies[i].id);
						if (!actor) {
							continue;
						}
						const bool          process = HasProcess(actor);
						const std::uint32_t cache = CacheOf(actor);
						g_cr.cache0[i] += process && cache == 0 ? 1u : 0u;
						if (cache && !g_cr.firstFrame[i]) {
							g_cr.firstFrame[i] = c.In() + 1;
							g_cr.firstMask[i] = cache;
						}
					}
					if (c.In() < kWatchFrames) {
						return;
					}
					for (std::size_t i = 0; i < g_cr.bodies.size(); ++i) {
						const Body& b = g_cr.bodies[i];
						void* const actor = Fixture(b.id);
						const auto  repairs = LinesSince(c.mark, "repair " + Id8(b.id) + " ");
						Out("FACT cellreturn id=%08X process.rebuilt=%d cache0.frames=%u first.mask=%s first.frame=%s repair.lines=%zu", b.id,
							actor && Ptr(actor, kActor_Process) != b.process, g_cr.cache0[i], Hex2(g_cr.firstMask[i]).c_str(),
							g_cr.firstFrame[i] ? Num(g_cr.firstFrame[i]).c_str() : "none", repairs.size());
					}
					// Repair lines are reported (FACT), not graded here: a cell return may rebuild the process and the mod's
					// repair job may then rightly act. The end state is graded.
					for (const Body& b : g_cr.bodies) {
						const std::string n = "body." + Id8(b.id) + ".";
						void* const       actor = Fixture(b.id);
						if (!actor) {
							c.Check((n + "resolves").c_str(), false, "gone", Hex8(b.id));
							continue;
						}
						const Snapshot now = Snap(actor, true);
						c.Check((n + "inventory").c_str(), FormSummary(now, true) == FormSummary(b.snap, true), FormSummary(now, true), FormSummary(b.snap, true));
						if (now.process) {
							c.Check((n + "cache").c_str(), now.cache == b.snap.cache, Hex2(now.cache), Hex2(b.snap.cache));
						} else {
							c.Step("%scache not graded: no process now (cache %s before)", n.c_str(), Hex2(b.snap.cache).c_str());
						}
					}
					c.EndByChecks(Num(g_cr.bodies.size()) + " bodies, away " + AwayCell());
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
		{ "T11", "unconscious", &T11, nullptr },
		{ "T12", "bleedout", &T12, nullptr },
		{ "T13", "npc.take", &T13, nullptr },
		{ "T14", "civilians", &T14, nullptr },
		{ "T15", "save.load", &T15, nullptr },
		{ "T16", "cell.return", &T16, nullptr },
	};
	const std::size_t kTestCount = std::size(kTests);
}
