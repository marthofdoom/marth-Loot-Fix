#include "Report.h"

#include "ProbeGame.h"
#include "Log.h"
#include "Probes.h"

#include <Windows.h>

#include <cstdio>
#include <unordered_map>

// Everything here runs on our own thread: this is the only place that formats text and writes the file.
namespace swl::report
{
	namespace
	{
		constexpr DWORD kFlushMs = 200;
		constexpr DWORD kSummaryMs = 60000;

		std::uint64_t                                    g_startTick = 0;
		std::uint32_t                                    g_loadThread = 0;
		std::uint32_t                                    g_mainThread = 0;
		std::unordered_map<std::uint32_t, bool>          g_threads;
		std::unordered_map<std::uint32_t, std::uint32_t> g_deathRuns;

		struct Range
		{
			std::uint32_t begin, end;
			const char*   name;
		};

		// Functions that can show up as a caller. Bounds from the exe's .pdata.
		constexpr Range kFunctions[] = {
			{ 0x00B613D0, 0x00B6160D, "NPC looting: best-item visitor" },
			{ 0x014684C0, 0x014686A6, "HUD rollover item data" },
			{ 0x0147CC10, 0x0147D0A6, "quick loot button, corpse" },
			{ 0x0147D0B0, 0x0147D62E, "quick loot take, corpse" },
			{ 0x0147D730, 0x0147DB70, "quick loot per-item worker, corpse" },
			{ 0x0149DB40, 0x0149E584, "item card data" },
			{ 0x018D8EA0, 0x018D91F6, "Actor virtual 165 (id 100451)" },
			{ 0x018DA660, 0x018DA90D, "DeathDropWornArmor" },
			{ 0x01906250, 0x01909124, "Actor virtual 386 (id 100770)" },
			{ 0x0190B500, 0x0190B6D8, "Actor virtual 254 (id 100777)" },
			{ 0x0194C0E0, 0x0194D145, "NPC activation/looting (id 101169)" },
			{ 0x019480B0, 0x01948247, "Actor::RemoveItem" },
			{ 0x0195C3F0, 0x0195C902, "Actor 3D load (id 101294)" },
			{ 0x019A20C0, 0x019A259B, "unequip core" },
			{ 0x019A3330, 0x019A3BA0, "unequip wrapper (id 101954)" },
			{ 0x01EACA10, 0x01EAD84D, "ContainerMenu message handler" },
			{ 0x01EADF60, 0x01EAE1B4, "container menu filter" },
			{ 0x01EAE5F0, 0x01EAEB49, "ContainerMenu_TakeAll event" },
			{ 0x01EAF110, 0x01EAF4DE, "container menu take-all loop" },
			{ 0x01EAFE00, 0x01EB00AA, "container menu single transfer (id 113695)" },
			{ 0x01EB01A0, 0x01EB1634, "container menu transfer" },
			{ 0x01EB6F60, 0x01EB741C, "take-all per-item worker" },
			{ 0x01EB7420, 0x01EB794F, "take-resources per-item worker" },
		};

		const char* FunctionName(std::uint32_t rva)
		{
			for (const auto& f : kFunctions) {
				if (rva >= f.begin && rva < f.end) {
					return f.name;
				}
			}
			return "?";
		}

		const char* LifeName(std::uint32_t life)
		{
			// 1, 2 and 5 count as dead in Actor::IsDead(true). The rest is what probe P9 is for.
			switch (life) {
			case 0: return "alive";
			case 1: return "1 dying?";
			case 2: return "2 dead";
			case 5: return "5 counts as dead";
			case 7: return "7 essential down?";
			default: return "other";
			}
		}

