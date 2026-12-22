// marth Loot Fix: worn gear on dead humans is lootable and the body is drawn whole (Docs/PLAN-V1.md).
//
// SFSEPlugin_Load reads the INI, checks every seat, called function, global and engine range against the game, and
// prepares the patches; it writes nothing. At PostDataLoad (all SFSE plugins and all game data are loaded) it resolves
// the game data, looks for mods that do the same job, checks the code once more and then installs all seven seats,
// or none.
//
// The per-frame jobs (log drain, strip and clothes, mask repair) run in the frame seat S10 (FrameSeat
// below, Docs/PLAN-THREADING.md): on the engine's main thread, once per engine frame, at the top of the main-loop pass.
// The release registers no SFSE task.
#include "AddressLibrary.h"
#include "Clothes.h"
#include "Eligible.h"
#include "Engine.h"
#include "Events.h"
#include "FrameGate.h"
#include "Game.h"
#include "LoadEpoch.h"
#include "LoadWatch.h"
#include "Log.h"
#include "Loot.h"
#include "MaskFix.h"
#include "Patch.h"
#include "Seats.h"
#include "Settings.h"
#include "Version.h"
#ifdef LOOTFIX_DEV_SELFTEST
#include "SelfTest.h"
#endif

#include <Windows.h>
#include <ShlObj.h>

#include "PluginAPI.h"

#include <atomic>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

namespace
{
	using namespace swl;

	constexpr std::uint32_t kActorTypeHuman = 0x0025E194;  // KYWD in Starfield.esm
	constexpr std::uint32_t kHumanRace = 0x0000347D;       // RACE in Starfield.esm

	struct PlannedWrite
	{
		std::uint8_t* at = nullptr;
		std::uint8_t  original[patch::kPatchSize]{};
		std::uint8_t  replacement[patch::kPatchSize]{};
	};

	// Per seat in the branch pool: an absolute jump to our function, then (entry seats) the gateway that runs the
	// displaced bytes and jumps back.
	constexpr std::size_t kNearJump = 16;
	constexpr std::size_t kNearGateway = 32;
	constexpr std::size_t kNearSize = kNearJump + kNearGateway;
	static_assert(patch::kAbsoluteJumpSize <= kNearJump && patch::kGatewaySize <= kNearGateway);

	struct State
	{
		ImageView                image;
		AddressLibrary           library;
		std::uint8_t*            libraryData = nullptr;
		PlannedWrite             writes[kHookCount];
		bool                     planned = false;  // Load succeeded; PostDataLoad installs
		bool                     installed = false;
#ifdef LOOTFIX_DEV_SELFTEST
		const SFSETaskInterface* tasks = nullptr;  // dev build only: the counting task of FACT frameseat
#endif
	};

	State g_state;

	std::uintptr_t Base() { return reinterpret_cast<std::uintptr_t>(g_state.image.base); }

	void Loud(const char* reason)
	{
		log::Line("**** marth Loot Fix is OFF: %s. Nothing was patched; the game runs as if this plugin were not installed.", reason);
	}

	bool RefuseAtLoad(const char* reason)
	{
		Loud(reason);
		if (g_state.libraryData) {
			VirtualFree(g_state.libraryData, 0, MEM_RELEASE);
			g_state.libraryData = nullptr;
		}
		log::Close();  // SFSE may unload a plugin that returns false
		return false;
	}

	ImageView GameImage()
	{
		const auto* base = reinterpret_cast<const std::uint8_t*>(GetModuleHandleW(nullptr));
		const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(base);
		const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS64*>(base + dos->e_lfanew);
		return { base, nt->OptionalHeader.SizeOfImage };
	}

	std::wstring GameFolder()
	{
		wchar_t     exe[MAX_PATH * 4];
		const DWORD length = GetModuleFileNameW(nullptr, exe, static_cast<DWORD>(std::size(exe)));
		if (length == 0 || length == std::size(exe)) {
			return {};
		}
		std::wstring path(exe, length);
		path.resize(path.find_last_of(L"\\/") + 1);
		return path;
	}

