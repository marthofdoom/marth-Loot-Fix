#pragma once
#include <cstdint>

namespace swl::report
{
	// Starts the background thread that turns ring events into log lines. Returns false if it cannot start.
	bool Start(std::uint32_t loadThread);
}