		void DescribeThread(std::uint32_t id)
		{
			if (!g_threads.emplace(id, true).second) {
				return;
			}
			using GetDescription = HRESULT(WINAPI*)(HANDLE, PWSTR*);
			static const auto getDescription = reinterpret_cast<GetDescription>(
				reinterpret_cast<void*>(GetProcAddress(GetModuleHandleW(L"kernel32.dll"), "GetThreadDescription")));

			char name[96] = "";
			if (HANDLE thread = getDescription ? OpenThread(THREAD_QUERY_LIMITED_INFORMATION, FALSE, id) : nullptr) {
				PWSTR text = nullptr;
				if (SUCCEEDED(getDescription(thread, &text)) && text) {
					WideCharToMultiByte(CP_UTF8, 0, text, -1, name, sizeof(name) - 1, nullptr, nullptr);
					LocalFree(text);
				}
				CloseHandle(thread);
			}
			log::Line("P10 thread %u name=\"%s\"%s%s", id, name, id == g_mainThread ? " (main thread)" : "",
				id == g_loadThread ? " (thread that loaded the plugin)" : "");
		}

		void FormatActor(const Event& e, char* out, std::size_t size)
		{
			if (e.actor == 0) {
				out[0] = 0;
				return;
			}
			const std::uint32_t life = game::LifeState(e.state);
			char                mask[16];
			if (e.mask == Event::kNoMask) {
				std::snprintf(mask, sizeof(mask), "none");
			} else {
				std::snprintf(mask, sizeof(mask), "0x%X", e.mask);
			}
			std::snprintf(out, size, " actor=%08X base=%08X life=%u(%s) state=%08X cachedMask=%s invLock=%08X", e.actor, e.base, life,
				LifeName(life), e.state, mask, e.lock);
		}

		void WriteMarker(const Event& e)
		{
			switch (static_cast<Marker>(e.x[0])) {
			case Marker::DataLoaded: log::Line("==== game data loaded ===="); break;
			case Marker::SaveStarting: log::Line("==== saving ===="); break;
			case Marker::LoadStarting: log::Line("==== loading a save ===="); break;
			case Marker::LoadFinished: log::Line("==== load finished (thread %u) ====", e.thread); break;
			case Marker::MainThread:
				g_mainThread = e.thread;
				log::Line("P10 main thread is %u", e.thread);
				break;
			}
		}

		// For stage 2: whose function would we have to chain?
		void WriteMaskSlot(const Event& e)
		{
			const Seat&         slot = kSeats[kCheck_MaskSlot];
			const std::uint64_t pointer = (std::uint64_t{ e.x[1] } << 32) | e.x[0];
			char                owner[600];
			HMODULE             module = nullptr;
			if (e.x[2] != 0) {
				std::snprintf(owner, sizeof(owner), "Starfield.exe+0x%X%s", e.x[2],
					e.x[2] == kSeats[kSeat_MaskFunction].rva ? " (vanilla, no plugin replaced it)" : " (NOT the vanilla function)");
			} else if (GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
						   reinterpret_cast<LPCWSTR>(pointer), &module)) {
				wchar_t path[MAX_PATH] = L"";
				char    name[512] = "";
				GetModuleFileNameW(module, path, MAX_PATH);
				const wchar_t* file = wcsrchr(path, L'\\');
				WideCharToMultiByte(CP_UTF8, 0, file ? file + 1 : path, -1, name, sizeof(name) - 1, nullptr, nullptr);
				std::snprintf(owner, sizeof(owner), "%s+0x%llX (REPLACED by that plugin, stage 2 must chain it)", name,
					pointer - reinterpret_cast<std::uint64_t>(module));
			} else {
				std::snprintf(owner, sizeof(owner), "outside every module (REPLACED, generated code)");
			}
			log::Line("stage 2: mask slot 0x%X holds 0x%llX = %s", slot.rva + slot.offset, pointer, owner);
		}