	// Whole file, or false when it cannot be read. Files of over 64 MB are refused.
	bool ReadWholeFile(const std::wstring& path, std::vector<std::uint8_t>& out)
	{
		const HANDLE file = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
		if (file == INVALID_HANDLE_VALUE) {
			return false;
		}
		LARGE_INTEGER size{};
		bool          ok = GetFileSizeEx(file, &size) && size.QuadPart >= 0 && size.QuadPart < 64 * 1024 * 1024;
		if (ok) {
			out.resize(static_cast<std::size_t>(size.QuadPart));
			DWORD done = 0;
			ok = out.empty() || (ReadFile(file, out.data(), static_cast<DWORD>(out.size()), &done, nullptr) && done == out.size());
		}
		CloseHandle(file);
		return ok;
	}

	std::uint8_t* ReadAddressLibrary(std::size_t& size)
	{
		const std::wstring path = GameFolder() + L"Data\\SFSE\\Plugins\\" + kAddressLibraryFile;
		log::Line("address library: %ls", path.c_str());
		std::vector<std::uint8_t> bytes;
		if (!ReadWholeFile(path, bytes) || bytes.empty()) {
			return nullptr;
		}
		auto* data = static_cast<std::uint8_t*>(VirtualAlloc(nullptr, bytes.size(), MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE));
		if (data) {
			std::memcpy(data, bytes.data(), bytes.size());
			size = bytes.size();
		}
		return data;
	}

	void ReadSettings()
	{
		g_settings = DefaultSettings();
		const std::wstring        path = GameFolder() + L"Data\\SFSE\\Plugins\\marthLootFix.ini";
		std::vector<std::uint8_t> bytes;
		if (!ReadWholeFile(path, bytes)) {
			log::Line("settings: %ls not found, using the defaults", path.c_str());
			return;
		}
		std::vector<std::string> problems;
		ParseIni(std::string_view(reinterpret_cast<const char*>(bytes.data()), bytes.size()), g_settings, problems);
		log::Line("settings: read %ls", path.c_str());
		for (const std::string& problem : problems) {
			log::Line("settings: %s", problem.c_str());
		}
	}

	std::string Join(const std::vector<std::string>& names)
	{
		std::string out;
		for (const std::string& n : names) {
			out += (out.empty() ? "" : ",") + n;
		}
		return out.empty() ? "(none)" : out;
	}

	void LogSettings()
	{
		const Settings& s = g_settings;
		log::Line("settings: bEnabled=%d bTakeAllTakesWornGear=%d bGiveClothes=%d bLogChecks=%d", s.enabled, s.takeAllTakesWornGear, s.giveClothes,
			s.logChecks);
		for (std::uint32_t p = 0; p < kPoolCount; ++p) {
			std::string ids;
			for (const std::uint32_t id : s.pools[p]) {
				char text[16];
				std::snprintf(text, sizeof(text), "%s%08X", ids.empty() ? "" : ",", id);
				ids += text;
			}
			log::Line("settings: %s=%s", kPoolKeys[p], ids.empty() ? "(empty)" : ids.c_str());
		}
		log::Line("settings: sRivalDlls=%s sRivalPlugins=%s", Join(s.rivalDlls).c_str(), Join(s.rivalPlugins).c_str());
	}

	// Seats, called functions and globals; then the engine ranges. One line each, even after the first failure.
	// `again`: the check after data load, of the seven patch sites and the ranges only, with only failures logged.
	// (The called functions are not patched by this plugin; they were checked at load.)
	bool VerifyAll(bool again)
	{
		const bool    quiet = again;
		std::uint32_t bad = 0;
		std::uint32_t seats = 0;
		char          line[400];
		for (const Seat& seat : kSeats) {
			if (again && &seat - kSeats >= kHookCount) {
				break;
			}
			++seats;
			const bool ok = VerifySeat(seat, g_state.library, g_state.image, line, sizeof(line));
			bad += ok ? 0 : 1;
			if (!ok || !quiet) {
				log::Line("seat %s", line);
			}
		}
		for (const Range& range : kRanges) {
			const bool ok = VerifyRange(range, g_state.library, g_state.image, line, sizeof(line));
			bad += ok ? 0 : 1;
			if (!ok || !quiet) {
				log::Line("%s", line);
			}
		}
		log::Line("checks: %u seats and %u ranges, %u refused", seats, static_cast<std::uint32_t>(kRangeCount), bad);
		return bad == 0;
	}

