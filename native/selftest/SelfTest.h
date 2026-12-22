#pragma once
// The dev-build self-test (Docs/PLAN-SELFTEST.md). Built only with the CMake option LOOTFIX_DEV_SELFTEST, which
// defines LOOTFIX_DEV_SELFTEST. The plugin sources include this header and call it only inside
// `#ifdef LOOTFIX_DEV_SELFTEST`, so a release DLL holds nothing of it.
#ifndef LOOTFIX_DEV_SELFTEST
#error "SelfTest.h belongs to the dev build only"
#endif

#include "SeatCheck.h"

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

	// After the plugin's PostDataLoad work: arms the run when the mod is installed.
	void OnDataLoaded(bool installed);

	// The plugin's frame task, after its own jobs. SFSE calls it on the main thread and on other threads too (plan
	// 3.4): it steps the run only on the engine's main thread, once per engine frame, and only counts the other calls.
	void Tick();

	// log::Line, with the line's text after the time stamp. After load the mod logs only from its frame task (events,
	// jobs), so this runs inside an SFSE task call: on any thread SFSE calls it on, never two at once (plan 3.4).
	void OnLogLine(const char* text, int length);

	// log::Line dropped a line (the log is past its size cap). Counts only.
	void OnLogDropped();
}
