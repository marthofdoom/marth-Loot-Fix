#pragma once
#include "AddressLibrary.h"

#include <cstddef>
#include <cstdint>

// Checks of the game code against the addresses and bytes read from Starfield.exe 1.16.244.0.
// No OS calls: the plugin runs them on the mapped game, HostTest on the file on disk.
namespace swl
{
	enum class Kind : std::uint8_t
	{
		Entry,      // jump over the first 5 bytes of a function, the original bytes run from a gateway
		CallSite,   // rel32 of one E8 call redirected
		CheckCode,  // a function we call: id, address and first bytes verified, never written
		CheckData,  // a global we read: id -> address only
	};

	struct Seat
	{
		const char*   name;
		Kind          kind;
		std::uint32_t id;      // address library id of the function or global
		std::uint32_t rva;     // where that id must resolve to
		std::uint32_t offset;  // seat = rva + offset
		std::uint8_t  bytes[8];
		std::uint8_t  byteCount;
		std::uint32_t targetId;  // CallSite: the callee. Else 0
		std::uint32_t targetRva;

		constexpr std::uint32_t At() const { return rva + offset; }
	};

	// Engine code this plugin relies on without patching it. Another mod that changed it would break the
	// design, so any difference stands the plugin down.
	struct Range
	{
		const char*         name;
		std::uint32_t       id;      // the function that holds the range
		std::uint32_t       rva;     // where that id must resolve to
		std::uint32_t       offset;  // range = [rva + offset, rva + offset + size)
		std::uint32_t       size;
		const std::uint8_t* bytes;   // vanilla bytes, as in Starfield.exe 1.16.244.0

		constexpr std::uint32_t At() const { return rva + offset; }
	};

	// The game image as mapped in memory.
	struct ImageView
	{
		const std::uint8_t* base = nullptr;
		std::uint32_t       size = 0;
	};

	// Write one readable line either way and change nothing.
	bool VerifySeat(const Seat& seat, const AddressLibrary& library, const ImageView& image, char* line, std::size_t lineSize);
	bool VerifyRange(const Range& range, const AddressLibrary& library, const ImageView& image, char* line, std::size_t lineSize);
}