	// ---------------------------------------------------------------- S10, the frame seat (Docs/PLAN-THREADING.md 2)
	//
	// The hook of the first call of the main-loop pass 0x1888410, at 0x1888504: the run of the command queue Main +
	// 0x200, 0x28D7FD0 (rcx = the queue, a bool back that the pass does not read). It calls that original first, so
	// SFSE's task hook (a detour of 0x28D7FD0's entry) and every other plugin's SFSE task still run, inside that call,
	// and it returns the original's value. Then, outside SFSE's task mutex and before the pass posts either of its job
	// phases, the gate decides, and on Run the jobs run.
	//
	// Boundary: this is the only hook that logs or allocates, and only because it runs the jobs on the engine's main
	// thread at a point where nothing is held and no job phase of the pass runs (plan 2.2). Its body is the gate
	// (GetCurrentThreadId and two loads) and, on Run only, the jobs. The other hooks (S1, S1b, S5, S6, S7, S9) never log
	// or allocate: what they have for the jobs goes into fixed rings that are emptied here. They take no engine lock
	// themselves, except S9 (Loot.cpp): by design it takes the actor's recursive inventory write lock to find the leaving
	// piece and, with the lock released, calls Unequip on the caller's thread (PLAN-V1.md 3.4 and section 8). After load,
	// every log line comes from here, or from OnPreLoadGame when that runs on the engine's main thread outside the jobs
	// (log::Line is single-threaded).
	using RunQueueFn = bool (*)(void* queue);
	RunQueueFn        g_runQueue = nullptr;  // the call site's callee 0x28D7FD0, filled by Plan
	FrameGate         g_gate;                // main loop thread only
	bool              g_firstRunLogged = false;
	std::atomic<bool> g_notMainLogged{ false };
	bool              g_jobsStopped = false;  // a job threw: no more jobs this session
	bool              g_inJobs = false;       // main thread only: RunJobs is on the stack

	// Fix round "pending state cleared on load" (LoadEpoch.h): set by OnPreLoadGame when the lists could not be emptied
	// there; the next frame seat empties them before any job step. The message's thread and the engine main thread id
	// read then, for the line.
	std::atomic<bool>          g_clearAtSeat{ false };
	std::atomic<std::uint32_t> g_clearThread{ 0 };
	std::atomic<std::uint32_t> g_clearMain{ 0 };

	// Main thread, no job running: every clothes job and raw mask note goes. Repair requests stay (fix round "runs
	// 12-14: the load watch triggers the hang", MaskFix.h PendingRepairs): the line gives how many are kept.
	void ClearPending(const char* where)
	{
		std::size_t jobs = 0, notes = 0;
		clothes::ClearOnLoad(jobs, notes);
		log::Line("load: cleared %zu clothes jobs, %zu notes; kept %zu repair requests%s", jobs, notes, mask::PendingRepairs(), where);
	}

	// Fix round "run 6: load detection" (LoadWatch.h): SFSE 0.2.21 never sends PreLoadGame, so the seat watches the
	// engine's save/load manager. Main thread, first thing of every run, before any job.
	LoadWatch     g_loadWatch;
	std::uint64_t g_lastRunMs = 0;

	void WatchForLoad()
	{
		const std::uint64_t now = GetTickCount64();
		const std::uint64_t gap = g_lastRunMs != 0 ? now - g_lastRunMs : 0;
		g_lastRunMs = now;
		const auto* const manager = static_cast<const std::uint8_t*>(*engine::g.saveLoadManager);
		if (!manager) {
			return;  // not made yet (it is made at startup, 0x1839C60)
		}
		const std::uint32_t requests = *reinterpret_cast<const volatile std::uint32_t*>(manager + kSaveLoad_Requests);
		const std::uint64_t stamp = *reinterpret_cast<const volatile std::uint64_t*>(manager + kSaveLoad_OpStart);
		char           where[160];
		const LoadSeen seen = WatchLoad(g_loadWatch, requests, stamp, gap);
		switch (seen) {
		case LoadSeen::None:
			return;
		case LoadSeen::Requested:
			// Fix round "runs 12-14" (LoadWatch.h): armed only; the jobs go on in the old world until the load has run.
			log::Line("load: a load was requested (requests %04X): nothing cleared until it has run", requests);
			return;
		case LoadSeen::Loaded:
			std::snprintf(where, sizeof(where), " (after the load)");
			break;
		case LoadSeen::GapLoad:
			std::snprintf(where, sizeof(where), " (a save or load started with no request seen and the main loop stopped %llu ms: taken as a load)",
				static_cast<unsigned long long>(gap));
			break;
		case LoadSeen::NotALoad:
			if (g_settings.logChecks) {
				log::Line("load watch: a save started (no load request seen, main loop stopped %llu ms): nothing cleared", static_cast<unsigned long long>(gap));
			}
			return;
		}
		if (!ClearsPending(seen)) {
			return;
		}
		g_loadEpoch.Next();
		ClearPending(where);
	}

