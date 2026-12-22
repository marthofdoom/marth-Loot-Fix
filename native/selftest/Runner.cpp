#include "SelfTest.h"
#include "SelfTest_internal.h"

#include "Patch.h"
#include "Version.h"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <iterator>
#include <sstream>

#include <Windows.h>

namespace swl::selftest
{
	RunFlags g_flags;

	namespace
	{
		using Clock = std::chrono::steady_clock;

		constexpr std::uint64_t kWatchdogSeconds = 600;  // 10 minutes of real time for the whole run (6)

		// Data\SFSE\Plugins\marthLootFix.selftest.ini (2.1). Read only by the dev build.
		struct Ini
		{
			bool                     found = false;
			bool                     run = false;
			std::uint32_t            startFrames = 600;
			std::string              home = "QASmoke";
			std::string              away = "CityNewAtlantisLodgeInt";
			std::vector<std::string> tests;  // empty: all
			bool                     probe = false;
		};

		enum class State : std::uint8_t
		{
			Off,     // no run asked for, or refused
			Armed,   // waiting for the player to be in the world
			Running,
			Done,    // once per game process
		};

		Ini                         g_ini;
		State                       g_state = State::Off;
		std::vector<const TestDef*> g_plan;
		std::vector<std::string>    g_notBuilt;  // asked for in sTests, part of a later stage
		std::size_t                 g_index = 0;
		Ctx                         g_ctx;
		std::uint64_t               g_frame = 0;
		std::uint32_t               g_inWorld = 0;
		bool                        g_worldSet = false;
		Clock::time_point           g_start;
		Clock::time_point           g_armedAt;

		// The frame task's calls while armed or running (plan 3.4). SFSE 0.2.17 runs its tasks after every return of
		// 0x28D7FD0, a deferred-command queue's execute that the engine calls from at least 16 sites: on the main
		// thread from the main loop (0x1888504, 0x18892DD, 0x18892F0) and from other threads too. Only a call on the
		// engine's main thread whose frame counter differs from the last such call steps the run. SFSE holds its
		// task mutex around every call, so these counters are never touched by two threads at once.
		struct TaskCalls
		{
			std::uint64_t all = 0;
			std::uint64_t mainFrames = 0;  // stepped the run
			std::uint64_t mainRepeat = 0;  // main thread, same engine frame as the last step
			std::uint64_t other = 0;       // another thread
			std::uint32_t threads[4]{};    // the first other threads seen
			std::uint32_t threadCount = 0;
		};
		TaskCalls     g_task;
		std::uint32_t g_lastEngineFrame = 0;
		bool          g_haveEngineFrame = false;

		void NoteOtherThread(std::uint32_t id)
		{
			for (std::uint32_t i = 0; i < g_task.threadCount; ++i) {
				if (g_task.threads[i] == id) {
					return;
				}
			}
			if (g_task.threadCount < std::size(g_task.threads)) {
				g_task.threads[g_task.threadCount++] = id;
			}
		}

		void FactTaskCalls()
		{
			char threads[64] = "none";
			std::size_t used = 0;
			for (std::uint32_t i = 0; i < g_task.threadCount && used < sizeof(threads); ++i) {
				const int n = std::snprintf(threads + used, sizeof(threads) - used, "%s%u", i ? "," : "", g_task.threads[i]);
				used += n > 0 ? static_cast<std::size_t>(n) : 0;
			}
			Out("FACT frametask calls=%llu main.frames=%llu main.repeat=%llu other=%llu other.threads=%s main.thread=%u",
				static_cast<unsigned long long>(g_task.all), static_cast<unsigned long long>(g_task.mainFrames),
				static_cast<unsigned long long>(g_task.mainRepeat), static_cast<unsigned long long>(g_task.other), threads, EngineMainThread());
		}

		std::string Trim(std::string s)
		{
			while (!s.empty() && std::isspace(static_cast<unsigned char>(s.back()))) {
				s.pop_back();
			}
			std::size_t i = 0;
			while (i < s.size() && std::isspace(static_cast<unsigned char>(s[i]))) {
				++i;
			}
			return s.substr(i);
		}

		std::string Lower(std::string s)
		{
			for (char& ch : s) {
				ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
			}
			return s;
		}

		std::string Upper(std::string s)
		{
			for (char& ch : s) {
				ch = static_cast<char>(std::toupper(static_cast<unsigned char>(ch)));
			}
			return s;
		}

