#pragma once

namespace swl::log
{
	// Documents\My Games\Starfield\SFSE\Logs\<name>.log. The previous file is kept as <name>.previous.log.
	bool Open(const wchar_t* name);
	void Close();

	// Not thread-safe: call it from one thread only (the game's main thread). After load that is the frame seat S10
	// (Main.cpp, Docs/PLAN-THREADING.md): other threads hand their lines over through a queue (Events.h).
	void Line(const char* format, ...);
}
