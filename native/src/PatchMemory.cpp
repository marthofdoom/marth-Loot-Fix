#include "Patch.h"

#include <Windows.h>

#include <cstring>

namespace swl::patch
{
	bool ReplaceBytes(void* address, const void* expected, const void* replacement, std::size_t size)
	{
		if (std::memcmp(address, expected, size) != 0) {
			return false;
		}
		DWORD oldProtect = 0;
		if (!VirtualProtect(address, size, PAGE_EXECUTE_READWRITE, &oldProtect)) {
			return false;
		}
		if (size == sizeof(std::uint64_t) && reinterpret_cast<std::uintptr_t>(address) % 8 == 0) {
			// Vtable slot: one atomic store, so a reader sees either the old or the new pointer.
			LONG64 value;
			std::memcpy(&value, replacement, sizeof(value));
			InterlockedExchange64(static_cast<LONG64*>(address), value);
		} else {
			std::memcpy(address, replacement, size);
		}
		DWORD ignored = 0;
		VirtualProtect(address, size, oldProtect, &ignored);
		FlushInstructionCache(GetCurrentProcess(), address, size);
		return std::memcmp(address, replacement, size) == 0;
	}

	bool IsWritableCode(const void* address, std::size_t size)
	{
		MEMORY_BASIC_INFORMATION info{};
		if (!address || !VirtualQuery(address, &info, sizeof(info))) {
			return false;
		}
		const auto end = reinterpret_cast<std::uintptr_t>(address) + size;
		const auto regionEnd = reinterpret_cast<std::uintptr_t>(info.BaseAddress) + info.RegionSize;
		const DWORD protect = info.Protect & 0xFF;
		return info.State == MEM_COMMIT && (protect == PAGE_EXECUTE_READWRITE || protect == PAGE_EXECUTE_WRITECOPY) && end <= regionEnd;
	}
}