		void WriteEvent(const Event& e)
		{
			if (e.seat == kEvent_MaskSlot) {
				WriteMaskSlot(e);
				return;
			}
			if (e.seat == kEvent_Marker) {
				WriteMarker(e);
				return;
			}
			DescribeThread(e.thread);

			char actor[192];
			FormatActor(e, actor, sizeof(actor));
			char detail[256] = "";

			const char* probe = e.seat == kEvent_Sweep ? "P6" : "";
			const char* what = e.seat == kEvent_Sweep ? "corpse re-read after load" : kSeats[e.seat].name;

			switch (e.seat) {
			case kEvent_Sweep:
				std::snprintf(detail, sizeof(detail), " msAfterLoad=%u %s", e.x[0],
					e.x[1] == static_cast<std::uint32_t>(Reread::Found)      ? "" :
					e.x[1] == static_cast<std::uint32_t>(Reread::Unreadable) ? "UNREADABLE (freed while being read), ignore the values" :
																			   "NOT FOUND as an actor (gone, or not in this save)");
				break;
			case kSeat_LootableCount:
				probe = "P10";
				what = "LootableCount caller";
				break;
			case kSeat_S1_WornSubtract:
				probe = "P5/P7/P10";
				std::snprintf(detail, sizeof(detail), " item=%08X itemFlags=%X container=%08X owner=%s%08X type=%02X", e.item, e.x[1], e.x[0],
					e.x[2] ? "" : "unknown ", e.x[3], e.x[4]);
				break;
			case kSeat_S5b_UnequipCore:
				probe = "P3";
				std::snprintf(detail, sizeof(detail), " item=%08X", e.item);
				break;
			case kSeat_MaskFunction:
				probe = "P6/P9";
				std::snprintf(detail, sizeof(detail), " loadsThisSession=%u", e.x[0]);
				break;
			case kSeat_S6_TakeAllItem:
				probe = "P2";
				std::snprintf(detail, sizeof(detail), " index=%u item=%08X type=%02X itemFlags=%X", e.x[0], e.item, e.itemType, e.x[1]);
				break;
			case kSeat_S7_DropRoll:
				probe = "P4";
				std::snprintf(detail, sizeof(detail), " wornItem=%08X type=%02X", e.item, e.itemType);
				break;
			case kSeat_S8_DeathDrop:
				probe = "P4/P9";
				what = "DeathDropWornArmor";
				std::snprintf(detail, sizeof(detail), " RUN #%u for this actor, loadsThisSession=%u flags378=%08X", ++g_deathRuns[e.actor], e.x[1], e.x[0]);
				break;
			case kSeat_ContainerFilter:
			case kSeat_ContainerTakeAll:
				probe = e.seat == kSeat_ContainerFilter ? "P1" : "P2";
				std::snprintf(detail, sizeof(detail), " mode[D80]=%u [D81]=%u [D7C]=%d container=%08X", e.x[0], e.x[1], static_cast<int>(e.x[2]), e.x[3]);
				break;
			case kSeat_ContainerTakeResources:
				probe = "P2";
				std::snprintf(detail, sizeof(detail), " container=%08X", e.x[3]);
				break;
			case kSeat_ContainerTransfer:
				probe = "P2";
				std::snprintf(detail, sizeof(detail), " mode[D80]=%u container=%08X item=%08X type=%02X itemFlags=%X amount=%d", e.x[0], e.x[3], e.item,
					e.itemType, e.x[4], static_cast<int>(e.x[5]));
				break;
			case kSeat_QuickLootCorpse:
			case kSeat_QuickLootContainer:
				probe = "P2";
				std::snprintf(detail, sizeof(detail), " event=%u target=%08X", e.x[0], e.x[3]);
				break;
			case kSeat_QuickLootCorpseTake:
				probe = "P2/P3";
				std::snprintf(detail, sizeof(detail), " item=%08X type=%02X itemFlags=%X", e.item, e.itemType, e.x[1]);
				break;
			case kSeat_ActorRemoveItem:
				probe = "P3";
				std::snprintf(detail, sizeof(detail), " item=%08X type=%02X", e.item, e.itemType);
				break;
			case kSeat_BestLootable:
				probe = "P7";
				std::snprintf(detail, sizeof(detail), " looter=%08X", e.x[0]);
				break;
			case kSeat_SetLifeState:
				probe = "P9";
				std::snprintf(detail, sizeof(detail), " REQUESTED=%u flags378=%08X (bit18=%u)%s", e.x[0], e.x[1], (e.x[1] >> 18) & 1, e.x[2] ? " PLAYER" : "");
				break;
			case kSeat_ItemOwner:
				probe = "P5";
				if (e.x[0]) {
					std::snprintf(detail, sizeof(detail), " item=%08X owner=%08X ownerType=%02X%s", e.item, e.x[0], e.x[1],
						e.x[1] == game::kType_Actor ? " ACTOR: the hide rule can apply" : "");
				} else {
					std::snprintf(detail, sizeof(detail), " item=%08X owner=none", e.item);
				}
				break;
			default:
				break;
			}

			const std::uint64_t ms = e.tick > g_startTick ? e.tick - g_startTick : 0;
			char                caller[96] = "";
			if (e.caller) {
				std::snprintf(caller, sizeof(caller), " from=0x%X [%s]", e.caller, FunctionName(e.caller));
			}
			log::Line("+%llu.%03llu %s %s:%s%s%s thread=%u", ms / 1000, ms % 1000, probe, what, actor, detail, caller, e.thread);
		}

