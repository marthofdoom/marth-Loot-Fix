#include "SelfTest_internal.h"

#include "Engine.h"

#include <algorithm>
#include <chrono>
#include <cstdarg>
#include <cstdio>

namespace swl::selftest
{
	namespace
	{
		constexpr std::uint32_t kPlayerId = 0x14;

		std::vector<std::uint32_t> g_registry;  // ids of the references this run created (2.2)

		struct Taken
		{
			std::uint32_t form;
			std::uint32_t count;
		};
		std::vector<Taken> g_taken;

		bool g_toggled = false;      // tgm, tcai and tdetect are toggled once (odd count = on)
		bool g_selected = false;     // a prid ran
		bool g_soakToggled = false;  // the soak's tgm and tdetect are on
		bool g_soakNoDetect = false; // the soak's tdetect is toggled (nobody detects)

		// Spawn tickets (SpawnIssue, Sweep).
		struct Ticket
		{
			std::uint32_t              base = 0;
			bool                       resolved = false;
			std::vector<std::uint32_t> list;  // the last-created list that resolved it; empty: placeatme made nothing
		};
		std::vector<Ticket>        g_tickets;
		std::vector<std::uint32_t> g_seen;  // the last-created list as Sweep last saw it

		// Cleanup (CleanupBegin, CleanupStep).
		constexpr std::uint64_t kCleanupSeconds = 20;  // wall time for removals, late spawns and the console queue
		struct Clean
		{
			bool                       active = false;
			std::uint32_t              phase = 0;  // 0 remove, 1 toggles back, 2 last lines run
			std::vector<std::uint32_t> issued;     // fixtures that got disable + markfordelete
			std::uint32_t              ticks = 0;  // frames since the last line issued
			std::uint32_t              left = 0;
			std::chrono::steady_clock::time_point start;
		};
		Clean g_clean;

		void Register(const std::vector<std::uint32_t>& list)
		{
			for (const std::uint32_t handle : list) {
				std::uint32_t id = 0;
				std::uint8_t  type = 0;
				if (ResolveRef(handle, id, type) && type == game::kType_Actor && id >= 0xFF000000u && id != kPlayerId &&
				    std::find(g_registry.begin(), g_registry.end(), id) == g_registry.end()) {
					g_registry.push_back(id);
					Out("fixture %08X registered (%zu in the registry)", id, g_registry.size());
				}
			}
		}

		bool Removed(std::uint32_t id)
		{
			void* const actor = Fixture(id);
			return !actor || Disabled(actor);
		}
	}

	void SpawnWatchStart()
	{
		g_tickets.clear();
		g_seen = LastCreated();
	}

	std::uint32_t SpawnIssue(std::uint32_t base, std::uint32_t distance, std::uint32_t direction)
	{
		// One spawn in flight at a time (review F1): PlaceAtMe clears the last-created list, so two placeatme lines run
		// in one drain would leave only the second's actor in it and the first unregistered. Refused while one is open.
		if (OpenSpawns() != 0) {
			return kNoTicket;
		}
		g_tickets.push_back(Ticket{ base });
		if (distance) {
			Console("player.placeatme %X 1 %u %u", base, distance, direction);
		} else {
			Console("player.placeatme %X 1", base);
		}
		return static_cast<std::uint32_t>(g_tickets.size() - 1);
	}

	std::uint32_t OpenSpawns()
	{
		return static_cast<std::uint32_t>(std::count_if(g_tickets.begin(), g_tickets.end(), [](const Ticket& t) { return !t.resolved; }));
	}

	void Sweep()
	{
		if (!OnMainThread()) {
			return;
		}
		// Pending first, the list second: the drain runs on this thread later in the pass, so a list read after a
		// pending count of 0 holds every line issued so far.
		const bool                       idle = ConsolePending() == 0;
		const std::vector<std::uint32_t> list = LastCreated();
		if (list != g_seen) {
			g_seen = list;
			const auto open = std::find_if(g_tickets.begin(), g_tickets.end(), [](const Ticket& t) { return !t.resolved; });
			if (open == g_tickets.end()) {
				return;  // not ours (no placeatme of the run is open): left alone
			}
			open->resolved = true;
			open->list = list;
			Out("spawn ticket %zu base=%08X: the last-created list changed (%zu handles)", static_cast<std::size_t>(open - g_tickets.begin()), open->base,
				list.size());
			Register(list);
			return;
		}
		if (!idle) {
			return;
		}
		for (Ticket& t : g_tickets) {
			if (!t.resolved) {
				t.resolved = true;  // its line ran and the list did not change
				Out("spawn ticket %zu base=%08X: its line ran, the last-created list did not change", static_cast<std::size_t>(&t - g_tickets.data()), t.base);
			}
		}
	}

	int SpawnResult(std::uint32_t ticket, std::uint32_t& id, std::string& why)
	{
		id = 0;
		if (ticket >= g_tickets.size()) {
			why = "no such spawn";
			return -1;
		}
		const Ticket& t = g_tickets[ticket];
		if (!t.resolved) {
			return 0;
		}
		if (t.list.empty()) {
			why = "placeatme ran and the last-created list did not change: it made nothing";
			return -1;
		}
		if (t.list.size() != 1) {
			why = "placeatme made " + Num(t.list.size()) + " references, not 1";
			return -1;
		}
		std::uint32_t made = 0;
		std::uint8_t  type = 0;
		if (!ResolveRef(t.list[0], made, type)) {
			why = "the new handle did not resolve";
			return -1;
		}
		if (type != game::kType_Actor || made < 0xFF000000u) {
			why = "the new reference " + Hex8(made) + " is not a dynamic actor (type " + Hex2(type) + ")";
			return -1;
		}
		id = made;
		return 1;
	}

