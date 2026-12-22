#pragma once

namespace swl::log
{
	// Documents\My Games\Starfield\SFSE\Logs\<name>.log. The previous file is kept as <name>.previous.log.
	bool Open(const wchar_t* name);
	void Close();

	// Not thread-safe: call it from one thread only (the game's main thread). Other threads hand their
	// lines over through a queue (Events.h).
	void Line(const char* format, ...);
}