		// Called at every flush, so quitting cannot lose the first warning. After that a count is repeated when it
		// has doubled, or with the summary, so that a seat that always faults cannot fill the log.
		void WriteWarnings(bool withSummary)
		{
			static std::uint64_t lastFaults[kCounterCount]{};
			static std::uint64_t lastDropped = 0;
			const auto           due = [&](std::uint64_t now, std::uint64_t last) { return now != last && (withSummary || now >= last * 2); };

			for (std::uint32_t i = 0; i < kCounterCount; ++i) {
				const auto faults = g_counters[i].faults.load(std::memory_order_relaxed);
				if (!due(faults, lastFaults[i])) {
					continue;
				}
				lastFaults[i] = faults;
				if (i == kCounter_Sweep) {
					log::Line("!!!! OBSERVER FAULT corpse re-read after load: %llu bad reads in total. A body was freed while being read, or an offset is wrong.", faults);
				} else {
					log::Line("!!!! OBSERVER FAULT %s: %llu bad reads in total. An offset is wrong; do not trust this seat's lines.", kSeats[i].name, faults);
				}
			}
			if (const auto dropped = g_ring.Dropped(); due(dropped, lastDropped)) {
				log::Line("!!!! ring buffer was full: %llu events lost in total", dropped);
				lastDropped = dropped;
			}
		}

		void WriteSummary()
		{
			static std::uint64_t lastHits[kHookSeatCount]{};

			for (std::uint32_t i = 0; i < kHookSeatCount; ++i) {
				const auto hits = g_counters[i].hits.load(std::memory_order_relaxed);
				const auto capped = g_counters[i].capped.load(std::memory_order_relaxed);
				if (hits != lastHits[i]) {
					log::Line("summary %s: ran %llu times in total, %llu lines dropped by the rate cap", kSeats[i].name, hits, capped);
					lastHits[i] = hits;
				}
			}
		}

		DWORD WINAPI Run(void*)
		{
			SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
			std::uint64_t nextSummary = GetTickCount64() + kSummaryMs;
			for (;;) {
				Event event;
				while (g_ring.Pop(event)) {
					WriteEvent(event);
				}
				const bool summary = GetTickCount64() >= nextSummary;
				WriteWarnings(summary);
				if (summary) {
					WriteSummary();
					nextSummary = GetTickCount64() + kSummaryMs;
				}
				Sleep(kFlushMs);
			}
		}
	}

	bool Start(std::uint32_t loadThread)
	{
		g_startTick = GetTickCount64();
		g_loadThread = loadThread;
		HANDLE thread = CreateThread(nullptr, 0, Run, nullptr, 0, nullptr);
		if (!thread) {
			return false;
		}
		CloseHandle(thread);
		return true;
	}
}
