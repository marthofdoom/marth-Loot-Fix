#pragma once

namespace swl::log
{
	// Documents\My Games\Starfield\SFSE\Logs\StarfieldWornLoot.log. The previous file is kept as .previous.log.
	bool Open();
	void Close();

	// Not thread-safe: the loading thread uses it until the reporter thread starts, only the reporter after that.
	void Line(const char* format, ...);
}
