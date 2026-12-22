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

	// Actor vtable slot 0x134 (the worn-visibility mask function). Starfield Engine Fixes replaces it and needs to find
	// the vanilla pointer there, so nothing in this plugin may ever write it. ReplaceBytes refuses it, and
	// HostTest and LoadTest fail the build if any patch reaches it.
	inline constexpr std::uint32_t kForbiddenMaskSlotRva = 0x4CB9BE8;
	inline constexpr std::uint32_t kForbiddenMaskSlotSize = 8;

	// True when [rva, rva + size) touches the forbidden slot.
	constexpr bool TouchesForbiddenSlot(std::uint32_t rva, std::uint32_t size)
	{
		return rva < kForbiddenMaskSlotRva + kForbiddenMaskSlotSize && kForbiddenMaskSlotRva < rva + size;
	}

	// Start of an 8-byte window that holds [address, address + size) and stays inside one 64-byte cache line, so
	// one 8-byte store changes the whole patch at once. ~0 when there is none (size > 8 or the bytes cross a line).
	std::uintptr_t AtomicWindow(std::uintptr_t address, std::size_t size);

	// --- memory writes (Windows only) ---

	// Replaces `size` bytes at `address`, but only if they still equal `expected`. Reads them back afterwards.
	// Up to 8 bytes are written with one locked 8-byte compare-exchange (see AtomicWindow), so a thread running
	// that code sees either the old or the new instruction. `imageBase` is the game's base, for the slot guard.
	bool ReplaceBytes(void* address, const void* expected, const void* replacement, std::size_t size, std::uintptr_t imageBase);

	// True when the whole block is committed, writable and executable.
	bool IsWritableCode(const void* address, std::size_t size);
}
