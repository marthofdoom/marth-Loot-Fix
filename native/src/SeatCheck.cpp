#include "SeatCheck.h"

#include <cstdio>
#include <cstring>

namespace swl
{
	namespace
	{
		void Hex(const std::uint8_t* p, std::size_t n, char* out)
		{
			for (std::size_t i = 0; i < n; ++i) {
				std::snprintf(out + i * 3, 4, "%02X ", p[i]);
			}
			out[n ? n * 3 - 1 : 0] = 0;
		}

		bool Inside(const ImageView& image, std::uint32_t rva, std::uint32_t length)
		{
			return rva != 0 && rva < image.size && length <= image.size - rva;
		}
	}

	bool VerifySeat(const Seat& seat, const AddressLibrary& library, const ImageView& image, char* line, std::size_t lineSize)
	{
		const std::uint32_t resolved = library.Rva(seat.id);
		if (resolved != seat.rva) {
			std::snprintf(line, lineSize, "REFUSED  %s: id %u resolves to 0x%X, expected 0x%X", seat.name, seat.id, resolved, seat.rva);
			return false;
		}

		const std::uint32_t at = resolved + seat.offset;
		if (!Inside(image, at, seat.byteCount ? seat.byteCount : 1)) {
			std::snprintf(line, lineSize, "REFUSED  %s: 0x%X is outside the game image", seat.name, at);
			return false;
		}

		if (seat.byteCount != 0 && std::memcmp(image.base + at, seat.bytes, seat.byteCount) != 0) {
			char found[32];
			char expected[32];
			Hex(image.base + at, seat.byteCount, found);
			Hex(seat.bytes, seat.byteCount, expected);
			std::snprintf(line, lineSize, "REFUSED  %s: bytes at 0x%X are [%s], expected [%s] (another mod or another game build changed them)",
				seat.name, at, found, expected);
			return false;
		}

		if (seat.targetId != 0) {
			const std::uint32_t target = library.Rva(seat.targetId);
			if (target != seat.targetRva) {
				std::snprintf(line, lineSize, "REFUSED  %s: target id %u resolves to 0x%X, expected 0x%X", seat.name, seat.targetId, target, seat.targetRva);
				return false;
			}
			std::int32_t displacement;
			std::memcpy(&displacement, image.base + at + 1, sizeof(displacement));
			const auto          found = static_cast<std::uint64_t>(std::int64_t{ at } + 5 + displacement);
			const std::uint64_t expected = target;
			if (found != expected) {
				std::snprintf(line, lineSize, "REFUSED  %s: points at 0x%llX, expected 0x%llX", seat.name,
					static_cast<unsigned long long>(found), static_cast<unsigned long long>(expected));
				return false;
			}
		}

		std::snprintf(line, lineSize, "verified %s: id %u, 0x%X", seat.name, seat.id, at);
		return true;
	}

	bool VerifyRange(const Range& range, const AddressLibrary& library, const ImageView& image, char* line, std::size_t lineSize)
	{
		const std::uint32_t resolved = library.Rva(range.id);
		if (resolved != range.rva) {
			std::snprintf(line, lineSize, "REFUSED  range %s: id %u resolves to 0x%X, expected 0x%X", range.name, range.id, resolved, range.rva);
			return false;
		}
		const std::uint32_t at = resolved + range.offset;
		if (!Inside(image, at, range.size)) {
			std::snprintf(line, lineSize, "REFUSED  range %s: 0x%X is outside the game image", range.name, at);
			return false;
		}
		for (std::uint32_t i = 0; i < range.size; ++i) {
			if (image.base[at + i] != range.bytes[i]) {
				std::snprintf(line, lineSize,
					"REFUSED  range %s (0x%X-0x%X): byte at 0x%X is %02X, vanilla is %02X (another mod changed engine code this plugin relies on)",
					range.name, at, at + range.size, at + i, image.base[at + i], range.bytes[i]);
				return false;
			}
		}
		std::snprintf(line, lineSize, "verified range %s: 0x%X-0x%X is vanilla", range.name, at, at + range.size);
		return true;
	}
}
