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
