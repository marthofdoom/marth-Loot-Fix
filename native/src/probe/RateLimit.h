#pragma once
#include <atomic>
#include <cstddef>
#include <cstdint>

namespace swl
{
	inline std::uint64_t MixKey(std::uint64_t hash, std::uint64_t value)
	{
		hash ^= value + 0x9E3779B97F4A7C15ull + (hash << 6) + (hash >> 2);
		hash *= 0xFF51AFD7ED558CCDull;
		return hash ^ (hash >> 33);
	}

	// Drops repeats of the same key inside a time window. Lock-free: racing threads or two keys sharing a
	// slot cause an extra line in the log. A first line can only go missing if two keys share slot and 31-bit tag.
	template <std::size_t Slots>
	class RepeatFilter
	{
		static_assert((Slots & (Slots - 1)) == 0, "slot count must be a power of two");

	public:
		bool Allow(std::uint64_t key, std::uint32_t nowMs, std::uint32_t windowMs)
		{
			auto&               slot = slots_[key & (Slots - 1)];
			const std::uint32_t tag = static_cast<std::uint32_t>(key >> 32) | 1u;  // never 0, 0 = empty slot
			const std::uint64_t seen = slot.load(std::memory_order_relaxed);
			if (static_cast<std::uint32_t>(seen >> 32) == tag && nowMs - static_cast<std::uint32_t>(seen) < windowMs) {
				return false;
			}
			slot.store((std::uint64_t{ tag } << 32) | nowMs, std::memory_order_relaxed);
			return true;
		}

	private:
		std::atomic<std::uint64_t> slots_[Slots]{};
	};

	// At most `limit` events per second for one seat.
	class PerSecondCap
	{
	public:
		bool Allow(std::uint32_t nowMs, std::uint32_t limit)
		{
			const std::uint32_t second = nowMs / 1000;
			std::uint64_t       seen = state_.load(std::memory_order_relaxed);
			for (;;) {
				const bool          same = static_cast<std::uint32_t>(seen >> 32) == second;
				const std::uint32_t used = same ? static_cast<std::uint32_t>(seen) : 0;
				if (used >= limit) {
					return false;
				}
				if (state_.compare_exchange_weak(seen, (std::uint64_t{ second } << 32) | (used + 1), std::memory_order_relaxed)) {
					return true;
				}
			}
		}

	private:
		std::atomic<std::uint64_t> state_{ 0 };
	};
}
