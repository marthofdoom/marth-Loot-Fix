#include "SelfTest.h"
#include "SelfTest_internal.h"

#include "Engine.h"
#include "LoadWatch.h"
#include "Patch.h"
#include "Version.h"

#include <algorithm>
#include <atomic>
#include <cctype>
#include <cstddef>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iterator>
#include <sstream>

#include <Windows.h>
#include <ShlObj.h>
#include <TlHelp32.h>

#include "PluginAPI.h"

namespace swl::selftest
{
	RunFlags g_flags;

	namespace
	{
		using Clock = std::chrono::steady_clock;

		constexpr std::uint64_t kWatchdogSeconds = 600;
		constexpr std::uint64_t kRoundSeconds = 60;  // added to the watchdog per iRepeatLoad round
		constexpr std::uint32_t kMaxRepeatLoad = 50;

		// The default soak scenes (13), about 240 s each: name|cell editor id|marker form id or empty|seconds[|fight].
		constexpr char kDefaultScenes[] = "spaceport|NewAtlantisSpaceport|00004D83|240;shop|CityNewAtlantisStoreOutland||240;"
		                                  "surface|LC017NASAExt01||240;fight|LC017NASAExt01||240|fight";  // 10 minutes of real time for the whole run (6)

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
			// The soak (13): after the tests and the cleanup, a busy scene for a performance run. Empty cell or 0
			// seconds: none. NewAtlantisSpaceport is an exterior CELL of the NewAtlantis worldspace (0x1251B) in
			// Starfield.esm (0x125B6); 00004D83 is NA_NAT_SpaceportMarkerRef, an XMarkerHeading (base 0x34) in that
			// worldspace's persistent cell, where the transit puts the player at the spaceport.
			std::string   soakCell = "NewAtlantisSpaceport";
			std::string   soakMarker = "00004D83";
			std::uint32_t soakSeconds = 1500;
			// The scene list (13), name|cell|marker|seconds[|fight];... Set (the default), it replaces the three keys
			// above; empty, they make one scene. Defaults, DATA (Starfield.esm): the spaceport as above; the shop
			// CityNewAtlantisStoreOutland (interior CELL 0x25C679, 1 ACHR); the Earth surface LC017NASAExt01 (exterior CELL
			// 0x25E10E of WRLD lc017world 0x25E111, no ACHR in any of its cells: the NASA site on Earth, no settlement);
			// a fight in the same place. No space scene: the profile starts with coc QASmoke and has no ship placed in
			// orbit, and no console route that puts the player's ship in orbit was found reliable (not verified in the exe).
			std::string scenes = kDefaultScenes;
			// Soak timescale probe: does a periodic hitch follow game time? At timescaleAt seconds into the soak the
			// TimeScale global goes to timescale for timescaleFor seconds, then back. timescaleAt 0: off.
			std::uint32_t timescaleAt = 0;  // off by default since the scene list (owner's performance recording)
			std::uint32_t timescaleFor = 240;
			float         timescale = 40.0f;
			// Fix round "run 9: the two loops", the A/B for run 10: 0 = the frame seat skips its load watch
			// (WatchForLoad, 26b8b08), so the release behaves as 7f94b2e did across a load (nothing cleared). Dev only.
			bool watchLoad = true;
			std::uint32_t repeatLoad = 0;  // T15 then T16 again this many times after the tests (0: off)
		};

		enum class State : std::uint8_t
		{
			Off,     // no run asked for, or refused
			Armed,   // waiting for the player to be in the world
			Running,
			Cleaning,  // Finish: CleanupStep once per frame
			Travel,    // soak: coc, then the marker
			Settle,    // soak: settle in the scene (a fight spawns its pirates)
			Scene,     // soak: the scene's seconds
			FightCleanup,  // soak: a fight's pirates removed
			Done,      // once per game process
		};

		Ini                         g_ini;
		State                       g_state = State::Off;
		std::vector<const TestDef*> g_plan;
		std::vector<std::string>    g_notBuilt;  // asked for in sTests, part of a later stage
		std::vector<std::string>    g_ids;       // g_plan's row ids (rows keep the pointers): T15#01 in a round
		std::size_t                 g_listed = 0;  // g_plan's entries before the iRepeatLoad rounds
		std::size_t                 g_index = 0;
		Ctx                         g_ctx;
		std::uint64_t               g_frame = 0;
		std::uint32_t               g_inWorld = 0;
		bool                        g_worldSet = false;
		Clock::time_point           g_start;
		std::uint64_t               g_runMs = 0;      // wall time from RUN start to the end of the tests
		std::uint64_t               g_runFrames = 0;  // engine frames over the same span
		std::uint64_t               g_startFrame = 0; // g_frame at RUN start

		// Soak (13).
		constexpr std::uint64_t kTravelSeconds = 180;  // coc and moveto, loading screens included
		constexpr std::uint64_t kSettleSeconds = 5;    // in the scene before SCENE begin
		constexpr std::uint32_t kFightPirates = 3;
		constexpr std::uint32_t kFightBase = 0x0005432B;  // LvlCrimsonFleet_Officer, as the tests
		// placeatme's third argument (PlaceAtMe takes 4: object, count, distance, direction; 0xC1496 table entry).
		// INFERRED: game units of about 1.43 cm, so 1000 is about 14 m in front of the player.
		constexpr std::uint32_t kFightDistance = 1000;
		constexpr std::uint64_t kFightSpawnFrames = 300;
		// A pirate's spawn that cannot be issued because an earlier ticket is still open (one spawn in flight) for this
		// many frames skips the fight (review finding 3): its pirates so far go through the fight's cleanup, tgm stays on.
		constexpr std::uint64_t kFightBlockedFrames = 600;
		struct Scene
		{
			std::string   name, cell, marker;
			std::uint32_t seconds = 0;
			bool          fight = false;
		};
		constexpr std::uint32_t kArriveFrames = 300;   // in the world, frames in a row, after a travel line
		constexpr std::uint64_t kArriveSeconds = 5;    // and at least this long
		struct SoakState
		{
			std::vector<Scene> scenes;
			std::size_t       index = 0;
			std::uint32_t     scenesDone = 0;
			bool              arrived = false;  // the travel of the current scene's cell arrived
			Clock::time_point settleStart, sceneStart;
			std::uint64_t     sceneFrame = 0;
			std::uint32_t     fightStep = 0, ticket = 0, fightLeft = 0;
			std::uint64_t     ticketFrame = 0;
			bool              blocked = false;      // SpawnIssue refused since blockedFrame (an earlier ticket open)
			std::uint64_t     blockedFrame = 0;
			std::uint32_t     step = 0;  // Travel: 0 coc, 1 marker
			std::uint32_t     fromCell = 0;
			std::uint32_t     inRow = 0;
			std::uint32_t     marker = 0;
			Clock::time_point stepStart;
			Clock::time_point start;  // the first SCENE begin: SOAK minute lines count from here
			std::uint64_t     startFrame = 0;
			std::uint64_t     minuteFrame = 0;
			std::uint32_t     minutes = 0;
			// Timescale probe: 0 not yet, 1 set issued (waiting for the effect), 2 changed, 3 restore issued, 4 done.
			std::uint32_t     ts = 0;
			float             tsOld = 20.0f;
			float             tsWant = 20.0f;
			float             gsOld = 15.0f;   // fCalendarTimeScaleGround before the probe
			std::uint64_t     tsFrame = 0;  // frame the last timescale line was issued
			Clock::time_point tsSince;      // the change took effect (2)
		};
		SoakState g_soak;

		// The dev-only SFSE task's counts (OnTaskCall) and the frame seat's flag around its call of the original
		// (InSeatOriginal), for FACT frameseat (Docs/PLAN-THREADING.md 7.2). SFSE runs its tasks after every run of a
		// command queue (0x28D7FD0, 16 call sites), on the main thread and on others, under its task mutex, so one
		// writer at a time; Tick reads them on the main thread, hence atomics. Counted from the task's registration.
		struct TaskCounts
		{
			std::atomic<std::uint64_t> calls{ 0 };
			std::atomic<std::uint64_t> main{ 0 };    // on the engine's main thread
			std::atomic<std::uint64_t> other{ 0 };   // on another thread
			std::atomic<std::uint64_t> atSeat{ 0 };  // per frame value: its first main-thread call was inside S10's own call
			std::atomic<std::uint64_t> away{ 0 };    // ... was elsewhere (0x2912BF0, say: plan 2.3)
			std::atomic<std::uint32_t> threads[4]{}; // the first other threads seen
			std::atomic<std::uint32_t> threadCount{ 0 };
			std::atomic<std::uint32_t> lastFrame{ 0 };
			std::atomic<bool>          haveFrame{ false };
		};
		TaskCounts        g_task;
		std::atomic<bool> g_inSeat{ false };  // main thread writes, main-thread task calls read
		const FrameGate*  g_gate = nullptr;   // the seat's gate, set by Tick
		std::uint32_t     g_lastEngineFrame = 0;
		bool              g_haveEngineFrame = false;
		Clock::time_point g_lastTick;
		bool              g_haveTick = false;
		std::uint64_t     g_gapMs = 0;
		bool              g_saveMade = false;
		bool              g_saveDeleted = false;  // DeleteRunSave deleted at least one of its files

