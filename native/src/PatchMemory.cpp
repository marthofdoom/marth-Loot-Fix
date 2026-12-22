#include "Patch.h"

#include <Windows.h>
#include <intrin.h>

#include <cstring>

namespace swl::patch
{
	bool ReplaceBytes(void* address, const void* expected, const void* replacement, std::size_t size, std::uintptr_t imageBase)
	{
		const auto at = reinterpret_cast<std::uintptr_t>(address);
		if (at >= imageBase && at - imageBase < 0xFFFFFFFFu &&
			TouchesForbiddenSlot(static_cast<std::uint32_t>(at - imageBase), static_cast<std::uint32_t>(size))) {
			return false;
		}
		if (std::memcmp(address, expected, size) != 0) {
			return false;
		}
		const std::uintptr_t window = AtomicWindow(at, size);
		const std::uintptr_t first = window != ~std::uintptr_t{ 0 } ? window : at;
		const std::size_t    span = window != ~std::uintptr_t{ 0 } ? 8 : size;

		DWORD oldProtect = 0;
		if (!VirtualProtect(reinterpret_cast<void*>(first), span, PAGE_EXECUTE_READWRITE, &oldProtect)) {
			return false;
		}
		bool written = true;
		if (window != ~std::uintptr_t{ 0 }) {
			auto* const target = reinterpret_cast<volatile long long*>(window);
			long long   before;
			std::memcpy(&before, reinterpret_cast<const void*>(window), sizeof(before));
			long long after = before;
			std::memcpy(reinterpret_cast<std::uint8_t*>(&after) + (at - window), replacement, size);
			written = _InterlockedCompareExchange64(target, after, before) == before;
		} else {
			std::memcpy(address, replacement, size);
		}
		DWORD ignored = 0;
		VirtualProtect(reinterpret_cast<void*>(first), span, oldProtect, &ignored);
		FlushInstructionCache(GetCurrentProcess(), reinterpret_cast<void*>(first), span);
		return written && std::memcmp(address, replacement, size) == 0;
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
