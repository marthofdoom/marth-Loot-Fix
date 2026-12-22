#include "Patch.h"

#include <cstring>

namespace swl::patch
{
	void WriteAbsoluteJump(std::uint8_t* out, std::uint64_t target)
	{
		static constexpr std::uint8_t kJump[6] = { 0xFF, 0x25, 0, 0, 0, 0 };
		std::memcpy(out, kJump, sizeof(kJump));
		std::memcpy(out + sizeof(kJump), &target, sizeof(target));
	}

	void WriteGateway(std::uint8_t* out, const std::uint8_t (&original)[kPatchSize], std::uint64_t resumeAt)
	{
		std::memcpy(out, original, kPatchSize);
		WriteAbsoluteJump(out + kPatchSize, resumeAt);
	}

	std::uintptr_t AtomicWindow(std::uintptr_t address, std::size_t size)
	{
		if (size == 0 || size > 8) {
			return ~std::uintptr_t{ 0 };
		}
		const std::uintptr_t line = address & ~std::uintptr_t{ 63 };
		if (address + size > line + 64) {
			return ~std::uintptr_t{ 0 };
		}
		// Prefer the aligned qword; otherwise slide inside the line.
		std::uintptr_t start = address & ~std::uintptr_t{ 7 };
		if (start + 8 < address + size) {
			start = address + size - 8;
		}
		if (start < line) {
			start = line;
		}
		return start + 8 <= line + 64 ? start : ~std::uintptr_t{ 0 };
	}

	bool BuildRelative(std::uint8_t (&out)[kPatchSize], std::uint8_t opcode, std::uint64_t from, std::uint64_t to)
	{
		const std::int64_t distance = static_cast<std::int64_t>(to - (from + kPatchSize));
		if (distance < INT32_MIN || distance > INT32_MAX) {
			return false;
		}
		const std::int32_t rel = static_cast<std::int32_t>(distance);
		out[0] = opcode;
		std::memcpy(out + 1, &rel, sizeof(rel));
		return true;
	}
}
