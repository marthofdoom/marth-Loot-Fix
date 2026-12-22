#include "SelfTest_internal.h"

#include "Eligible.h"
#include "MaskFix.h"

#include <Windows.h>

#include <algorithm>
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
		// True while the spawn owns the step.
		bool SpawnStep(Ctx& c, std::uint32_t base)
		{
			if (c.phase == 0) {
				c.ticket = SpawnIssue(base);
				if (c.ticket == kNoTicket) {
					c.End(Result::Invalid, "spawn: an earlier spawn is still open (" + Num(OpenSpawns()) +
						"); its actor is still registered and removed by the cleanup");
					return true;
				}
				c.Step("spawn queued base=%08X ticket=%u", base, c.ticket);
				c.To(kPhaseSpawnWait);
				return true;
			}
			if (c.phase != kPhaseSpawnWait) {
				return false;
			}
			std::string   why;
			std::uint32_t id = 0;
			const int     r = SpawnResult(c.ticket, id, why);
			if (r == 0) {
				if (c.In() >= kSpawnWait) {
					c.End(Result::Invalid, "spawn: placeatme had not run after " + Num(kSpawnWait) + " frames (" + Num(ConsolePending()) +
					                           " console lines queued); a late actor is still removed by the cleanup");
				}
				return true;
			}
			if (r < 0) {
				c.End(Result::Invalid, "spawn: " + why);
				return true;
			}
			c.body = id;
			c.Step("spawn id=%08X base=%08X frames=%llu", c.body, base, static_cast<unsigned long long>(c.In()));
			c.To(1);
			return true;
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
		bool SampleDeath(Ctx& c, void* actor)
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
			return SawLine(c.mark, "clothes " + Id8(c.body) + " ") || c.In() >= kSettleFrames;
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
	}

	const TestDef kTests[] = {
		{ "T00", "preflight", &T00, nullptr },
		{ "T01", "alive", &T01, nullptr },
		{ "T02", "death.suit", &T02, "T01" },
		{ "T03", "loot.order", &T03, "T02" },
		{ "T04", "corpse.console", &T04, nullptr },
	};
	const std::size_t kTestCount = std::size(kTests);
}