		void Parse(std::istream& in, Ini& ini)
		{
			std::string line;
			while (std::getline(in, line)) {
				line = Trim(line);
				if (line.empty() || line[0] == ';' || line[0] == '#' || line[0] == '[') {
					continue;
				}
				const std::size_t eq = line.find('=');
				if (eq == std::string::npos) {
					continue;
				}
				const std::string key = Lower(Trim(line.substr(0, eq)));
				std::string       value = Trim(line.substr(eq + 1));
				if (const std::size_t comment = value.find(';'); comment != std::string::npos) {
					value = Trim(value.substr(0, comment));
				}
				if (key == "brun") {
					ini.run = value == "1";
				} else if (key == "istartframes") {
					// At least 1: 0 or garbage would start the run before the player is in the world.
					const unsigned long frames = std::strtoul(value.c_str(), nullptr, 10);
					ini.startFrames = frames < 1 ? 1u : frames > 0xFFFFFFu ? 0xFFFFFFu : static_cast<std::uint32_t>(frames);
				} else if (key == "shomecell" && !value.empty()) {
					ini.home = value;
				} else if (key == "sawaycell" && !value.empty()) {
					ini.away = value;
				} else if (key == "stests") {
					std::stringstream list(value);
					std::string       id;
					while (std::getline(list, id, ',')) {
						if (!(id = Upper(Trim(id))).empty()) {
							ini.tests.push_back(id);
						}
					}
				} else if (key == "bprobeprocessfree") {
					ini.probe = value == "1";
				} else {
					Out("ini: unknown key %s, ignored", key.c_str());
				}
			}
		}

		const TestDef* FindTest(const std::string& id)
		{
			for (std::size_t i = 0; i < kTestCount; ++i) {
				if (id == kTests[i].id) {
					return &kTests[i];
				}
			}
			return nullptr;
		}

		// The tests of the run, in table order. False (with the reason logged) for an unknown id or a broken dependency.
		bool BuildPlan()
		{
			g_plan.clear();
			g_notBuilt.clear();
			for (std::size_t i = 0; i < kTestCount; ++i) {
				const TestDef& t = kTests[i];
				const bool     asked = g_ini.tests.empty() || i == 0 ||
				                   std::find(g_ini.tests.begin(), g_ini.tests.end(), std::string(t.id)) != g_ini.tests.end();
				if (asked) {
					g_plan.push_back(&t);  // T00 always
				}
			}
			for (const std::string& id : g_ini.tests) {
				if (FindTest(id)) {
					continue;
				}
				const bool digits = id.size() == 3 && id[0] == 'T' && std::isdigit(static_cast<unsigned char>(id[1])) &&
				                    std::isdigit(static_cast<unsigned char>(id[2]));
				if (digits && std::strtoul(id.c_str() + 1, nullptr, 10) <= 18) {
					g_notBuilt.push_back(id);  // a test of a later stage (ST-B to ST-D)
					continue;
				}
				Out("RUN refused: sTests names %s, which is not a test", id.c_str());
				return false;
			}
			for (std::size_t i = 0; i < g_plan.size(); ++i) {
				const char* needs = g_plan[i]->needs;
				if (!needs) {
					continue;
				}
				const bool before = std::any_of(g_plan.begin(), g_plan.begin() + static_cast<std::ptrdiff_t>(i),
					[&](const TestDef* t) { return std::string(t->id) == needs; });
				if (!before) {
					Out("RUN refused: %s needs %s in the same run (sTests)", g_plan[i]->id, needs);
					return false;
				}
			}
			return true;
		}

		std::uint64_t Seconds() { return static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::seconds>(Clock::now() - g_start).count()); }

		void Begin()
		{
			const TestDef& t = *g_plan[g_index];
			if (!g_worldSet && g_index > 0) {
				// After the preflight passed (main thread): spawned pirates are hostile and nobody plays (2.2).
				ToggleWorld();
				g_worldSet = true;
			}
			g_ctx = Ctx{};
			g_ctx.id = t.id;
			g_ctx.name = t.name;
			g_ctx.frame = g_frame;
			g_ctx.phaseFrame = g_frame;
			g_ctx.lost = LostLines();
			Out("BEGIN %s %s frame=%llu", t.id, t.name, static_cast<unsigned long long>(g_frame));
		}