	void RunJobs()
	{
#ifdef LOOTFIX_DEV_SELFTEST
		if (selftest::WatchLoadOn())  // fix round "run 9": the run 10 A/B (bWatchLoad=0 in the self-test ini)
#endif
		WatchForLoad();
		if (g_clearAtSeat.exchange(false, std::memory_order_acq_rel)) {
			char where[120];
			std::snprintf(where, sizeof(where), " (at the frame seat: PreLoadGame came on thread %u, main thread %u, %s)",
				g_clearThread.load(std::memory_order_relaxed), g_clearMain.load(std::memory_order_relaxed),
				g_clearThread.load(std::memory_order_relaxed) == g_clearMain.load(std::memory_order_relaxed) ? "inside a job" : "another thread");
			ClearPending(where);
		}
		events::Drain();
		clothes::RunClothesJob();  // first: a new body is stripped before the repair job stores a mask for it
		mask::RunRepairJob();
#ifdef LOOTFIX_DEV_SELFTEST
		selftest::Tick(g_gate);
#endif
	}

	bool FrameSeat(void* queue) noexcept
	{
#ifdef LOOTFIX_DEV_SELFTEST
		selftest::InSeatOriginal(true);  // FACT frameseat gate.atseat: the dev task sees this call as S10's own
#endif
		const bool result = g_runQueue(queue);
#ifdef LOOTFIX_DEV_SELFTEST
		selftest::InSeatOriginal(false);
#endif
		const std::uint32_t thread = GetCurrentThreadId();
		const std::uint32_t mainId = *engine::g.mainThreadId;
		const std::uint32_t frame = *engine::g.frameCounter;
		switch (g_gate.Step(mainId, thread, frame)) {
		case FrameGate::Result::NotMain:
			// Cannot happen by reading (plan 1.2, 1.3): the pass runs only on the main loop's thread. Fail closed.
			if (!g_notMainLogged.exchange(true)) {
				log::Line("!!!! frame seat: called on thread %u, the engine main thread is %u: the jobs do not run", thread, mainId);
			}
			return result;
		case FrameGate::Result::SameFrame:
			return result;  // a pass abandoned before its increment: this frame already ran
		case FrameGate::Result::Run:
			break;
		}
		if (!g_firstRunLogged) {
			g_firstRunLogged = true;
			if (g_settings.logChecks) {
				log::Line("frame seat: first run on thread %u (engine main thread), engine frame %u", thread, frame);
			}
		}
		if (g_jobsStopped) {
			return result;
		}
		try {
			g_inJobs = true;
			RunJobs();
			g_inJobs = false;
		} catch (...) {
			// No exception may leave the hook into the engine's main loop (plan 8).
			g_inJobs = false;
			g_jobsStopped = true;
			log::Line("!!!! frame seat: a job failed (C++ exception): no hidden-gear strip, no clothes, no mask repair until the game restarts");
		}
		return result;
	}

	struct HookTarget
	{
		void*  function;
		void** original;  // receives the callee (call site) or the gateway (entry)
	};