		// Fix round "run 7: hang after coc". Run 7 went silent for 14 minutes after T16's second coc while the game kept
		// presenting frames: no Tick ran (T16's 180 s travel timeout and the 600 s watchdog both need one). The main
		// loop runs another pass instead of 0x1888410 while Main+0x458 is set (0x189D7A9 -> 0x18891E0, READ): that pass
		// runs the command queue (0x18892DD, 0x18892F0) but not the seat's call site 0x1888504, so S10 does not run there
		// and the SFSE task does. So: a WAIT line from Tick every kBeatSeconds while the run is active (a runner that
		// steps but waits), and a STALL line from the dev task on the engine's main thread when no Tick ran for
		// kStallSeconds (the seat not stepping; the task's counts tell the seat's own call from the other pass).
		constexpr std::uint64_t kBeatSeconds = 30;
		constexpr std::uint64_t kStallSeconds = 30;
		Clock::time_point       g_lastBeat;
		Clock::time_point       g_testSince;  // Begin
		Clock::time_point       g_lastStall;
		bool                    g_haveStall = false;
		std::uint32_t           g_stalls = 0;  // STALL lines since the last Tick
		// At the last Tick: the seat's gate counts and the task's main-thread counts, for the STALL line's deltas.
		std::uint64_t g_tickGateCalls = 0, g_tickGateSame = 0, g_tickTaskMain = 0, g_tickTaskAtSeat = 0, g_tickTaskAway = 0;

		const char* StateName(State s)
		{
			switch (s) {
			case State::Off: return "off";
			case State::Armed: return "armed";
			case State::Running: return "running";
			case State::Cleaning: return "cleaning";
			case State::Travel: return "soak.travel";
			case State::Settle: return "soak.settle";
			case State::Scene: return "soak.scene";
			case State::FightCleanup: return "soak.fightcleanup";
			case State::Done: return "done";
			}
			return "?";
		}

		// OnGameMessage (any thread): SFSE's save and load messages.
		std::atomic<std::uint64_t> g_saves{ 0 }, g_preLoads{ 0 }, g_loads{ 0 };

		void NoteOtherThread(std::uint32_t id)
		{
			const std::uint32_t n = g_task.threadCount.load(std::memory_order_relaxed);
			for (std::uint32_t i = 0; i < n; ++i) {
				if (g_task.threads[i].load(std::memory_order_relaxed) == id) {
					return;
				}
			}
			if (n < std::size(g_task.threads)) {
				g_task.threads[n].store(id, std::memory_order_relaxed);
				g_task.threadCount.store(n + 1, std::memory_order_release);
			}
		}

		void FactFrameSeat()
		{
			char        threads[64] = "none";
			std::size_t used = 0;
			const std::uint32_t n = g_task.threadCount.load(std::memory_order_acquire);
			for (std::uint32_t i = 0; i < n && used < sizeof(threads); ++i) {
				const int w = std::snprintf(threads + used, sizeof(threads) - used, "%s%u", i ? "," : "", g_task.threads[i].load(std::memory_order_relaxed));
				used += w > 0 ? static_cast<std::size_t>(w) : 0;
			}
			const auto u = [](std::uint64_t v) { return static_cast<unsigned long long>(v); };
			const auto a = [](const std::atomic<std::uint64_t>& v) { return static_cast<unsigned long long>(v.load(std::memory_order_relaxed)); };
			Out("FACT frameseat calls=%llu frames=%llu same=%llu notmain=%llu task.calls=%llu task.main=%llu task.other=%llu task.threads=%s gate.atseat=%llu gate.away=%llu main.thread=%u",
				u(g_gate ? g_gate->Calls() : 0), u(g_gate ? g_gate->Frames() : 0), u(g_gate ? g_gate->SameFrames() : 0), u(g_gate ? g_gate->NotMainCalls() : 0),
				a(g_task.calls), a(g_task.main), a(g_task.other), threads, a(g_task.atSeat), a(g_task.away), EngineMainThread());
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
				} else if (key == "ssoakscenes") {
					ini.scenes = value;  // empty: the three keys below make one scene
				} else if (key == "ssoakcell") {
					ini.soakCell = value;  // empty: no soak
				} else if (key == "ssoakmarker") {
					ini.soakMarker = value;  // empty: stay where coc put the player
				} else if (key == "isoakseconds") {
					const unsigned long seconds = std::strtoul(value.c_str(), nullptr, 10);
					ini.soakSeconds = seconds > 86400ul ? 86400u : static_cast<std::uint32_t>(seconds);
				} else if (key == "isoaktimescaleat") {
					ini.timescaleAt = static_cast<std::uint32_t>(std::min<unsigned long>(std::strtoul(value.c_str(), nullptr, 10), 86400ul));
				} else if (key == "isoaktimescalefor") {
					ini.timescaleFor = static_cast<std::uint32_t>(std::min<unsigned long>(std::strtoul(value.c_str(), nullptr, 10), 86400ul));
				} else if (key == "fsoaktimescale") {
					const float f = std::strtof(value.c_str(), nullptr);
					ini.timescale = f > 0.0f && f <= 10000.0f ? f : ini.timescale;
				} else if (key == "bprobeprocessfree") {
					ini.probe = value == "1";
				} else if (key == "bwatchload") {
					ini.watchLoad = value != "0";
				} else if (key == "irepeatload") {
					ini.repeatLoad = static_cast<std::uint32_t>(std::min<unsigned long>(std::strtoul(value.c_str(), nullptr, 10), kMaxRepeatLoad));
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

		// The iRepeatLoad rounds after the tests (T15 then T16 each, whatever sTests names), and every entry's row id.
		void AddRounds()
		{
			g_listed = g_plan.size();
			for (std::uint32_t k = 0; k < g_ini.repeatLoad; ++k) {
				g_plan.push_back(FindTest("T15"));
				g_plan.push_back(FindTest("T16"));
			}
			g_ids.clear();
			for (std::size_t i = 0; i < g_plan.size(); ++i) {
				std::string id = g_plan[i]->id;
				if (i >= g_listed) {
					char round[8];
					std::snprintf(round, sizeof(round), "#%02zu", (i - g_listed) / 2 + 1);
					id += round;
				}
				g_ids.push_back(id);
			}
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
					g_notBuilt.push_back(id);  // a test of a later stage (ST-C, ST-D)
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
			AddRounds();
			return true;
		}

		std::uint64_t SecondsSince(Clock::time_point t) { return static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::seconds>(Clock::now() - t).count()); }
		std::uint64_t Seconds() { return SecondsSince(g_start); }

		std::string Wall()
		{
			SYSTEMTIME now{};
			GetLocalTime(&now);
			char text[32];
			std::snprintf(text, sizeof(text), "%04u-%02u-%02u %02u:%02u:%02u", now.wYear, now.wMonth, now.wDay, now.wHour, now.wMinute, now.wSecond);
			return text;
		}

		// The scene list of the INI (13): sSoakScenes, else one scene from sSoakCell, sSoakMarker, iSoakSeconds.
		std::vector<Scene> ParseScenes(bool log)
		{
			std::vector<Scene> out;
			if (g_ini.scenes.empty()) {
				if (!g_ini.soakCell.empty() && g_ini.soakSeconds > 0) {
					out.push_back({ "soak", g_ini.soakCell, g_ini.soakMarker, g_ini.soakSeconds, false });
				}
				return out;
			}
			std::stringstream list(g_ini.scenes);
			std::string       entry;
			while (std::getline(list, entry, ';')) {
				if ((entry = Trim(entry)).empty()) {
					continue;
				}
				std::vector<std::string> f;
				std::stringstream        fields(entry);
				std::string              x;
				while (std::getline(fields, x, '|')) {
					f.push_back(Trim(x));
				}
				const unsigned long seconds = f.size() >= 4 ? std::strtoul(f[3].c_str(), nullptr, 10) : 0;
				if (f.size() < 4 || f.size() > 5 || f[0].empty() || f[1].empty() || seconds == 0 || seconds > 86400 || (f.size() == 5 && Lower(f[4]) != "fight")) {
					if (log) {
						Out("ini: sSoakScenes entry \"%s\" is not name|cell|marker|seconds[|fight]: skipped", entry.c_str());
					}
					continue;
				}
				out.push_back({ f[0], f[1], f[2], static_cast<std::uint32_t>(seconds), f.size() == 5 });
			}
			return out;
		}

		bool SoakAsked() { return !ParseScenes(false).empty(); }

		// A form id of 1 to 8 hex digits, else 0.
		std::uint32_t ParseFormId(const std::string& text)
		{
			if (text.empty() || text.size() > 8 || !std::all_of(text.begin(), text.end(), [](char ch) { return std::isxdigit(static_cast<unsigned char>(ch)) != 0; })) {
				return 0;
			}
			return static_cast<std::uint32_t>(std::strtoul(text.c_str(), nullptr, 16));
		}

		double Fps(std::uint64_t frames, std::uint64_t ms) { return ms ? 1000.0 * static_cast<double>(frames) / static_cast<double>(ms) : 0.0; }

		std::string WallMs();

