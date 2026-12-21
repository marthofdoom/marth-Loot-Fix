#include "AddressLibrary.h"

#include <cstring>

namespace swl
{
	namespace
	{
		constexpr std::size_t   kHeaderSize = 96;
		constexpr std::uint32_t kFormat = 5;

		std::uint32_t U32(const std::uint8_t* p)
		{
			std::uint32_t v;
			std::memcpy(&v, p, sizeof(v));
			return v;
		}
	}

	const char* AddressLibrary::Load(const std::uint8_t* data, std::size_t size, const std::uint16_t (&version)[4])
	{
		table_ = nullptr;
		count_ = 0;

		if (!data || size < kHeaderSize) {
			return "file is shorter than the 96-byte header";
		}
		if (U32(data) != kFormat) {
			return "format is not 5";
		}
		for (int i = 0; i < 4; ++i) {
			if (U32(data + 4 + i * 4) != version[i]) {
				return "file is for another game version";
			}
		}
		static constexpr char kModule[] = "Starfield.exe";
		if (std::memcmp(data + 20, kModule, sizeof(kModule)) != 0) {
			return "file is for another module";
		}
		if (U32(data + 84) != 8) {
			return "pointer size is not 8";
		}
		const std::uint32_t count = U32(data + 92);
		if (count == 0 || size != kHeaderSize + std::size_t{ count } * 4) {
			return "file size does not match its entry count";
		}
		table_ = data + kHeaderSize;
		count_ = count;
		return nullptr;
	}

	std::uint32_t AddressLibrary::Rva(std::uint32_t id) const
	{
		return id < count_ ? U32(table_ + std::size_t{ id } * 4) : 0;
	}
}
