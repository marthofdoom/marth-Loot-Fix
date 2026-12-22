#pragma once
#include <atomic>
#include <cstddef>
#include <cstdint>

namespace swl
{
	// Bounded multi-producer, single-consumer queue in static storage. Push never waits and never allocates, so it
	// may be called under engine locks on any thread; when the ring is full the item is dropped and counted.
	// Pop is for the one consumer (the main thread, in the frame seat S10).
	template <class T, std::size_t Capacity>
	class MpscQueue
	{
		static_assert((Capacity & (Capacity - 1)) == 0, "capacity must be a power of two");

	public:
		MpscQueue() { Reset(); }

		// Only while no producer can run.
		void Reset()
		{
			for (std::size_t i = 0; i < Capacity; ++i) {
				cells_[i].sequence.store(i, std::memory_order_relaxed);
			}
			head_.store(0, std::memory_order_relaxed);
			tail_ = 0;
			dropped_.store(0, std::memory_order_release);
		}

		bool Push(const T& item)
		{
			std::uint64_t position = head_.load(std::memory_order_relaxed);
			for (;;) {
				Cell&      cell = cells_[position & (Capacity - 1)];
				const auto sequence = cell.sequence.load(std::memory_order_acquire);
				const auto difference = static_cast<std::int64_t>(sequence - position);
				if (difference == 0) {
					if (head_.compare_exchange_weak(position, position + 1, std::memory_order_relaxed)) {
						cell.item = item;
						cell.sequence.store(position + 1, std::memory_order_release);
						return true;
					}
				} else if (difference < 0) {
					dropped_.fetch_add(1, std::memory_order_relaxed);
					return false;
				} else {
					position = head_.load(std::memory_order_relaxed);
				}
			}
		}

		bool Pop(T& item)
		{
			Cell& cell = cells_[tail_ & (Capacity - 1)];
			if (cell.sequence.load(std::memory_order_acquire) != tail_ + 1) {
				return false;
			}
			item = cell.item;
			cell.sequence.store(tail_ + Capacity, std::memory_order_release);
			++tail_;
			return true;
		}

		// Read and clear the drop count (consumer only).
		std::uint64_t TakeDropped() { return dropped_.exchange(0, std::memory_order_relaxed); }

	private:
		struct Cell
		{
			std::atomic<std::uint64_t> sequence{ 0 };
			T                          item{};
		};

		Cell                                   cells_[Capacity];
		alignas(64) std::atomic<std::uint64_t> head_{ 0 };
		alignas(64) std::uint64_t              tail_ = 0;
		alignas(64) std::atomic<std::uint64_t> dropped_{ 0 };
	};
}
