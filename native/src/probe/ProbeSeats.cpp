#include "ProbeSeats.h"

#include <cstdio>
#include <cstring>

namespace swl
{
	// Starfield.exe 1.16.244.0. Order is SeatIndex.
	const Seat kSeats[kSeatCount] = {
		{ "LootableCount", "P5 P7 P10", Kind::Entry, 96190, 0x1732350, 0x0, { 0x48, 0x89, 0x5C, 0x24, 0x10 }, 5, 0, 0x0 },
		{ "S1 worn-piece subtraction (IsArmorRack call)", "P1 P5 P7 P10", Kind::CallSite, 96190, 0x1732350, 0x10E, { 0xE8, 0x9D, 0x61, 0x80, 0xFF }, 5, 73733, 0xF38600 },
		{ "S5b unequip core", "P3", Kind::Entry, 101949, 0x19A20C0, 0x0, { 0x48, 0x89, 0x5C, 0x24, 0x18 }, 5, 0, 0x0 },
		{ "worn-visibility mask function", "P6 P9", Kind::Entry, 100538, 0x18E5650, 0x0, { 0x48, 0x89, 0x4C, 0x24, 0x08 }, 5, 0, 0x0 },
		{ "S6 take-all per-item call", "P2", Kind::CallSite, 113690, 0x1EAF110, 0x2C2, { 0xE8, 0x89, 0x7B, 0x00, 0x00 }, 5, 113792, 0x1EB6F60 },
		{ "S7 10% drop roll call", "P4", Kind::CallSite, 100459, 0x18DA660, 0x10D, { 0xE8, 0x9E, 0x01, 0x00, 0x00 }, 5, 100460, 0x18DA910 },
		{ "S8 DeathDropWornArmor first call", "P4 P9", Kind::CallSite, 100459, 0x18DA660, 0x74, { 0xE8, 0xE7, 0xFA, 0xFF, 0xFF }, 5, 100456, 0x18DA1C0 },
		{ "container menu item filter", "P1", Kind::Entry, 113674, 0x1EADF60, 0x0, { 0x48, 0x89, 0x5C, 0x24, 0x08 }, 5, 0, 0x0 },
		{ "container menu TakeAll", "P2", Kind::Entry, 113690, 0x1EAF110, 0x0, { 0x40, 0x55, 0x53, 0x56, 0x57 }, 5, 0, 0x0 },
		{ "container menu TransferAllResources", "P2", Kind::Entry, 113692, 0x1EAF5D0, 0x0, { 0x40, 0x55, 0x53, 0x56, 0x57 }, 5, 0, 0x0 },
		{ "container menu transfer", "P2", Kind::Entry, 113697, 0x1EB01A0, 0x0, { 0x44, 0x89, 0x4C, 0x24, 0x20 }, 5, 0, 0x0 },
		{ "quick loot button, corpse", "P2", Kind::Entry, 86513, 0x147CC10, 0x0, { 0x48, 0x89, 0x5C, 0x24, 0x10 }, 5, 0, 0x0 },
		{ "quick loot take one item, corpse", "P2 P3", Kind::Entry, 86514, 0x147D0B0, 0x0, { 0x48, 0x89, 0x5C, 0x24, 0x18 }, 5, 0, 0x0 },
		{ "quick loot button, container", "P2", Kind::Entry, 86559, 0x1480EB0, 0x0, { 0x48, 0x89, 0x5C, 0x24, 0x10 }, 5, 0, 0x0 },
		{ "Actor::RemoveItem", "P3", Kind::Entry, 101136, 0x19480B0, 0x0, { 0x48, 0x89, 0x5C, 0x24, 0x10 }, 5, 0, 0x0 },
		{ "best lootable item (NPC looting)", "P7", Kind::Entry, 63548, 0xB60E50, 0x0, { 0x4C, 0x89, 0x4C, 0x24, 0x20 }, 5, 0, 0x0 },
		{ "Actor::SetLifeState", "P9", Kind::Entry, 100787, 0x190BFF0, 0x0, { 0x48, 0x8B, 0xC4, 0x55, 0x53 }, 5, 0, 0x0 },
		{ "owner lookup inside IsItemShownInUI", "P5", Kind::CallSite, 96189, 0x17321A0, 0x6E, { 0xE8, 0x1D, 0xDE, 0xF0, 0xFE }, 5, 48527, 0x640030 },
		{ "LookupFormByID", "called", Kind::CheckCode, 47401, 0x5DE3B0, 0x0, { 0x89, 0x4C, 0x24, 0x08, 0x53, 0x48, 0x83, 0xEC }, 8, 0, 0x0 },
		{ "PlayerCharacter pointer", "read", Kind::CheckData, 922868, 0x5F43230, 0x0, { 0 }, 0, 0, 0x0 },
		{ "equip manager pointer", "later", Kind::CheckData, 938503, 0x61E2540, 0x0, { 0 }, 0, 0, 0x0 },
		{ "ShowWornItemsKeyword slot", "later", Kind::CheckData, 910131, 0x5EFCB78, 0x0, { 0 }, 0, 0, 0x0 },
		{ "WorkshopArmorRackKeyword slot", "later", Kind::CheckData, 913511, 0x5F0C620, 0x0, { 0 }, 0, 0, 0x0 },
		{ "KeywordSpaceSuit slot", "later", Kind::CheckData, 910853, 0x5F00800, 0x0, { 0 }, 0, 0, 0x0 },
		{ "Actor::IsDead", "later", Kind::CheckCode, 100522, 0x18E4540, 0x0, { 0x44, 0x8B, 0x81, 0xF8, 0x00, 0x00, 0x00, 0x41 }, 8, 0, 0x0 },
		{ "ApplyWornVisibility", "later", Kind::CheckCode, 100540, 0x18E6770, 0x0, { 0x40, 0x55, 0x53, 0x56, 0x57, 0x41, 0x54, 0x41 }, 8, 0, 0x0 },
		{ "IsItemShownInUI", "later", Kind::CheckCode, 96189, 0x17321A0, 0x0, { 0x48, 0x89, 0x5C, 0x24, 0x10, 0x48, 0x89, 0x6C }, 8, 0, 0x0 },
		{ "spare seat in container filter, mode 1", "later", Kind::CheckCode, 113674, 0x1EADF60, 0xC2, { 0xE8, 0xD9, 0xA5, 0x08, 0xFF, 0x84, 0xC0, 0x0F }, 8, 0, 0x0 },
		{ "PlayerCharacter vtable", "later", Kind::CheckData, 452447, 0x4CBC448, 0x0, { 0 }, 0, 0, 0x0 },
		{ "EquipObject wrapper (P8 candidate)", "later", Kind::CheckCode, 101951, 0x19A2780, 0x0, { 0x48, 0x89, 0x5C, 0x24, 0x18, 0x48, 0x89, 0x4C }, 8, 0, 0x0 },
		{ "Papyrus AddItem native (P8 start point)", "later", Kind::CheckCode, 118224, 0x2067EA0, 0x0, { 0x48, 0x89, 0x5C, 0x24, 0x08, 0x48, 0x89, 0x6C }, 8, 0, 0x0 },
		{ "Actor vtable slot 0x134 (mask), only read", "stage 2", Kind::CheckData, 451614, 0x4CB9248, 0x9A0, { 0 }, 0, 0, 0x0 },
	};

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
		if (!Inside(image, at, seat.byteCount)) {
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
}