	HookTarget TargetOf(std::uint32_t seat)
	{
		switch (seat) {
		case kSeat_S1:
		case kSeat_S1b:
			return { reinterpret_cast<void*>(&loot::CountsWorn), reinterpret_cast<void**>(&loot::g_isArmorRack) };
		case kSeat_S5:
			return { reinterpret_cast<void*>(&mask::Hook), reinterpret_cast<void**>(&mask::g_original) };
		case kSeat_S9:
			return { reinterpret_cast<void*>(&loot::RemoveItem), reinterpret_cast<void**>(&loot::g_removeItem) };
		case kSeat_S7:
			return { reinterpret_cast<void*>(&clothes::DropRoll), reinterpret_cast<void**>(&clothes::g_dropRoll) };
		case kSeat_S6:
			return { reinterpret_cast<void*>(&loot::TakeAllItem), reinterpret_cast<void**>(&loot::g_takeAllItem) };
		case kSeat_Frame:
			return { reinterpret_cast<void*>(&FrameSeat), reinterpret_cast<void**>(&g_runQueue) };
		default:
			return { nullptr, nullptr };
		}
	}

	const char* Plan(std::uint8_t* near_)
	{
		for (std::uint32_t i = 0; i < kHookCount; ++i) {
			const Seat&      seat = kSeats[i];
			PlannedWrite&    write = g_state.writes[i];
			const HookTarget target = TargetOf(i);
			if (patch::TouchesForbiddenSlot(seat.At(), patch::kPatchSize) || !target.function) {
				return "internal error: a seat has no hook or touches the mask vtable slot";
			}
			write.at = const_cast<std::uint8_t*>(g_state.image.base) + seat.At();
			std::memcpy(write.original, seat.bytes, sizeof(write.original));

			std::uint8_t* const jump = near_ + i * kNearSize;
			patch::WriteAbsoluteJump(jump, reinterpret_cast<std::uint64_t>(target.function));
			if (seat.kind == Kind::Entry) {
				std::uint8_t* const gateway = jump + kNearJump;
				patch::WriteGateway(gateway, write.original, Base() + seat.At() + patch::kPatchSize);
				*target.original = gateway;
			} else {
				*target.original = reinterpret_cast<void*>(Base() + seat.targetRva);
			}
			if (!patch::BuildRelative(write.replacement, seat.kind == Kind::Entry ? 0xE9 : 0xE8, reinterpret_cast<std::uint64_t>(write.at),
					reinterpret_cast<std::uint64_t>(jump))) {
				return "SFSE's branch pool is too far from the game code";
			}
		}
		return nullptr;
	}

	// All or nothing. `stuck` is set when a failed install could not be fully undone.
	bool Install(bool& stuck)
	{
		for (std::uint32_t i = 0; i < kHookCount; ++i) {
			const PlannedWrite& w = g_state.writes[i];
			if (patch::ReplaceBytes(w.at, w.original, w.replacement, patch::kPatchSize, Base())) {
				continue;
			}
			log::Line("could not write seat %s, undoing the earlier ones", kSeats[i].name);
			for (std::uint32_t j = i; j-- > 0;) {
				const PlannedWrite& u = g_state.writes[j];
				if (!patch::ReplaceBytes(u.at, u.replacement, u.original, patch::kPatchSize, Base())) {
					log::Line("!!!! could not undo seat %s", kSeats[j].name);
					stuck = true;
				}
			}
			return false;
		}
		return true;
	}

	// A keyword from a default-object slot, or null when the slot holds no keyword.
	void* SlotKeyword(SeatIndex slot)
	{
		void* const form = *engine::Slot(slot);
		return form && game::FormType(form) == game::kType_Keyword ? form : nullptr;
	}

	const char* ResolveGameData(char* why, std::size_t whySize)
	{
		g_refs = {};
		g_refs.player = engine::Slot(kData_Player);
		g_refs.player2 = engine::Slot(kData_Player2);
		void** const targets[] = { &g_refs.suit, &g_refs.helmet, &g_refs.pack, &g_refs.body, &g_refs.head };
		const SeatIndex slots[] = { kData_KeywordSuit, kData_KeywordHelmet, kData_KeywordPack, kData_KeywordBodyApparel, kData_KeywordHeadApparel };
		for (std::size_t i = 0; i < std::size(slots); ++i) {
			*targets[i] = SlotKeyword(slots[i]);
			if (!*targets[i]) {
				std::snprintf(why, whySize, "%s does not hold a keyword after data load", kSeats[slots[i]].name);
				return why;
			}
		}
		void* const human = engine::g.lookupForm(kActorTypeHuman);
		if (!human || game::FormType(human) != game::kType_Keyword) {
			std::snprintf(why, whySize, "keyword ActorTypeHuman %08X was not found", kActorTypeHuman);
			return why;
		}
		g_refs.humanKeyword = human;
		return nullptr;
	}