	void* Fixture(std::uint32_t id)
	{
		if (id < 0xFF000000u || std::find(g_registry.begin(), g_registry.end(), id) == g_registry.end()) {
			return nullptr;
		}
		void* const actor = engine::g.lookupForm(id);
		if (!actor || game::FormType(actor) != game::kType_Actor || actor == Player()) {
			return nullptr;
		}
		return actor;
	}

	void Select(std::uint32_t id)
	{
		g_selected = true;
		Console("prid %08X", id);
	}

	void On(std::uint32_t id, const char* format, ...)
	{
		char    command[200];
		va_list arguments;
		va_start(arguments, format);
		std::vsnprintf(command, sizeof(command), format, arguments);
		va_end(arguments);
		Console("%08X.%s", id, command);
	}

	void Kill(std::uint32_t id) { On(id, "kill"); }

	void NoteTaken(std::uint32_t form, std::uint32_t count)
	{
		for (Taken& t : g_taken) {
			if (t.form == form) {
				t.count += count;
				return;
			}
		}
		g_taken.push_back({ form, count });
	}

	void ToggleWorld()
	{
		Console("tgm");
		Console("tcai");
		Console("tdetect");
		g_toggled = !g_toggled;
	}

	std::uint32_t FixtureCount() { return static_cast<std::uint32_t>(g_registry.size()); }

	std::vector<std::uint32_t> FixtureIds() { return g_registry; }

	bool TogglesOn() { return g_toggled; }

	void SoakTogglesOn()
	{
		if (g_soakToggled) {
			return;
		}
		Console("tgm");
		Console("tdetect");
		g_soakToggled = true;
		g_soakNoDetect = true;
	}

	void SoakDetect(bool on)
	{
		if (!g_soakToggled || on != g_soakNoDetect) {
			return;  // already as asked
		}
		Console("tdetect");
		g_soakNoDetect = !on;
	}

	void SoakTogglesOff()
	{
		if (!g_soakToggled) {
			return;
		}
		Console("tgm");
		if (g_soakNoDetect) {
			Console("tdetect");
		}
		g_soakToggled = false;
		g_soakNoDetect = false;
	}

	void CleanupBegin()
	{
		g_clean = Clean{};
		g_clean.active = true;
		g_clean.start = std::chrono::steady_clock::now();
		if (!OnMainThread()) {
			return;  // CleanupStep refuses
		}
		for (const Taken& t : g_taken) {
			if (t.count) {
				Console("player.removeitem %X %u", t.form, t.count);
			}
		}
		g_taken.clear();
	}

	bool CleanupStep(std::uint32_t& left)
	{
		left = 0;
		if (!g_clean.active) {
			return true;
		}
		if (!OnMainThread()) {
			left = static_cast<std::uint32_t>(g_registry.size());
			Out("cleanup refused: not on the main thread; %u actors and the toggles (%d) are left as they are", left, g_toggled);
			g_clean.active = false;
			return true;
		}
		Sweep();
		++g_clean.ticks;
		const auto seconds = static_cast<std::uint64_t>(
			std::chrono::duration_cast<std::chrono::seconds>(std::chrono::steady_clock::now() - g_clean.start).count());
		const bool timedOut = seconds >= kCleanupSeconds;
		if (g_clean.phase == 0) {
			for (const std::uint32_t id : g_registry) {
				if (std::find(g_clean.issued.begin(), g_clean.issued.end(), id) != g_clean.issued.end()) {
					continue;
				}
				g_clean.issued.push_back(id);
				if (Removed(id)) {
					continue;  // gone already: nothing to send
				}
				On(id, "disable");
				On(id, "markfordelete");
				g_clean.ticks = 0;
			}
			std::uint32_t notRemoved = 0;
			for (const std::uint32_t id : g_registry) {
				notRemoved += Removed(id) ? 0u : 1u;
			}
			const std::uint32_t open = OpenSpawns();
			// Done when no placeatme is open, every line ran, every fixture shows removed, and a frame passed since
			// the last line (its effect is read at a later Tick).
			if (open == 0 && notRemoved == 0 && ConsolePending() == 0 && g_clean.ticks >= 1) {
				Out("cleanup: %zu fixtures removed, no spawn open, after %llu s", g_registry.size(), static_cast<unsigned long long>(seconds));
				g_clean.phase = 1;
			} else if (timedOut) {
				g_clean.left = notRemoved + open;
				Out("cleanup: after %llu s %u fixtures not removed, %u spawns still open, %llu console lines queued: %s",
					static_cast<unsigned long long>(kCleanupSeconds), notRemoved, open, static_cast<unsigned long long>(ConsolePending()),
					g_clean.left ? "tgm, tcai and tdetect stay ON" : "nothing left, the toggles go back");
				g_clean.phase = 1;
			} else {
				return false;
			}
		}
		if (g_clean.phase == 1) {
			if (g_toggled && g_clean.left == 0) {
				ToggleWorld();  // tgm off only now: every late spawn is removed
			}
			if (g_selected || g_toggled) {
				Select(kPlayerId);
			}
			g_selected = false;
			g_clean.ticks = 0;
			g_clean.phase = 2;
			return false;
		}
		// Phase 2: the last lines run (removeitem, toggles, prid) before the run reports.
		if (ConsolePending() != 0 && !timedOut) {
			return false;
		}
		if (ConsolePending() != 0) {
			Out("cleanup: %llu console lines still queued after %llu s", static_cast<unsigned long long>(ConsolePending()),
				static_cast<unsigned long long>(kCleanupSeconds));
		}
		if (g_clean.left == 0) {
			g_registry.clear();
		}
		left = g_clean.left;
		g_clean.active = false;
		return true;
	}
}
