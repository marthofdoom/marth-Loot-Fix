#pragma once
#include <cstddef>
#include <cstdint>

namespace swl
{
	// A small table of {actor form id, value} for the main thread, in static storage, for the raw death masks S5 notes
	// (Clothes.cpp). The first value noted for an id is kept (later notes for the same id are ignored). An entry goes
	// at the next Tick once it is older than kMaxAgeMs of real time AND older than kMaxAgeFrames engine frames (fix round 4):
	// real time so it does not outlive a load that runs few frames, frames so a slow stretch (hitches, a long frame)
	// does not drop a note its job has not had a frame to take. When the table is full the oldest entry makes room,
	// and that is counted (TakeEvicted).
	template <std::size_t Capacity>
	class IdTable
	{
	public:
		static constexpr std::uint64_t kMaxAgeMs = 2000;
		static constexpr std::uint64_t kMaxAgeFrames = 120;

		void Add(std::uint32_t id, std::uint32_t value, std::uint64_t nowMs, std::uint64_t frame)
		{
			Slot* free = nullptr;
			Slot* oldest = nullptr;
			for (Slot& s : slots_) {
				if (s.used && s.id == id) {
					return;  // the first one is kept
				}
				if (!s.used && !free) {
					free = &s;
				}
				if (s.used && (!oldest || s.bornMs < oldest->bornMs)) {
					oldest = &s;
				}
			}
			if (!free) {
				++evicted_;
			}
			Slot* const into = free ? free : oldest;
			*into = Slot{ id, value, nowMs, frame, true };
		}

		// Test only (HostTest): the plugin uses Take.
		bool Find(std::uint32_t id, std::uint32_t* value = nullptr) const
		{
			for (const Slot& s : slots_) {
				if (s.used && s.id == id) {
					if (value) {
						*value = s.value;
					}
					return true;
				}
			}
			return false;
		}

		// Find and remove.
		bool Take(std::uint32_t id, std::uint32_t& value)
		{
			for (Slot& s : slots_) {
				if (s.used && s.id == id) {
					value = s.value;
					s.used = false;
					return true;
				}
			}
			return false;
		}

		// Every entry goes; returns how many there were (a save load, LoadEpoch.h).
		std::size_t Clear()
		{
			std::size_t n = 0;
			for (Slot& s : slots_) {
				n += s.used ? 1 : 0;
				s.used = false;
			}
			return n;
		}

		void Tick(std::uint64_t nowMs, std::uint64_t frame)
		{
			for (Slot& s : slots_) {
				if (s.used && nowMs - s.bornMs > kMaxAgeMs && frame - s.bornFrame > kMaxAgeFrames) {
					s.used = false;
				}
			}
		}

		std::uint64_t TakeEvicted()
		{
			const std::uint64_t e = evicted_;
			evicted_ = 0;
			return e;
		}

	private:
		struct Slot
		{
			std::uint32_t id = 0;
			std::uint32_t value = 0;
			std::uint64_t bornMs = 0;
			std::uint64_t bornFrame = 0;
			bool          used = false;
		};

		Slot          slots_[Capacity];
		std::uint64_t evicted_ = 0;
	};
}
