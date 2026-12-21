#pragma once
#include <cstddef>
#include <cstdint>

namespace swl::patch
{
	inline constexpr std::size_t kPatchSize = 5;                 // E8/E9 rel32
	inline constexpr std::size_t kAbsoluteJumpSize = 14;         // FF 25 00000000 imm64
	inline constexpr std::size_t kGatewaySize = kPatchSize + kAbsoluteJumpSize;

	// --- byte builders: no OS calls, tested offline ---

	void WriteAbsoluteJump(std::uint8_t* out, std::uint64_t target);

	// The 5 displaced original bytes, then a jump to the instruction after them.
	void WriteGateway(std::uint8_t* out, const std::uint8_t (&original)[kPatchSize], std::uint64_t resumeAt);

	// Builds "opcode rel32" for an instruction at `from`. False when `to` is out of the +-2 GB range.
	bool BuildRelative(std::uint8_t (&out)[kPatchSize], std::uint8_t opcode, std::uint64_t from, std::uint64_t to);

	// --- memory writes (Windows only) ---

	// Replaces `size` bytes at `address`, but only if they still equal `expected`. Reads them back afterwards.
	bool ReplaceBytes(void* address, const void* expected, const void* replacement, std::size_t size);

	// True when the whole block is committed, writable and executable.
	bool IsWritableCode(const void* address, std::size_t size);
}