		void Begin()
		{
			const TestDef& t = *g_plan[g_index];
			if (!g_worldSet && g_index > 0) {
				// After the preflight passed (main thread): spawned pirates are hostile and nobody plays (2.2).
				ToggleWorld();
				g_worldSet = true;
			}
			if (g_index >= g_listed && (g_index - g_listed) % 2 == 0) {
				Out("REPEAT round %zu/%u begin wall=%s", (g_index - g_listed) / 2 + 1, g_ini.repeatLoad, WallMs().c_str());
			}
			g_ctx = Ctx{};  // T15 and T16 reset their own state in phase 0
			g_ctx.id = g_ids[g_index].c_str();
			g_ctx.name = t.name;
			g_ctx.frame = g_frame;
			g_ctx.phaseFrame = g_frame;
			g_ctx.lost = LostLines();
			g_testSince = Clock::now();
			Out("BEGIN %s %s frame=%llu", g_ctx.id, t.name, static_cast<unsigned long long>(g_frame));
		}

		// The one exit path (2.2): also after an abort and the watchdog. The rows now; the cleanup runs over the next
		// frames (CleanupStep, its effects are read at later Ticks), then Report.
		void Finish(const char* restReason)
		{
			for (std::size_t i = g_index; i < g_plan.size(); ++i) {
				AddRow(g_ids[i].c_str(), g_plan[i]->name, Result::Invalid, restReason);
			}
			if (g_saveMade) {
				DeleteRunSave("finish");  // the only delete: not in T15 any more (fix round "run 7: hang after coc")
			}
			for (const std::string& id : g_notBuilt) {
				AddRow(id.c_str(), "(not built)", Result::Skip, id == "T17" ? "not built: the sell price was dropped from v1" :
				                                                   id == "T18" ? "not built: needs the ST-D probe" : "not built (ST-C has T00 to T16)");
			}
			g_index = g_plan.size();
			g_runMs = static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - g_start).count());
			g_runFrames = g_frame - g_startFrame;
			CleanupBegin();
			g_state = State::Cleaning;
		}

		void BeginSoak();

		// After the cleanup: the facts, the table, RUN end; then the soak when asked for and the cleanup was clean.
		void Report(std::uint32_t left)
		{
			const DyingStats& d = Dying();
			// The mod's own "dying ... life1=<n> frames" counts clothes-job runs, one per engine frame (the frame seat
			// S10, Docs/PLAN-THREADING.md 5): the same unit as this run's life1.frames.
			Out("FACT dying n=%u min=%u max=%u open=%u unit=engine.frames", d.n, d.min, d.max, d.open);
			FactFrameSeat();
			// frames are engine frames: 0x58D5870, one increment per main-loop pass (0x1888ACC; 0x1888410 has no loop
			// back over it and one caller, 0x189D7F6). seconds alone rounds a short run to 0.
			Out("FACT run wall.ms=%llu frames=%llu fps=%.1f", static_cast<unsigned long long>(g_runMs), static_cast<unsigned long long>(g_runFrames),
				Fps(g_runFrames, g_runMs));
			Summary(g_runFrames, g_runMs / 1000);
			if (left) {
				Out("RUN end cleanup=left %u actors (tgm, tcai and tdetect stay on)", left);
			} else {
				Out("RUN end cleanup=ok");
			}
			g_soak.scenes = ParseScenes(false);
			if (g_soak.scenes.empty()) {
				g_state = State::Done;
				return;
			}
			if (left || TogglesOn()) {
				Out("RUN soak skipped: the cleanup did not finish (%u actors left), the run's toggles are still on", left);
				g_state = State::Done;
				return;
			}
			BeginSoak();
		}

		std::string WallMs()
		{
			SYSTEMTIME now{};
			GetLocalTime(&now);
			char text[32];
			std::snprintf(text, sizeof(text), "%02u:%02u:%02u.%03u", now.wHour, now.wMinute, now.wSecond, now.wMilliseconds);
			return text;
		}

		constexpr std::uint64_t kTimescaleWait = 300;  // frames the set line's effect is waited for

		// Both the game setting and the global (StTable.h kTimeScaleEsm, after run 4): the engine writes
		// fCalendarTimeScaleGround into TimeScale (0x17DF210), so a `set timescale to` alone is overwritten when that
		// runs. `ground`: the setting's value to set with it.
		void TimescaleIssue(float to, float ground)
		{
			g_soak.tsWant = to;
			g_soak.tsFrame = g_frame;
			Console("setgs fCalendarTimeScaleGround %g", static_cast<double>(ground));
			Console("set timescale to %g", static_cast<double>(to));
		}

		std::string TimescaleNow()
		{
			float      now = 0.0f;
			const bool read = ReadTimescale(now);
			char       text[96];
			std::snprintf(text, sizeof(text), "global=%s ground=%g", read ? std::to_string(now).c_str() : "unresolved", static_cast<double>(TimescaleGround()));
			return text;
		}

		// One frame of the timescale probe (states in SoakState::ts). `ending`: the soak is over; restore first.
		// True while it still needs frames before the soak may end.
		bool TimescaleStep(std::uint64_t seconds, bool ending)
		{
			SoakState& k = g_soak;
			if (k.ts == 0) {
				if (ending || g_ini.timescaleAt == 0 || seconds < g_ini.timescaleAt) {
					return false;
				}
				float now = 0.0f;
				if (ReadTimescale(now)) {
					k.tsOld = now;
				} else {
					k.tsOld = 20.0f;
					Out("SOAK timescale: the TimeScale global (0000003A) did not resolve: 20 assumed as the old value");
				}
				k.gsOld = TimescaleGround();
				TimescaleIssue(g_ini.timescale, g_ini.timescale);
				k.ts = 1;
				return true;
			}
			if (k.ts == 1 || k.ts == 3) {
				float      now = 0.0f;
				const bool read = ReadTimescale(now);
				const bool took = read && now > k.tsWant - 0.001f && now < k.tsWant + 0.001f && ConsolePending() == 0;
				const bool late = g_frame - k.tsFrame >= kTimescaleWait;
				if (!took && !late) {
					return true;
				}
				const float from = k.ts == 1 ? k.tsOld : g_ini.timescale;
				Out("SOAK timescale %g->%g wall=%s %s%s", static_cast<double>(from), static_cast<double>(k.tsWant), WallMs().c_str(), TimescaleNow().c_str(),
					took ? "" : read ? " (effect not seen after 300 frames: the global reads differently)" : " (effect not seen: the global does not resolve)");
				if (k.ts == 1) {
					k.ts = 2;
					k.tsSince = Clock::now();
					if (ending) {
						TimescaleIssue(k.tsOld, k.gsOld);
						k.ts = 3;
					}
				} else {
					k.ts = 4;
				}
				return k.ts != 4 && ending;
			}
			if (k.ts == 2 && (ending || SecondsSince(k.tsSince) >= g_ini.timescaleFor)) {
				TimescaleIssue(k.tsOld, k.gsOld);
				k.ts = 3;
				return true;
			}
			return false;
		}

		void EndSoak(const char* reason)
		{
			if (g_soak.ts == 1 || g_soak.ts == 2 || g_soak.ts == 3) {
				// A guard (SceneStep restores first; travel never changes it): fCalendarTimeScaleGround and the global back.
				Console("setgs fCalendarTimeScaleGround %g", static_cast<double>(g_soak.gsOld));
				Console("set timescale to %g", static_cast<double>(g_soak.tsOld));
				Out("SOAK timescale ->%g wall=%s (restored at the soak's end, effect not waited for)", static_cast<double>(g_soak.tsOld), WallMs().c_str());
				g_soak.ts = 4;
			}
			if (g_soak.fightLeft) {
				// A fight's pirates were not all removed: tgm stays on, so they cannot kill the player.
				Out("RUN soak end: %u fight actors left: tgm stays ON (tdetect too)", g_soak.fightLeft);
			} else {
				SoakTogglesOff();
			}
			const std::uint64_t ms = g_soak.startFrame ? static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - g_soak.start).count()) : 0;
			const std::uint64_t frames = g_soak.startFrame ? g_frame - g_soak.startFrame : 0;
			Out("RUN soak end reason=%s scenes=%u/%zu seconds=%llu frames=%llu fps=%.1f cell=%08X wall=%s", reason, g_soak.scenesDone, g_soak.scenes.size(),
				static_cast<unsigned long long>(ms / 1000), static_cast<unsigned long long>(frames), Fps(frames, ms), CellIdOf(Player()), Wall().c_str());
			g_state = State::Done;
		}

		// The next scene, or the soak's end. A scene in the cell the player is already in (same editor id as the scene
		// before, no marker) needs no travel.
		void StartScene(std::size_t i)
		{
			g_soak.index = i;
			if (i >= g_soak.scenes.size()) {
				EndSoak("done");
				return;
			}
			const Scene& s = g_soak.scenes[i];
			g_soak.marker = ParseFormId(s.marker);
			g_soak.fromCell = CellIdOf(Player());
			g_soak.stepStart = Clock::now();
			g_soak.inRow = 0;
			g_soak.step = 0;
			if (!s.marker.empty() && !g_soak.marker) {
				Out("SCENE %s: marker %s is not a form id (1 to 8 hex digits): no moveto", s.name.c_str(), s.marker.c_str());
			}
			const bool here = i > 0 && Lower(g_soak.scenes[i - 1].cell) == Lower(s.cell) && !g_soak.marker && g_soak.arrived;
			Out("SCENE travel %s cell=%s marker=%s seconds=%u%s%s wall=%s", s.name.c_str(), s.cell.c_str(), g_soak.marker ? Hex8(g_soak.marker).c_str() : "none",
				s.seconds, s.fight ? " fight" : "", here ? " (already there)" : "", WallMs().c_str());
			if (here) {
				g_soak.settleStart = Clock::now();
				g_soak.fightStep = 0;
				g_soak.blocked = false;
				g_state = State::Settle;
				return;
			}
			g_soak.arrived = false;
			Console("coc %s", s.cell.c_str());
			g_state = State::Travel;
		}

		void BeginSoak()
		{
			const std::vector<Scene> scenes = g_soak.scenes;
			g_soak = SoakState{};
			g_soak.scenes = scenes;
			std::uint64_t seconds = 0;
			for (const Scene& s : g_soak.scenes) {
				seconds += s.seconds;
			}
			Out("RUN soak start scenes=%zu seconds=%llu from.cell=%08X wall=%s (tgm and tdetect on, AI on, no input)", g_soak.scenes.size(),
				static_cast<unsigned long long>(seconds), CellIdOf(Player()), Wall().c_str());
			SoakTogglesOn();
			StartScene(0);
		}

		// SOAK minute lines over the whole soak, from the first scene's begin on (travel and settle included).
		void MinuteStep()
		{
			if (!g_soak.startFrame) {
				return;
			}
			const std::uint64_t seconds = SecondsSince(g_soak.start);
			if (seconds < static_cast<std::uint64_t>(g_soak.minutes + 1) * 60) {
				return;
			}
			++g_soak.minutes;
			const std::uint64_t frames = g_frame - g_soak.minuteFrame;
			g_soak.minuteFrame = g_frame;
			const char* scene = g_soak.index < g_soak.scenes.size() ? g_soak.scenes[g_soak.index].name.c_str() : "none";
			Out("SOAK minute=%u seconds=%llu frames=%llu fps=%.1f total.frames=%llu cell=%08X in.world=%d scene=%s%s", g_soak.minutes,
				static_cast<unsigned long long>(seconds), static_cast<unsigned long long>(frames), static_cast<double>(frames) / 60.0,
				static_cast<unsigned long long>(g_frame - g_soak.startFrame), CellIdOf(Player()), PlayerInWorld(), scene,
				g_state == State::Scene ? "" : " (between scenes)");
		}

		// One frame of a scene's travel: coc until the player is in the world in another cell, then the marker. A travel
		// that does not arrive in kTravelSeconds skips the scene.
		void TravelStep()
		{
			const Scene& s = g_soak.scenes[g_soak.index];
			const bool   settled = ConsolePending() == 0 && PlayerInWorld() && (g_soak.step != 0 || CellIdOf(Player()) != g_soak.fromCell);
			g_soak.inRow = settled ? g_soak.inRow + 1 : 0;
			if (g_soak.inRow < kArriveFrames || SecondsSince(g_soak.stepStart) < kArriveSeconds) {
				if (SecondsSince(g_soak.stepStart) >= kTravelSeconds) {
					Out("SCENE skip %s reason=travel.timeout (%s did not arrive in %llu s, cell %08X, %llu console lines queued) wall=%s", s.name.c_str(),
						g_soak.step == 0 ? "coc" : "moveto", static_cast<unsigned long long>(kTravelSeconds), CellIdOf(Player()),
						static_cast<unsigned long long>(ConsolePending()), WallMs().c_str());
					StartScene(g_soak.index + 1);
				}
				return;
			}
			if (g_soak.step == 0) {
				Out("soak: coc %s arrived: cell %08X after %llu s", s.cell.c_str(), CellIdOf(Player()), static_cast<unsigned long long>(SecondsSince(g_soak.stepStart)));
				if (g_soak.marker) {
					g_soak.step = 1;
					g_soak.inRow = 0;
					g_soak.stepStart = Clock::now();
					Console("player.moveto %08X", g_soak.marker);
					return;
				}
			} else {
				Out("soak: moveto %08X arrived: cell %08X after %llu s", g_soak.marker, CellIdOf(Player()),
					static_cast<unsigned long long>(SecondsSince(g_soak.stepStart)));
			}
			g_soak.arrived = true;
			g_soak.settleStart = Clock::now();
			g_soak.fightStep = 0;
			g_soak.blocked = false;
			g_state = State::Settle;
		}

		// Settle kSettleSeconds in the scene; a fight scene then spawns its pirates (one spawn in flight, each through a
		// ticket, so Sweep registers them and the fight's cleanup removes them) and turns detection back on. Then SCENE begin.
		void SettleStep()
		{
			const Scene& s = g_soak.scenes[g_soak.index];
			if (SecondsSince(g_soak.settleStart) < kSettleSeconds) {
				return;
			}
			if (s.fight && g_soak.fightStep < kFightPirates * 2) {
				if (g_soak.fightStep % 2 == 0) {
					g_soak.ticket = SpawnIssue(kFightBase, kFightDistance, 0);
					if (g_soak.ticket == kNoTicket) {
						// An earlier spawn is still open: next frame, for up to kFightBlockedFrames. A ticket that never
						// resolves (its line never ran, or a "not made in time" pirate's) would otherwise hold the soak here.
						if (!g_soak.blocked) {
							g_soak.blocked = true;
							g_soak.blockedFrame = g_frame;
						}
						if (g_frame - g_soak.blockedFrame < kFightBlockedFrames) {
							return;
						}
						Out("SCENE skip %s reason=fight.spawn.timeout (pirate %u not issued: %u spawn tickets still open after %llu frames, %llu console lines "
						    "queued); the pirates so far are removed as the fight's fixtures, tgm stays on until that cleanup ends wall=%s",
							s.name.c_str(), g_soak.fightStep / 2 + 1, OpenSpawns(), static_cast<unsigned long long>(kFightBlockedFrames),
							static_cast<unsigned long long>(ConsolePending()), WallMs().c_str());
						g_soak.blocked = false;
						SoakDetect(false);  // as at a fight's end (already so: detection comes on only after the last pirate)
						CleanupBegin();
						g_state = State::FightCleanup;
						return;
					}
					g_soak.blocked = false;
					g_soak.ticketFrame = g_frame;
					++g_soak.fightStep;
					return;
				}
				std::uint32_t id = 0;
				std::string   why;
				const int     r = SpawnResult(g_soak.ticket, id, why);
				if (r == 0 && g_frame - g_soak.ticketFrame < kFightSpawnFrames) {
					return;
				}
				Out("SCENE %s: pirate %u %s", s.name.c_str(), g_soak.fightStep / 2 + 1, r > 0 ? ("spawned " + Hex8(id)).c_str() : (r < 0 ? why.c_str() : "not made in time"));
				++g_soak.fightStep;
				if (g_soak.fightStep == kFightPirates * 2) {
					SoakDetect(true);  // detection on: the pirates see the player (tgm on) and fight
				}
				return;
			}
			if (!g_soak.startFrame) {
				g_soak.start = Clock::now();
				g_soak.startFrame = g_frame;
				g_soak.minuteFrame = g_frame;
				Out("SOAK begin scenes=%zu cell=%08X wall=%s", g_soak.scenes.size(), CellIdOf(Player()), Wall().c_str());
			}
			// Review F7: run 4 read 15 here, not 20. The engine writes fCalendarTimeScaleGround (Starfield.esm: 15) or
			// fCalendarTimeScaleSpace (5) into TimeScale (0x17DF210, StTable.h); 20 is only the ESM's value of the global.
			if (float now = 0.0f; !ReadTimescale(now) || now != kTimeScaleEsm) {
				Out("SOAK warning: the timescale at %s's start is not the Starfield.esm default %g (GLOB 0000003A): %s; the engine writes "
				    "fCalendarTimeScaleGround on the ground and fCalendarTimeScaleSpace in space into it (0x17DF2BF)",
					s.name.c_str(), static_cast<double>(kTimeScaleEsm), TimescaleNow().c_str());
			}
			g_soak.sceneStart = Clock::now();
			g_soak.sceneFrame = g_frame;
			Out("SCENE begin %s cell=%08X fixtures=%u wall=%s", s.name.c_str(), CellIdOf(Player()), FixtureCount(), WallMs().c_str());
			g_state = State::Scene;
		}

		void SceneStep()
		{
			const Scene&        s = g_soak.scenes[g_soak.index];
			const std::uint64_t seconds = SecondsSince(g_soak.sceneStart);
			const bool          ending = seconds >= s.seconds;
			// The timescale probe counts from the soak's begin; a scene's end puts it back first.
			if (TimescaleStep(SecondsSince(g_soak.start), ending)) {
				return;
			}
			if (!ending) {
				return;
			}
			const std::uint64_t frames = g_frame - g_soak.sceneFrame;
			const std::uint64_t ms = static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - g_soak.sceneStart).count());
			Out("SCENE end %s seconds=%llu frames=%llu fps=%.1f cell=%08X wall=%s", s.name.c_str(), static_cast<unsigned long long>(seconds),
				static_cast<unsigned long long>(frames), Fps(frames, ms), CellIdOf(Player()), WallMs().c_str());
			++g_soak.scenesDone;
			if (s.fight) {
				SoakDetect(false);  // nobody detects anyone again while the pirates are removed
				CleanupBegin();
				g_state = State::FightCleanup;
				return;
			}
			StartScene(g_soak.index + 1);
		}

		// After a fight: its pirates removed as the run's fixtures are (CleanupStep); tgm stays on until then and, when
		// any is left, for the rest of the game (the soak ends there).
		void FightCleanupStep()
		{
			std::uint32_t left = 0;
			if (!CleanupStep(left)) {
				return;
			}
			Out("SCENE %s cleanup=%s wall=%s", g_soak.scenes[g_soak.index].name.c_str(), left ? ("left " + Num(left) + " actors").c_str() : "ok", WallMs().c_str());
			if (left) {
				g_soak.fightLeft = left;
				EndSoak("fight.cleanup.left");
				return;
			}
			StartScene(g_soak.index + 1);
		}

		void Start()
		{
			if (!PlayerInWorld()) {
				g_inWorld = 0;  // stays armed
				return;
			}
			g_state = State::Running;
			g_start = Clock::now();
			g_startFrame = g_frame;
			g_index = 0;
			g_worldSet = false;
			SpawnWatchStart();
			StripTapReset();  // review F6
			Out("RUN start build=%s tests=%zu home=%s away=%s probe=0 (DEV BUILD — never ship)", LOOTFIX_VERSION_TEXT, g_plan.size() + g_notBuilt.size(), g_ini.home.c_str(),
				g_ini.away.c_str());
			Out("this run spawns and kills actors next to the player and toggles tgm, tcai and tdetect: a test profile only, never a played save");
			Out("the run steps in the frame seat S10 (0x1888504) on the engine main thread %u, once per engine frame (0x58D5870); the dev-only SFSE task only counts",
				EngineMainThread());
			Out("console lines are queued and run later in the same pass (0x1886327, after this seat): every effect is read at a later frame");
			if (SoakAsked()) {
				for (const Scene& x : ParseScenes(false)) {
					Out("after the tests: soak scene %s cell=%s marker=%s seconds=%u%s", x.name.c_str(), x.cell.c_str(), x.marker.empty() ? "none" : x.marker.c_str(),
						x.seconds, x.fight ? " fight" : "");
				}
			}
			FactFrameSeat();
			Begin();
		}
	}

	void VerifySeats(const AddressLibrary& library, const ImageView& image)
	{
		SetImageBase(reinterpret_cast<std::uintptr_t>(image.base));  // before any seat is installed (PostDataLoad)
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
		Out("ini: bRun=%d iStartFrames=%u sHomeCell=%s sAwayCell=%s sTests=%s bProbeProcessFree=%d sSoakCell=%s sSoakMarker=%s iSoakSeconds=%u "
		    "iSoakTimescaleAt=%u iSoakTimescaleFor=%u fSoakTimescale=%g sSoakScenes=%s bWatchLoad=%d iRepeatLoad=%u",
			g_ini.run, g_ini.startFrames, g_ini.home.c_str(), g_ini.away.c_str(), tests.empty() ? "(all)" : tests.c_str(), g_ini.probe,
			g_ini.soakCell.c_str(), g_ini.soakMarker.c_str(), g_ini.soakSeconds, g_ini.timescaleAt, g_ini.timescaleFor, static_cast<double>(g_ini.timescale),
			g_ini.scenes.empty() ? "(empty: sSoakCell)" : g_ini.scenes.c_str(), g_ini.watchLoad ? 1 : 0,
			g_ini.repeatLoad);
		ParseScenes(true);
		if (!g_ini.watchLoad) {
			Out("ini: bWatchLoad=0: the frame seat does not watch for save loads this session (A/B: as 7f94b2e, nothing cleared on a load)");
		}
		if (g_ini.probe) {
			Out("ini: bProbeProcessFree=1 is ignored: the ST-D probe is not built yet");
		}
		if (g_ini.run) {
			Out("a run is asked for: bLogChecks is forced on (the run reads the check lines)");
		}
		return g_ini.run;
	}

	bool WatchLoadOn() { return g_ini.watchLoad; }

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
		g_haveEngineFrame = false;
		g_state = State::Armed;
		Out("armed: %zu tests; the run starts once the player has been in the world for %u frames in a row", g_plan.size(), g_ini.startFrames);
	}

	namespace
	{
		// Fix round "run 8: two job threads spin in the load". Run 8's peer recorder saw two engine job threads
		// (BSJobs 9, BSJobs-Background) at 100 % CPU from T16's second coc on, and STALL lines said the main loop sat in
		// its loading pass. With every STALL line the dev task names the busiest threads: CPU time per thread (Toolhelp
		// snapshot + GetThreadTimes) since the previous STALL sample (the first one: over kFirstWindowMs), then for the
		// kBusiest top ones three short looks 50 ms apart: SuspendThread, GetThreadContext (RIP, RSP), up to kStackHits
		// stack qwords that point into the text of Starfield.exe, this DLL or the SFSE DLL, ResumeThread.
		// While a thread is suspended nothing here allocates, locks, logs or calls into the loader (it may hold the
		// heap or loader lock): names, stack bounds and module ranges are read before, lines are written after, and
		// the looks go into fixed buffers on this stack. The current (main) thread is never suspended.
		constexpr std::size_t   kCpuThreads = 1024;
		constexpr std::size_t   kBusiest = 4;
		constexpr std::uint32_t kLooks = 3;
		constexpr DWORD         kLookGapMs = 50;
		constexpr DWORD         kFirstWindowMs = 250;
		constexpr std::size_t   kStackHits = 16;
		constexpr std::size_t   kStackWords = 2048;  // 16 KB of stack from RSP at most
		constexpr std::size_t   kTextRanges = 24;

		struct CpuTime
		{
			DWORD         tid;
			std::uint64_t cpu;  // kernel + user, 100 ns
		};
		CpuTime     g_cpuPrev[kCpuThreads];
		std::size_t g_cpuPrevCount = 0;
		bool        g_haveCpuPrev = false;
		Clock::time_point g_cpuPrevAt;
		CpuTime     g_cpuNow[kCpuThreads];
		std::uint64_t g_otherPrev = 0;  // g_task.other at the previous sample: task calls on other threads meanwhile

		std::uint64_t Ticks(const FILETIME& t) { return (static_cast<std::uint64_t>(t.dwHighDateTime) << 32) | t.dwLowDateTime; }

		std::size_t SampleCpu(CpuTime* out)
		{
			const DWORD  pid = GetCurrentProcessId();
			const HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
			if (snap == INVALID_HANDLE_VALUE) {
				return 0;
			}
			THREADENTRY32 e{};
			e.dwSize = sizeof(e);
			std::size_t n = 0;
			for (BOOL more = Thread32First(snap, &e); more && n < kCpuThreads; more = Thread32Next(snap, &e)) {
				if (e.dwSize >= offsetof(THREADENTRY32, th32OwnerProcessID) + sizeof(e.th32OwnerProcessID) && e.th32OwnerProcessID == pid) {
					if (const HANDLE t = OpenThread(THREAD_QUERY_LIMITED_INFORMATION, FALSE, e.th32ThreadID)) {
						FILETIME created{}, exited{}, kernel{}, user{};
						if (GetThreadTimes(t, &created, &exited, &kernel, &user)) {
							out[n++] = { e.th32ThreadID, Ticks(kernel) + Ticks(user) };
						}
						CloseHandle(t);
					}
				}
				e.dwSize = sizeof(e);
			}
			CloseHandle(snap);
			return n;
		}

		struct TextRange
		{
			std::uintptr_t lo, hi;
			std::uintptr_t base;
			const char*    name;
		};

		std::size_t AddText(HMODULE module, const char* name, TextRange* out, std::size_t n)
		{
			if (!module) {
				return n;
			}
			const auto* base = reinterpret_cast<const std::uint8_t*>(module);
			const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(base);
			const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS64*>(base + dos->e_lfanew);
			const IMAGE_SECTION_HEADER* section = IMAGE_FIRST_SECTION(nt);
			for (WORD i = 0; i < nt->FileHeader.NumberOfSections && n < kTextRanges; ++i, ++section) {
				if (section->Characteristics & IMAGE_SCN_MEM_EXECUTE) {
					const std::uintptr_t lo = reinterpret_cast<std::uintptr_t>(base) + section->VirtualAddress;
					out[n++] = { lo, lo + section->Misc.VirtualSize, reinterpret_cast<std::uintptr_t>(base), name };
				}
			}
			return n;
		}

		const TextRange* InText(std::uint64_t value, const TextRange* ranges, std::size_t n)
		{
			for (std::size_t i = 0; i < n; ++i) {
				if (value >= ranges[i].lo && value < ranges[i].hi) {
					return &ranges[i];
				}
			}
			return nullptr;
		}

		struct Look
		{
			bool          ok;
			std::uint64_t rip, rsp;
			std::uint32_t hits;
			std::uint64_t stack[kStackHits];
		};

		struct Busy
		{
			DWORD          tid;
			std::uint64_t  delta;  // 100 ns
			HANDLE         handle;
			std::uintptr_t stackLo, stackHi;  // NT_TIB StackLimit, StackBase (0 = not known: no stack read)
			char           name[64];
			Look           looks[kLooks];
		};

		// Thread suspended between SuspendThread and ResumeThread: no allocation, no lock, no log.
		void TakeLook(Busy& b, const TextRange* ranges, std::size_t nRanges, Look& look)
		{
			look.ok = false;
			look.rip = look.rsp = 0;
			look.hits = 0;
			if (SuspendThread(b.handle) == static_cast<DWORD>(-1)) {
				return;
			}
			CONTEXT context;
			std::memset(&context, 0, sizeof(context));
			context.ContextFlags = CONTEXT_CONTROL;
			if (GetThreadContext(b.handle, &context)) {
				look.ok = true;
				look.rip = context.Rip;
				look.rsp = context.Rsp;
				if (b.stackHi != 0 && look.rsp >= b.stackLo && look.rsp < b.stackHi && (look.rsp & 7) == 0) {
					const auto*       p = reinterpret_cast<const std::uint64_t*>(look.rsp);
					const std::size_t words = std::min<std::size_t>((b.stackHi - look.rsp) / 8, kStackWords);
					for (std::size_t i = 0; i < words && look.hits < kStackHits; ++i) {
						if (InText(p[i], ranges, nRanges)) {
							look.stack[look.hits++] = p[i];
						}
					}
				}
			}
			ResumeThread(b.handle);
		}

		// After every thread is resumed.
		void Where(std::uint64_t address, const TextRange* ranges, std::size_t nRanges, char* out, std::size_t size)
		{
			if (const TextRange* r = InText(address, ranges, nRanges)) {
				std::snprintf(out, size, "%s+%llX", r->name, static_cast<unsigned long long>(address - r->base));
				return;
			}
			HMODULE module = nullptr;
			if (GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
			                       reinterpret_cast<LPCWSTR>(static_cast<std::uintptr_t>(address)), &module) && module) {
				char        path[MAX_PATH];
				const DWORD n = GetModuleFileNameA(module, path, MAX_PATH);
				if (n != 0 && n < MAX_PATH) {
					const char* slash = std::strrchr(path, '\\');
					std::snprintf(out, size, "%s+%llX", slash ? slash + 1 : path,
						static_cast<unsigned long long>(address - reinterpret_cast<std::uintptr_t>(module)));
					return;
				}
			}
			std::snprintf(out, size, "%llX", static_cast<unsigned long long>(address));
		}

		struct ThreadBasicInformation  // THREAD_BASIC_INFORMATION (x64)
		{
			LONG      exitStatus;
			void*     teb;
			void*     process;
			void*     thread;
			ULONG_PTR affinity;
			LONG      priority;
			LONG      basePriority;
		};
		using QueryThreadFn = LONG(WINAPI*)(HANDLE, int, void*, ULONG, ULONG*);
		using ThreadNameFn = HRESULT(WINAPI*)(HANDLE, PWSTR*);

		void NameBusyThreads()
		{
			const DWORD self = GetCurrentThreadId();
			std::uint64_t windowMs = 0;
			if (!g_haveCpuPrev) {
				g_cpuPrevCount = SampleCpu(g_cpuPrev);
				g_cpuPrevAt = Clock::now();
				Sleep(kFirstWindowMs);
			}
			const std::size_t nNow = SampleCpu(g_cpuNow);
			const Clock::time_point at = Clock::now();
			windowMs = static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(at - g_cpuPrevAt).count());

			Busy        busy[kBusiest]{};
			std::size_t nBusy = 0;
			for (std::size_t i = 0; i < nNow; ++i) {
				const CpuTime& t = g_cpuNow[i];
				if (t.tid == self) {
					continue;
				}
				std::uint64_t before = 0;
				for (std::size_t j = 0; j < g_cpuPrevCount; ++j) {
					if (g_cpuPrev[j].tid == t.tid) {
						before = g_cpuPrev[j].cpu;
						break;
					}
				}
				const std::uint64_t delta = t.cpu >= before ? t.cpu - before : 0;
				std::size_t at2 = nBusy < kBusiest ? nBusy++ : kBusiest;  // where it goes, kBusiest = nowhere yet
				if (at2 == kBusiest) {
					if (delta <= busy[kBusiest - 1].delta) {
						continue;
					}
					at2 = kBusiest - 1;
				}
				while (at2 > 0 && busy[at2 - 1].delta < delta) {
					busy[at2] = busy[at2 - 1];
					--at2;
				}
				busy[at2] = Busy{};
				busy[at2].tid = t.tid;
				busy[at2].delta = delta;
			}
			std::copy(g_cpuNow, g_cpuNow + nNow, g_cpuPrev);
			g_cpuPrevCount = nNow;
			g_cpuPrevAt = at;
			g_haveCpuPrev = true;

			// Before any suspension: module text ranges, handles, names, stack bounds.
			TextRange   ranges[kTextRanges];
			std::size_t nRanges = AddText(GetModuleHandleW(nullptr), "Starfield.exe", ranges, 0);
			HMODULE     own = nullptr;
			GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
			                   reinterpret_cast<LPCWSTR>(&NameBusyThreads), &own);
			nRanges = AddText(own, "marthLootFix.dll", ranges, nRanges);
			nRanges = AddText(GetModuleHandleW(L"sfse_1_16_244.dll"), "sfse", ranges, nRanges);
			const HMODULE ntdll = GetModuleHandleW(L"ntdll.dll");
			const HMODULE kernelbase = GetModuleHandleW(L"kernelbase.dll");
			const HMODULE kernel32 = GetModuleHandleW(L"kernel32.dll");
			const auto    query = ntdll ? reinterpret_cast<QueryThreadFn>(reinterpret_cast<void*>(GetProcAddress(ntdll, "NtQueryInformationThread"))) : nullptr;
			auto threadName = kernelbase ? reinterpret_cast<ThreadNameFn>(reinterpret_cast<void*>(GetProcAddress(kernelbase, "GetThreadDescription"))) : nullptr;
			if (!threadName && kernel32) {
				threadName = reinterpret_cast<ThreadNameFn>(reinterpret_cast<void*>(GetProcAddress(kernel32, "GetThreadDescription")));
			}
			for (std::size_t i = 0; i < nBusy; ++i) {
				Busy& b = busy[i];
				std::snprintf(b.name, sizeof(b.name), "?");
				b.handle = OpenThread(THREAD_SUSPEND_RESUME | THREAD_GET_CONTEXT | THREAD_QUERY_INFORMATION, FALSE, b.tid);
				if (!b.handle) {
					continue;
				}
				PWSTR wide = nullptr;
				if (threadName && SUCCEEDED(threadName(b.handle, &wide)) && wide) {
					if (WideCharToMultiByte(CP_UTF8, 0, wide, -1, b.name, static_cast<int>(sizeof(b.name)), nullptr, nullptr) == 0 || b.name[0] == 0) {
						std::snprintf(b.name, sizeof(b.name), "?");
					}
					LocalFree(wide);
				}
				ThreadBasicInformation info{};
				if (query && query(b.handle, 0, &info, sizeof(info), nullptr) >= 0 && info.teb) {
					const auto* tib = static_cast<const NT_TIB*>(info.teb);
					b.stackHi = reinterpret_cast<std::uintptr_t>(tib->StackBase);
					b.stackLo = reinterpret_cast<std::uintptr_t>(tib->StackLimit);
				}
			}

			// The looks: one thread suspended at a time, nothing else done meanwhile.
			for (std::uint32_t k = 0; k < kLooks; ++k) {
				if (k != 0) {
					Sleep(kLookGapMs);
				}
				for (std::size_t i = 0; i < nBusy; ++i) {
					if (busy[i].handle) {
						TakeLook(busy[i], ranges, nRanges, busy[i].looks[k]);
					}
				}
			}

			const std::uint64_t other = g_task.other.load(std::memory_order_relaxed);
			Out("STALL threads: %zu in the process, the %zu busiest over %llu ms (main thread %lu not sampled); SFSE task calls on other threads "
			    "since the previous STALL sample (the first: since the start) %llu",
				nNow, nBusy, static_cast<unsigned long long>(windowMs), static_cast<unsigned long>(self), static_cast<unsigned long long>(other - g_otherPrev));
			g_otherPrev = other;
			for (std::size_t i = 0; i < nBusy; ++i) {
				Busy& b = busy[i];
				for (std::uint32_t k = 0; k < kLooks; ++k) {
					const Look& look = b.looks[k];
					char rip[96] = "-";
					char stack[kStackHits * 40 + 1] = "";
					if (look.ok) {
						Where(look.rip, ranges, nRanges, rip, sizeof(rip));
						std::size_t used = 0;
						for (std::uint32_t h = 0; h < look.hits && used < sizeof(stack) - 1; ++h) {
							char one[96];
							Where(look.stack[h], ranges, nRanges, one, sizeof(one));
							const int w = std::snprintf(stack + used, sizeof(stack) - used, "%s%s", h ? " " : "", one);
							used += w > 0 ? static_cast<std::size_t>(w) : 0;
						}
					}
					Out("STALL thread %lu name=\"%s\" cpu+%llu ms look=%u/%u rip=%s rsp=%llX stack=%s%s", static_cast<unsigned long>(b.tid), b.name,
						static_cast<unsigned long long>(b.delta / 10000), k + 1, kLooks, rip, static_cast<unsigned long long>(look.rsp),
						look.ok ? (look.hits ? stack : "(none)") : "(no context)", b.handle ? "" : " (not opened)");
				}
				if (b.handle) {
					CloseHandle(b.handle);
				}
			}
		}
	}

	namespace
	{
		// Fix round "run 9: the two loops". Run 9's samples: BSJobs 3 in the planet content wait 0x18B1B40 (called from the
		// planet update 0x17DF210 under its planet state write lock, StTable.h kPcm_Queued), BSJobs-Background 6 in a service
		// poll loop (0x28D8060). The request that the wait waits for takes that lock to read first: a thread doing so on
		// another thread sleeps, so it is not among the busiest. So, with every STALL line: the counts and the lock, and
		// one look at every other thread, naming those with the RIP or a stack hit in one of these functions.
		struct Spot
		{
			std::uint32_t lo, hi;  // RVA in Starfield.exe
			const char*   what;
		};
		constexpr Spot kSpots[] = {
			{ 0x18BBF00, 0x18BBF95, "PCM request (planet read lock 0x18BBF2A, then +0x348 - 1)" },
			{ 0x18BC060, 0x18BC095, "PCM request command" },
			{ 0x18B1B40, 0x18B1C56, "PCM wait" },
			{ 0x18AEFD0, 0x18AF108, "PCM queue a request" },
			{ 0x18AF110, 0x18AF842, "PCM make a request" },
			{ 0x17DF210, 0x17DFDE5, "planet update (planet write lock 0x17DF282-0x17DF6CD)" },
			{ 0x22CC350, 0x22CC3CE, "read lock" },
			{ 0x22CC3D0, 0x22CC4A0, "write lock" },
		};
		constexpr std::size_t kSpotLines = 16;

		const Spot* SpotOf(std::uint64_t address, std::uintptr_t exeBase)
		{
			if (address < exeBase) {
				return nullptr;
			}
			const std::uint64_t rva = address - exeBase;
			for (const Spot& s : kSpots) {
				if (rva >= s.lo && rva < s.hi) {
					return &s;
				}
			}
			return nullptr;
		}

		void NameLockedThreads()
		{
			const PlanetLocks p = ReadPlanetLocks();
			Out("STALL engine: planet content requests queued %u, waiting on a load %u (%s; the planet update's wait 0x18B1B40 needs both 0); "
			    "planet state lock word %08X, writer thread %u (%s)",
				p.queued, p.waitingLoad, p.havePcm ? "0x61E1D80 +0x348, +0x34C" : "no manager", p.lockWord, p.lockOwner,
				p.havePlanet ? ((p.lockWord & 0xFFC00000u) ? "write held" : "no writer") : "no planet state");

			const DWORD          self = GetCurrentThreadId();
			const std::uintptr_t exeBase = reinterpret_cast<std::uintptr_t>(GetModuleHandleW(nullptr));
			TextRange            ranges[kTextRanges];
			std::size_t          nRanges = AddText(GetModuleHandleW(nullptr), "Starfield.exe", ranges, 0);
			HMODULE              own = nullptr;
			GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
			                   reinterpret_cast<LPCWSTR>(&NameLockedThreads), &own);
			nRanges = AddText(own, "marthLootFix.dll", ranges, nRanges);
			nRanges = AddText(GetModuleHandleW(L"sfse_1_16_244.dll"), "sfse", ranges, nRanges);
			const HMODULE ntdll = GetModuleHandleW(L"ntdll.dll");
			const HMODULE kernelbase = GetModuleHandleW(L"kernelbase.dll");
			const HMODULE kernel32 = GetModuleHandleW(L"kernel32.dll");
			const auto    query = ntdll ? reinterpret_cast<QueryThreadFn>(reinterpret_cast<void*>(GetProcAddress(ntdll, "NtQueryInformationThread"))) : nullptr;
			auto threadName = kernelbase ? reinterpret_cast<ThreadNameFn>(reinterpret_cast<void*>(GetProcAddress(kernelbase, "GetThreadDescription"))) : nullptr;
			if (!threadName && kernel32) {
				threadName = reinterpret_cast<ThreadNameFn>(reinterpret_cast<void*>(GetProcAddress(kernel32, "GetThreadDescription")));
			}

			const std::size_t n = SampleCpu(g_cpuNow);  // thread ids only (g_cpuNow is scratch: NameBusyThreads copied it out)
			std::size_t       looked = 0, named = 0;
			for (std::size_t i = 0; i < n; ++i) {
				if (g_cpuNow[i].tid == self) {
					continue;
				}
				Busy b{};
				b.tid = g_cpuNow[i].tid;
				std::snprintf(b.name, sizeof(b.name), "?");
				b.handle = OpenThread(THREAD_SUSPEND_RESUME | THREAD_GET_CONTEXT | THREAD_QUERY_INFORMATION, FALSE, b.tid);
				if (!b.handle) {
					continue;
				}
				ThreadBasicInformation info{};
				if (query && query(b.handle, 0, &info, sizeof(info), nullptr) >= 0 && info.teb) {
					const auto* tib = static_cast<const NT_TIB*>(info.teb);
					b.stackHi = reinterpret_cast<std::uintptr_t>(tib->StackBase);
					b.stackLo = reinterpret_cast<std::uintptr_t>(tib->StackLimit);
				}
				TakeLook(b, ranges, nRanges, b.looks[0]);  // suspended only inside, nothing else meanwhile
				++looked;
				const Look& look = b.looks[0];
				const Spot* first = look.ok ? SpotOf(look.rip, exeBase) : nullptr;
				for (std::uint32_t h = 0; look.ok && !first && h < look.hits; ++h) {
					first = SpotOf(look.stack[h], exeBase);
				}
				if (first && named < kSpotLines) {
					++named;
					PWSTR wide = nullptr;
					if (threadName && SUCCEEDED(threadName(b.handle, &wide)) && wide) {
						if (WideCharToMultiByte(CP_UTF8, 0, wide, -1, b.name, static_cast<int>(sizeof(b.name)), nullptr, nullptr) == 0 || b.name[0] == 0) {
							std::snprintf(b.name, sizeof(b.name), "?");
						}
						LocalFree(wide);
					}
					char rip[96];
					char stack[kStackHits * 40 + 1] = "";
					Where(look.rip, ranges, nRanges, rip, sizeof(rip));
					std::size_t used = 0;
					for (std::uint32_t h = 0; h < look.hits && used < sizeof(stack) - 1; ++h) {
						char one[96];
						Where(look.stack[h], ranges, nRanges, one, sizeof(one));
						const int w = std::snprintf(stack + used, sizeof(stack) - used, "%s%s", h ? " " : "", one);
						used += w > 0 ? static_cast<std::size_t>(w) : 0;
					}
					Out("STALL lock thread %lu name=\"%s\"%s in: %s; rip=%s rsp=%llX stack=%s", static_cast<unsigned long>(b.tid), b.name,
						b.tid == p.lockOwner && p.lockOwner != 0 ? " (the planet lock's writer)" : "", first->what, rip,
						static_cast<unsigned long long>(look.rsp), look.hits ? stack : "(none)");
				}
				CloseHandle(b.handle);
			}
			Out("STALL lock: looked at %zu threads, %zu in the planet / PCM / lock functions (at most %zu lines)", looked, named, kSpotLines);
		}
	}

	void OnTaskCall()
	{
		g_task.calls.fetch_add(1, std::memory_order_relaxed);
		const std::uint32_t* const mainId = engine::g.mainThreadId;
		const std::uint32_t* const counter = engine::g.frameCounter;
		if (!mainId || !counter) {
			return;
		}
		const std::uint32_t main = *mainId;
		const std::uint32_t thread = GetCurrentThreadId();
		if (main == 0 || thread != main) {
			g_task.other.fetch_add(1, std::memory_order_relaxed);
			NoteOtherThread(thread);
			return;
		}
		g_task.main.fetch_add(1, std::memory_order_relaxed);
		const std::uint32_t frame = *counter;
		if (!g_task.haveFrame.load(std::memory_order_relaxed) || g_task.lastFrame.load(std::memory_order_relaxed) != frame) {
			g_task.haveFrame.store(true, std::memory_order_relaxed);
			g_task.lastFrame.store(frame, std::memory_order_relaxed);
			(g_inSeat.load(std::memory_order_relaxed) ? g_task.atSeat : g_task.away).fetch_add(1, std::memory_order_relaxed);
		}
		// Fix round "run 7: hang after coc": the engine's main thread, and no Tick for kStallSeconds, so Tick is not on
		// the stack (it would have stamped g_lastTick) and the log is this thread's alone (log::Line is single-threaded:
		// every other line after load comes from this thread too).
		if (g_state == State::Off || g_state == State::Done || g_state == State::Armed || !g_haveTick) {
			return;
		}
		const Clock::time_point now = Clock::now();
		if (now - g_lastTick < std::chrono::seconds(kStallSeconds) || (g_haveStall && now - g_lastStall < std::chrono::seconds(kStallSeconds))) {
			return;
		}
		g_haveStall = true;
		g_lastStall = now;
		++g_stalls;
		std::uint32_t requests = 0;
		std::uint64_t opStart = 0;
		const void* const manager = engine::g.saveLoadManager ? *engine::g.saveLoadManager : nullptr;
		if (manager) {
			requests = *reinterpret_cast<const volatile std::uint32_t*>(static_cast<const std::uint8_t*>(manager) + kSaveLoad_Requests);
			opStart = *reinterpret_cast<const volatile std::uint64_t*>(static_cast<const std::uint8_t*>(manager) + kSaveLoad_OpStart);
		}
		const std::uint64_t gateCalls = g_gate ? g_gate->Calls() - g_tickGateCalls : 0;
		const std::uint64_t gateSame = g_gate ? g_gate->SameFrames() - g_tickGateSame : 0;
		const bool          running = g_state == State::Running && g_index < g_plan.size();
		Out("STALL no runner step for %llu s (state=%s test=%s phase=%u); engine frame %u, last step at %u; since then: "
		    "seat calls %llu (same frame %llu), main-thread task calls %llu, new frames at the seat %llu, elsewhere %llu; "
		    "save/load requests %04X start %llu",
			static_cast<unsigned long long>(std::chrono::duration_cast<std::chrono::seconds>(now - g_lastTick).count()), StateName(g_state),
			running ? g_ctx.id : "-", running ? g_ctx.phase : 0u, frame, g_lastEngineFrame, static_cast<unsigned long long>(gateCalls),
			static_cast<unsigned long long>(gateSame), static_cast<unsigned long long>(g_task.main.load(std::memory_order_relaxed) - g_tickTaskMain),
			static_cast<unsigned long long>(g_task.atSeat.load(std::memory_order_relaxed) - g_tickTaskAtSeat),
			static_cast<unsigned long long>(g_task.away.load(std::memory_order_relaxed) - g_tickTaskAway), requests,
			static_cast<unsigned long long>(opStart));
		NameBusyThreads();  // fix round "run 8: two job threads spin in the load"
		NameLockedThreads();  // fix round "run 9: the two loops"
	}

	void InSeatOriginal(bool inside) { g_inSeat.store(inside, std::memory_order_relaxed); }

	void OnGameMessage(std::uint32_t type)
	{
		switch (type) {
		case SFSEMessagingInterface::kMessage_PostSaveGame: g_saves.fetch_add(1, std::memory_order_relaxed); break;
		case SFSEMessagingInterface::kMessage_PreLoadGame: g_preLoads.fetch_add(1, std::memory_order_relaxed); break;
		case SFSEMessagingInterface::kMessage_PostLoadGame: g_loads.fetch_add(1, std::memory_order_relaxed); break;
		default: break;
		}
	}

	GameMessages Messages()
	{
		GameMessages m;
		m.saves = g_saves.load(std::memory_order_relaxed);
		m.preLoads = g_preLoads.load(std::memory_order_relaxed);
		m.loads = g_loads.load(std::memory_order_relaxed);
		return m;
	}

	const std::string& HomeCell() { return g_ini.home; }
	const std::string& AwayCell() { return g_ini.away; }
	std::uint64_t      TickGapMs() { return g_gapMs; }
	bool               RunSaveMade() { return g_saveMade; }
	void               NoteRunSave() { g_saveMade = true; }

	void DeleteRunSave(const char* when)
	{
		// Where the game wrote it (run 6: MO2 sends Documents\My Games\Starfield\__MO_Saves\ to the profile's saves),
		// then the default folder. Only the three names below are ever deleted.
		std::vector<std::wstring> folders;
		const std::string         game = SaveFolder();
		if (!game.empty()) {
			const int length = MultiByteToWideChar(CP_UTF8, 0, game.c_str(), -1, nullptr, 0);
			if (length > 1) {
				std::wstring folder(static_cast<std::size_t>(length - 1), L'\0');
				MultiByteToWideChar(CP_UTF8, 0, game.c_str(), -1, folder.data(), length);
				if (folder.back() != L'\\' && folder.back() != L'/') {
					folder += L'\\';
				}
				folders.push_back(folder);
			}
		}
		PWSTR documents = nullptr;
		if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_Documents, KF_FLAG_DEFAULT, nullptr, &documents))) {
			const std::wstring folder = std::wstring(documents) + L"\\My Games\\Starfield\\Saves\\";
			if (std::none_of(folders.begin(), folders.end(), [&](const std::wstring& f) { return _wcsicmp(f.c_str(), folder.c_str()) == 0; })) {
				folders.push_back(folder);
			}
		}
		CoTaskMemFree(documents);
		const std::wstring base(kRunSave, kRunSave + sizeof(kRunSave) - 1);
		std::uint32_t      deleted = 0;
		std::wstring       looked;
		for (const std::wstring& folder : folders) {
			looked += (looked.empty() ? L"" : L" and ") + folder;
			for (const wchar_t* ext : { L".sfs", L".sfs.bak", L".sfse" }) {
				const std::wstring path = folder + base + ext;
				if (DeleteFileW(path.c_str())) {
					++deleted;
					Out("save %s (%s): deleted %ls", kRunSave, when, path.c_str());
				} else if (const DWORD error = GetLastError(); error != ERROR_FILE_NOT_FOUND && error != ERROR_PATH_NOT_FOUND) {
					Out("WARN save %s (%s): %ls not deleted (error %lu): the rig must delete it", kRunSave, when, path.c_str(), static_cast<unsigned long>(error));
				}
			}
		}
		if (deleted != 0) {
			g_saveDeleted = true;
		} else if (g_saveDeleted) {
			Out("save %s (%s): nothing left of it", kRunSave, when);
		} else {
			Out("WARN save %s (%s): no %s.sfs, .sfs.bak or .sfse under %ls: the rig must delete them from the profile's saves", kRunSave, when,
				kRunSave, looked.empty() ? L"(no folder resolved)" : looked.c_str());
		}
	}

	void Tick(const FrameGate& gate)
	{
		g_gate = &gate;
		if (g_state == State::Off || g_state == State::Done) {
			return;
		}
		// The seat's gate already passed (main thread, a new engine frame). Kept as a second, fail-closed check.
		if (!OnMainThread()) {
			return;
		}
		const std::uint32_t engineFrame = EngineFrame();
		if (g_haveEngineFrame && engineFrame == g_lastEngineFrame) {
			return;
		}
		g_haveEngineFrame = true;
		g_lastEngineFrame = engineFrame;
		++g_frame;
		{
			const Clock::time_point now = Clock::now();
			g_gapMs = g_haveTick ? static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(now - g_lastTick).count()) : 0;
			g_lastTick = now;
			g_haveTick = true;
			if (g_stalls != 0) {
				Out("STALL over: the runner steps again after %llu ms (%u STALL lines)", static_cast<unsigned long long>(g_gapMs), g_stalls);
				g_stalls = 0;
			}
			g_tickGateCalls = gate.Calls();
			g_tickGateSame = gate.SameFrames();
			g_tickTaskMain = g_task.main.load(std::memory_order_relaxed);
			g_tickTaskAtSeat = g_task.atSeat.load(std::memory_order_relaxed);
			g_tickTaskAway = g_task.away.load(std::memory_order_relaxed);
			// The heartbeat: a run that steps but waits says so every kBeatSeconds.
			if (g_state == State::Armed || g_lastBeat == Clock::time_point{}) {
				g_lastBeat = now;  // from the start of the run on; Armed may wait for the player as long as it takes
			} else if (now - g_lastBeat >= std::chrono::seconds(kBeatSeconds)) {
				g_lastBeat = now;
				if (g_state == State::Running && g_index < g_plan.size()) {
					Out("WAIT %s phase=%u for %llu frames, %llu s in the test, %llu s in the run", g_ctx.id, g_ctx.phase,
						static_cast<unsigned long long>(g_frame - g_ctx.phaseFrame), static_cast<unsigned long long>(SecondsSince(g_testSince)),
						static_cast<unsigned long long>(Seconds()));
				} else {
					Out("WAIT state=%s, %llu s in the run", StateName(g_state), static_cast<unsigned long long>(Seconds()));
				}
			}
		}
		switch (g_state) {
		case State::Armed:
			g_inWorld = PlayerInWorld() ? g_inWorld + 1 : 0;
			if (g_inWorld >= g_ini.startFrames) {
				Start();
			}
			return;
		case State::Cleaning:
			{
				std::uint32_t left = 0;
				if (CleanupStep(left)) {
					Report(left);
				}
				return;
			}
		case State::Travel:
			Sweep();
			MinuteStep();
			TravelStep();
			return;
		case State::Settle:
			Sweep();
			MinuteStep();
			SettleStep();
			return;
		case State::Scene:
			Sweep();
			MinuteStep();
			SceneStep();
			return;
		case State::FightCleanup:
			MinuteStep();
			FightCleanupStep();  // Sweep runs inside CleanupStep
			return;
		default:
			break;
		}
		// Running. Late spawns first: a placeatme that ran in the last pass registers its actor before any step.
		Sweep();
		const std::uint64_t watchdog = kWatchdogSeconds + kRoundSeconds * g_ini.repeatLoad;
		if (Seconds() >= watchdog) {
			const TestDef& t = *g_plan[g_index];
			const char*    id = g_ids[g_index].c_str();
			Out("WAIT timeout %s phase=%u: the run's watchdog (%llu s)", id, g_ctx.phase, static_cast<unsigned long long>(watchdog));
			AddRow(id, t.name, Result::Invalid, "watchdog: " + Num(watchdog / 60) + " minutes");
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
		if (g_index >= g_listed && (g_index - g_listed) % 2 == 1) {
			Out("REPEAT round %zu/%u end wall=%s", (g_index - g_listed) / 2 + 1, g_ini.repeatLoad, WallMs().c_str());
		}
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
