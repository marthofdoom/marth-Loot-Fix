#pragma once
// The dev-build self-test (Docs/PLAN-SELFTEST.md). Built only with the CMake option LOOTFIX_DEV_SELFTEST, which
// defines LOOTFIX_DEV_SELFTEST. The plugin sources include this header and call it only inside
// `#ifdef LOOTFIX_DEV_SELFTEST`, so a release DLL holds nothing of it.
#ifndef LOOTFIX_DEV_SELFTEST
#error "SelfTest.h belongs to the dev build only"
#endif

#include "FrameGate.h"
#include "SeatCheck.h"

#include <cstdint>
#include <string>

namespace swl::selftest
{
	// SFSEPlugin_Load, after the plugin's own checks passed, while the address library is still loaded: checks the
	// self-test's table (StTable.h). A failure turns the self-test off and leaves the mod alone.
	void VerifySeats(const AddressLibrary& library, const ImageView& image);

	// After data load, before the address library is freed: the table's code and ranges once more (another plugin
	// may have patched them during its own load). A difference turns the self-test off; no run starts without it.
	void VerifyAgain(const AddressLibrary& library, const ImageView& image);

	// SFSEPlugin_Load: reads Data\SFSE\Plugins\marthLootFix.selftest.ini. True when a run is asked for (bRun=1).
	bool ReadIni(const std::wstring& gameFolder);

	// Fix round "run 9: the two loops", the A/B for run 10: the ini's bWatchLoad (default 1). Main.cpp's frame seat skips
	// its load watch when false. Main thread (S10).
	bool WatchLoadOn();

	// After the plugin's PostDataLoad work: arms the run when the mod is installed.
	void OnDataLoaded(bool installed);

	// The plugin's frame seat S10, after its own jobs, when its gate said Run: the engine's main thread, once per
	// engine frame (Docs/PLAN-THREADING.md 4.5). `gate` is the seat's gate, for FACT frameseat. Steps the run.
	void Tick(const FrameGate& gate);

	// The dev build's SFSE permanent task (Main.cpp, dev only). SFSE calls it after every run of a command queue, on
	// any thread, under its task mutex. Counts, with atomics; no engine call, no step. One log line only: on the
	// engine's main thread, while a run is active and no Tick ran for 30 s, a STALL line every 30 s (fix round "run 7:
	// hang after coc"; the main loop's other pass 0x18891E0 runs the queue but not S10).
	void OnTaskCall();

	// The frame seat, around its call of the original 0x28D7FD0 (main thread): lets OnTaskCall tell a task call made
	// from inside S10's own call (gate.atseat) from one made elsewhere (gate.away).
	void InSeatOriginal(bool inside);

	// log::Line, with the line's text after the time stamp. After load the mod logs only from its frame seat S10
	// (events, jobs, Tick), so this runs on the engine's main thread (Docs/PLAN-THREADING.md 8, "The log").
	void OnLogLine(const char* text, int length);

	// log::Line dropped a line (the log is past its size cap). Counts only.
	void OnLogDropped();

	// Strip.cpp, right after the strip's removal call (Actor::RemoveItem's original, through the S9 gateway): the
	// body, the piece's form and the out handle that call wrote. 0xB66680 zeroes it at entry (0xB666B9) and
	// Actor::RemoveItem copies it out (0x19480E0); a reference dropped into the world would show here (plan 5, "no
	// world reference"). Main thread (the clothes job in S10). Stores only: no log line, no engine call.
	void NoteStripRemoval(std::uint32_t actorId, std::uint32_t formId, std::uint32_t outHandle);

	// Loot.cpp, S9 (Actor::RemoveItem's entry detour), for every ARMO removal from an eligible body, before S9's own
	// unequip: the body, the request (object, count, reason, destination) and the caller's return address (the
	// detour is a jmp, so it is the engine's). Run 5 (T09): the engine's outfit reset removes the outfit pieces of a
	// body killed before its 3D through 0xB660B0 (return 0xB661D0, reason 0, no destination) and adds the outfit again.
	// Any thread (S9 runs on loader threads too): a fixed array and atomics only, no log line, no engine call.
	void NoteRemoveCall(void* actor, void* request, std::uintptr_t returnAddress);

	// Main.cpp's SFSE message listener, for every message, before the mod's own handling: the self-test's save and load
	// test (T15) counts PostSaveGame and PostLoadGame. Any thread: atomics only, no log line, no engine call.
	void OnGameMessage(std::uint32_t type);
}
