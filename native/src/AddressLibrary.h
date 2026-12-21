#pragma once
#include <cstddef>
#include <cstdint>

// Our own reader for the Address Library "format 5" file. No OS calls: the caller supplies the bytes,
// so the same code runs in the game and in the offline test.
//
// Layout (read from the 1.16.244 file):
//   0x00 u32 format (5)      0x04 u32 version[4]     0x14 char module[64]
//   0x54 u32 pointer size    0x58 u32 zero           0x5C u32 count
//   0x60 u32 rva[count], indexed by id, 0 = the id does not exist in this version
namespace swl
{
	class AddressLibrary
	{
	public:
		// Returns nullptr on success, otherwise the reason. The bytes must outlive this object.
		const char* Load(const std::uint8_t* data, std::size_t size, const std::uint16_t (&version)[4]);

		// 0 when the id is out of range or absent. Never falls through to a neighbouring id.
		std::uint32_t Rva(std::uint32_t id) const;

		std::uint32_t Count() const { return count_; }

	private:
		const std::uint8_t* table_ = nullptr;
		std::uint32_t       count_ = 0;
	};
}