	bool PluginsTxtActive(const std::string& plugin)
	{
		PWSTR local = nullptr;
		if (FAILED(SHGetKnownFolderPath(FOLDERID_LocalAppData, KF_FLAG_DEFAULT, nullptr, &local))) {
			CoTaskMemFree(local);
			return false;
		}
		const std::wstring path = std::wstring(local) + L"\\Starfield\\Plugins.txt";
		CoTaskMemFree(local);
		std::vector<std::uint8_t> bytes;
		return ReadWholeFile(path, bytes) && PluginsTxtHasActive(std::string_view(reinterpret_cast<const char*>(bytes.data()), bytes.size()), plugin);
	}

	// Is a plugin file loaded? As Game.IsPluginInstalled does (0x200E5B0). False when there is no data handler.
	bool IsPluginLoaded(const char* name)
	{
		void* const dataHandler = *engine::g.dataHandler;
		void* const file = dataHandler ? engine::g.lookupFile(dataHandler, name) : nullptr;
		return file && game::At<std::uint8_t>(file, game::kFile_CompileIndex) != 0xFF;
	}

	// Docs/PLAN-V1.md 3.11, layers 1 and 2. Layer 3 is the code check that follows.
	const char* FindRival(char* why, std::size_t whySize)
	{
		for (const std::string& dll : g_settings.rivalDlls) {
			if (GetModuleHandleA(dll.c_str())) {
				std::snprintf(why, whySize, "%s is loaded, a mod that does the same job (sRivalDlls)", dll.c_str());
				return why;
			}
		}
		for (const std::string& plugin : g_settings.rivalPlugins) {
			const bool engine = IsPluginLoaded(plugin.c_str());
			if (engine || PluginsTxtActive(plugin)) {
				std::snprintf(why, whySize, "%s is %s, a mod that does the same job (sRivalPlugins)", plugin.c_str(),
					engine ? "loaded" : "active in Plugins.txt");
				return why;
			}
		}
		void* const race = engine::g.lookupForm(kHumanRace);
		void* const showWorn = SlotKeyword(kData_KeywordShowWorn);
		if (!race || game::FormType(race) != game::kType_Race || !showWorn) {
			std::snprintf(why, whySize, "HumanRace %08X or ShowWornItemsKeyword was not found after data load", kHumanRace);
			return why;
		}
		if (game::HasKeyword(race, game::kRace_Keywords, showWorn)) {
			std::snprintf(why, whySize, "HumanRace already carries ShowWornItemsKeyword: another plugin makes worn gear lootable");
			return why;
		}
		return nullptr;
	}

#ifdef LOOTFIX_DEV_SELFTEST
	// Dev build only: an SFSE permanent task that only counts, with atomics, for FACT frameseat (Docs/PLAN-THREADING.md
	// 4.5). SFSE runs it on any thread that runs a command queue, under its task mutex: no engine call, no step of the
	// run; its one log line is the STALL line, on the engine's main thread only (selftest::OnTaskCall).
	struct CountTask final : SFSETaskInterface::ITaskDelegate
	{
		void Run() override { selftest::OnTaskCall(); }
		void Destroy() override {}
	};

	CountTask g_countTask;
#endif

	void FreeLibrary_()
	{
		if (g_state.libraryData) {
			VirtualFree(g_state.libraryData, 0, MEM_RELEASE);
			g_state.libraryData = nullptr;
		}
	}