		// The one exit path (2.2): also after an abort and the watchdog.
		void Finish(const char* restReason)
		{
			for (std::size_t i = g_index; i < g_plan.size(); ++i) {
				AddRow(g_plan[i]->id, g_plan[i]->name, Result::Invalid, restReason);
			}
			for (const std::string& id : g_notBuilt) {
				AddRow(id.c_str(), "(later stage)", Result::Skip, "not built yet (ST-A has T00 to T04)");
			}
			g_index = g_plan.size();
			const std::uint32_t left = Cleanup();
			const DyingStats&   d = Dying();
			// The mod's own "dying ... life1=<n> frames" counts clothes-job runs, one per frame-task call on any
			// thread, not engine frames: FACT frametask gives the calls per engine frame.
			Out("FACT dying n=%u min=%u max=%u open=%u unit=frametask.calls", d.n, d.min, d.max, d.open);
			FactTaskCalls();
			Summary(g_frame, Seconds());
			if (left) {
				Out("RUN end cleanup=left %u actors", left);
			} else {
				Out("RUN end cleanup=ok");
			}
			g_state = State::Done;
		}

		void Start()
		{
			if (!PlayerInWorld()) {
				g_inWorld = 0;  // stays armed
				return;
			}
			g_state = State::Running;
			g_start = Clock::now();
			g_index = 0;
			g_worldSet = false;
			Out("RUN start build=%s tests=%zu home=%s away=%s probe=0 (DEV BUILD — never ship)", LOOTFIX_VERSION_TEXT, g_plan.size() + g_notBuilt.size(), g_ini.home.c_str(),
				g_ini.away.c_str());
			Out("this run spawns and kills actors next to the player and toggles tgm, tcai and tdetect: a test profile only, never a played save");
			Out("the run steps only on the engine main thread %u, once per engine frame (0x58D5870); frame-task calls on other threads are counted, nothing else",
				EngineMainThread());
			FactTaskCalls();
			Begin();
		}
	}

	void VerifySeats(const AddressLibrary& library, const ImageView& image)
	{
		g_flags.verified = false;
		std::uint32_t bad = 0;
		char          line[400];
		for (const Seat& seat : kStSeats) {
			const bool ok = (seat.kind == Kind::CheckCode || seat.kind == Kind::CheckData) && !patch::TouchesForbiddenSlot(seat.At(), 8) &&
			                VerifySeat(seat, library, image, line, sizeof(line));
			bad += ok ? 0 : 1;
			Out("seat %s", line);
		}
		for (const Range& range : kStRanges) {
			const bool ok = VerifyRange(range, library, image, line, sizeof(line));
			bad += ok ? 0 : 1;
			Out("%s", line);
		}
		if (bad) {
			Out("table: %u of %u rows refused: the self-test is off, the mod is not affected", bad, static_cast<std::uint32_t>(kStCount) + static_cast<std::uint32_t>(kStRangeCount));
			return;
		}
		ResolveEngine(reinterpret_cast<std::uintptr_t>(image.base));
		g_flags.verified = true;
		Out("table: %u functions and globals and %u ranges verified", static_cast<std::uint32_t>(kStCount), static_cast<std::uint32_t>(kStRangeCount));
	}

	void VerifyAgain(const AddressLibrary& library, const ImageView& image)
	{
		g_flags.rechecked = false;
		if (!g_flags.verified) {
			return;
		}
		std::uint32_t bad = 0;
		char          line[400];
		for (const Seat& seat : kStSeats) {
			if (seat.kind == Kind::CheckCode && !VerifySeat(seat, library, image, line, sizeof(line))) {
				++bad;
				Out("seat %s", line);  // only failures, as the mod's own check after data load
			}
		}
		for (const Range& range : kStRanges) {
			if (!VerifyRange(range, library, image, line, sizeof(line))) {
				++bad;
				Out("%s", line);
			}
		}
		if (bad) {
			g_flags.verified = false;
			Out("table: %u rows changed after data load: the self-test is off, the mod is not affected", bad);
			return;
		}
		g_flags.rechecked = true;
		Out("table: checked again after data load, functions and %u ranges unchanged", static_cast<std::uint32_t>(kStRangeCount));
	}

	bool ReadIni(const std::wstring& gameFolder)
	{
		g_ini = Ini{};
		g_state = State::Off;
		g_flags = RunFlags{};
		const std::wstring path = gameFolder + L"Data\\SFSE\\Plugins\\marthLootFix.selftest.ini";
		Out("DEV BUILD — never ship: self-test DLL %s", LOOTFIX_VERSION_TEXT);
		std::ifstream in(path.c_str());
		if (!in) {
			Out("ini: %ls not found: no run", path.c_str());
			return false;
		}
		g_ini.found = true;
		Parse(in, g_ini);
		std::string tests;
		for (const std::string& id : g_ini.tests) {
			tests += (tests.empty() ? "" : ",") + id;
		}
		Out("ini: bRun=%d iStartFrames=%u sHomeCell=%s sAwayCell=%s sTests=%s bProbeProcessFree=%d", g_ini.run, g_ini.startFrames, g_ini.home.c_str(),
			g_ini.away.c_str(), tests.empty() ? "(all)" : tests.c_str(), g_ini.probe);
		if (g_ini.probe) {
			Out("ini: bProbeProcessFree=1 is ignored: the ST-D probe is not built yet");
		}
		if (g_ini.run) {
			Out("a run is asked for: bLogChecks is forced on (the run reads the check lines)");
		}
		return g_ini.run;
	}

	void OnDataLoaded(bool installed)
	{
		g_flags.installed = installed;
		if (!g_ini.run || g_state != State::Off) {
			return;
		}
		if (!g_flags.verified) {
			Out("RUN not started: the self-test table did not verify");
			g_state = State::Done;
			return;
		}
		if (!installed) {
			Out("RUN not started: the mod is not installed (see the OFF line)");
			g_state = State::Done;
			return;
		}
		if (!g_flags.rechecked) {
			Out("RUN not started: the self-test table was not checked again after data load");
			g_state = State::Done;
			return;
		}
		if (!BuildPlan()) {
			g_state = State::Done;
			return;
		}
		g_frame = 0;
		g_inWorld = 0;
		g_task = TaskCalls{};
		g_haveEngineFrame = false;
		g_armedAt = Clock::now();
		g_state = State::Armed;
		Out("armed: %zu tests; the run starts once the player has been in the world for %u frames in a row", g_plan.size(), g_ini.startFrames);
	}

	void Tick()
	{
		if (g_state != State::Armed && g_state != State::Running) {
			return;
		}
		++g_task.all;
		if (!OnMainThread()) {
			// Not the engine's main thread (plan 3.4): no engine call, no console line, no step. Only counted, and an
			// armed run that never once got a main-thread call in the watchdog's time is called off (fail closed).
			++g_task.other;
			NoteOtherThread(GetCurrentThreadId());
			const auto armed = static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::seconds>(Clock::now() - g_armedAt).count());
			if (g_state == State::Armed && g_task.mainFrames == 0 && armed >= kWatchdogSeconds) {
				Out("RUN not started: in %llu seconds the frame task never ran on the engine main thread (id %u)", static_cast<unsigned long long>(armed),
					EngineMainThread());
				FactTaskCalls();
				g_state = State::Done;
			}
			return;
		}
		const std::uint32_t engineFrame = EngineFrame();
		if (g_haveEngineFrame && engineFrame == g_lastEngineFrame) {
			++g_task.mainRepeat;  // a second call in the same main-loop pass
			return;
		}
		g_haveEngineFrame = true;
		g_lastEngineFrame = engineFrame;
		++g_task.mainFrames;
		++g_frame;
		if (g_state == State::Armed) {
			g_inWorld = PlayerInWorld() ? g_inWorld + 1 : 0;
			if (g_inWorld >= g_ini.startFrames) {
				Start();
			}
			return;
		}
		if (Seconds() >= kWatchdogSeconds) {
			const TestDef& t = *g_plan[g_index];
			AddRow(t.id, t.name, Result::Invalid, "watchdog: 10 minutes");
			++g_index;
			Finish("not run: watchdog");
			return;
		}
		Ctx& c = g_ctx;
		c.frame = g_frame;
		g_plan[g_index]->step(c);
		if (!c.done) {
			return;
		}
		AddRow(c.id, c.name, c.result, c.reason);
		++g_index;
		if (c.abortRun) {
			Finish("not run: preflight failed");
		} else if (g_index == g_plan.size()) {
			Finish("");
		} else {
			Begin();
		}
	}
}