	void OnDataLoaded()
	{
		if (!g_state.planned) {
			return;
		}
		g_state.planned = false;  // once
		char        why[400];
		const char* reason = ResolveGameData(why, sizeof(why));
		if (!reason) {
			reason = FindRival(why, sizeof(why));
		}
		if (!reason) {
			// Another plugin may have patched our seats or the engine code we rely on during its own load.
			log::Line("checks again after data load:");
			if (!VerifyAll(true)) {
				reason = "a seat or an engine range changed after this plugin loaded, see the REFUSED line above";
			}
		}
#ifdef LOOTFIX_DEV_SELFTEST
		selftest::VerifyAgain(g_state.library, g_state.image);
#endif
		FreeLibrary_();
		if (reason) {
			Loud(reason);
			return;
		}

		if (g_settings.giveClothes && clothes::ResolvePools() == 0) {
			g_settings.giveClothes = false;
			log::Line("!!!! clothes: sClothes_Default has no usable form, so no clothes are given at death (bGiveClothes is now 0)");
		}

		bool stuck = false;
		if (!Install(stuck)) {
			if (stuck) {
				log::Line("!!!! SOME PATCHES ARE STILL IN PLACE AND COULD NOT BE UNDONE. Quit and restart the game.");
			}
			Loud("writing the patches failed");
			return;
		}
		g_state.installed = true;
		for (std::uint32_t i = 0; i < kHookCount; ++i) {
			log::Line("installed %s at 0x%X", kSeats[i].name, kSeats[i].At());
		}
#ifdef LOOTFIX_DEV_SELFTEST
		if (g_state.tasks) {
			g_state.tasks->AddTaskPermanent(&g_countTask);
		}
#endif
		log::Line("marth Loot Fix READY: all %u seats installed, %u engine ranges vanilla, clothes %s, take all %s worn gear, check lines %s",
			static_cast<std::uint32_t>(kHookCount), static_cast<std::uint32_t>(kRangeCount), g_settings.giveClothes ? "on" : "off",
			g_settings.takeAllTakesWornGear ? "takes" : "leaves", g_settings.logChecks ? "on" : "off");
	}

	// SFSE's PreLoadGame (fix round "pending state cleared on load", LoadEpoch.h). The epoch moves on first, so from
	// here every ring item pushed before is dropped at its pop. Then the main-thread lists are emptied: here when this is
	// the engine's main thread and no job is on the stack (the jobs are the lists' only other users, all on that thread);
	// else the next frame seat does it, before any job step (no frame seat runs during the load itself,
	// PLAN-THREADING.md 6). The line says which way it went. Fix round "run 6: load detection": READ in
	// sfse_1_16_244.dll (0.2.21) that SFSE never sends PreLoadGame, PostLoadGame or the save messages (its dispatcher
	// 0x18000B410 is called only with types 0 to 3), so the frame seat's own watch (WatchForLoad) is what clears on a
	// load; this stays for an SFSE that sends the message. SFSE sends no new-game message either.
	void OnPreLoadGame()
	{
		g_loadEpoch.Next();
		const std::uint32_t thread = GetCurrentThreadId();
		const std::uint32_t mainId = *engine::g.mainThreadId;
		const bool          onMain = mainId != 0 && thread == mainId;
		if (WhereToClear(mainId, thread, onMain && g_inJobs) == ClearAt::Now) {  // g_inJobs is read on the main thread only
			ClearPending("");
			return;
		}
		g_clearThread.store(thread, std::memory_order_relaxed);
		g_clearMain.store(mainId, std::memory_order_relaxed);
		g_clearAtSeat.store(true, std::memory_order_release);
	}

	void OnMessage(SFSEMessagingInterface::Message* message)
	{
#ifdef LOOTFIX_DEV_SELFTEST
		if (message) {
			selftest::OnGameMessage(message->type);
		}
#endif
		if (message && message->type == SFSEMessagingInterface::kMessage_PreLoadGame && g_state.installed) {
			OnPreLoadGame();
		}
		if (message && message->type == SFSEMessagingInterface::kMessage_PostDataLoad) {
			OnDataLoaded();
#ifdef LOOTFIX_DEV_SELFTEST
			selftest::OnDataLoaded(g_state.installed);
#endif
		}
	}
}

extern "C" __declspec(dllexport) SFSEPluginVersionData SFSEPlugin_Version = {
	SFSEPluginVersionData::kVersion,
	swl::kPluginVersion,
	LOOTFIX_PLUGIN_NAME,
	LOOTFIX_PLUGIN_AUTHOR,
	0,  // not address independent: exactly the version listed below, although the address library is used
	0,  // not structure independent
	{ swl::kGameVersionPacked, 0 },
	0,
	0,
	0,
};

// Returns false only while nothing of ours is reachable from the game: no patch, no listener.
extern "C" __declspec(dllexport) bool SFSEPlugin_Load(const SFSEInterface* sfse)
{
	FreeLibrary_();
	g_state = State{};
	if (!log::Open(L"marthLootFix")) {
		OutputDebugStringA("marth Loot Fix: cannot open its log file, not loading\n");
		return false;
	}

	const std::uint32_t game = sfse->runtimeVersion;
	log::Line("%s %s, SFSE %08X", LOOTFIX_PLUGIN_NAME, LOOTFIX_VERSION_TEXT, sfse->sfseVersion);
	log::Line("game version %u.%u.%u.%u (%08X), built for %u.%u.%u.%u", game >> 24, (game >> 16) & 0xFF, (game >> 4) & 0xFFF, game & 0xF, game,
		kGameVersion[0], kGameVersion[1], kGameVersion[2], kGameVersion[3]);
#ifdef LOOTFIX_DEV_SELFTEST
	log::Line("!!!! DEV BUILD — never ship: this is the self-test DLL, not the release");
#endif
	ReadSettings();
#ifdef LOOTFIX_DEV_SELFTEST
	if (selftest::ReadIni(GameFolder())) {
		g_settings.logChecks = true;
	}
#endif
	LogSettings();
	if (!g_settings.enabled) {
		log::Line("bEnabled=0 in marthLootFix.ini: nothing is installed");
		return true;
	}
	if (game != kGameVersionPacked) {
		return RefuseAtLoad("wrong game version");
	}

	std::size_t librarySize = 0;
	g_state.libraryData = ReadAddressLibrary(librarySize);
	if (!g_state.libraryData) {
		return RefuseAtLoad("the address library file is missing or unreadable");
	}
	if (const char* error = g_state.library.Load(g_state.libraryData, librarySize, kGameVersion)) {
		log::Line("address library: %s", error);
		return RefuseAtLoad("the address library file is not usable");
	}
	log::Line("address library: format 5, %u ids", g_state.library.Count());

	g_state.image = GameImage();
	if (!VerifyAll(false)) {
		return RefuseAtLoad("a check failed, see the REFUSED line above");
	}
#ifdef LOOTFIX_DEV_SELFTEST
	selftest::VerifySeats(g_state.library, g_state.image);
#endif
	engine::Resolve(Base());

	const PluginHandle handle = sfse->GetPluginHandle();
	const auto*        trampoline = static_cast<const SFSETrampolineInterface*>(sfse->QueryInterface(kInterface_Trampoline));
	const auto*        messaging = static_cast<const SFSEMessagingInterface*>(sfse->QueryInterface(kInterface_Messaging));
#ifdef LOOTFIX_DEV_SELFTEST
	g_state.tasks = static_cast<const SFSETaskInterface*>(sfse->QueryInterface(kInterface_Task));
#endif
	if (!trampoline || !messaging) {
		return RefuseAtLoad("SFSE gave no trampoline or messaging interface");
	}
	constexpr std::size_t kPoolBytes = kNearSize * kHookCount + 15;
	void*                 pool = trampoline->AllocateFromBranchPool(handle, kPoolBytes);
	if (!pool || !patch::IsWritableCode(pool, kPoolBytes)) {
		return RefuseAtLoad("SFSE's branch pool is full or not writable");
	}
	auto* const near_ = reinterpret_cast<std::uint8_t*>((reinterpret_cast<std::uintptr_t>(pool) + 15) & ~std::uintptr_t{ 15 });
	if (const char* error = Plan(near_)) {
		return RefuseAtLoad(error);
	}

	// From here on the DLL must never be unloaded: the branch pool points into it.
	HMODULE self = nullptr;
	if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_PIN, reinterpret_cast<LPCWSTR>(&SFSEPlugin_Load), &self)) {
		return RefuseAtLoad("the plugin could not pin itself in memory");
	}
	if (!messaging->RegisterListener(handle, "SFSE", OnMessage)) {
		return RefuseAtLoad("SFSE did not take the message listener");
	}
	g_state.planned = true;
	log::Line("all checks passed; the seats are installed once the game data has loaded");
	return true;
}
