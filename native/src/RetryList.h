#pragma once
#include <cstddef>
#include <cstdint>

namespace swl
{
	// S5 found a body whose cache differs from what it returned (Docs/PLAN-V1.md 3.3).
	struct RepairRequest
	{
		std::uint32_t id = 0;       // actor form id
		std::uint32_t before = 0;   // the cache when the request was made
		std::uint32_t epoch = 0;    // g_loadEpoch at the push (LoadEpoch.h): a request from before a save load is dropped
	};

	// The repair job's pending list (main thread only). One entry per actor, oldest first; full = the oldest goes.
	// An entry is tried once per engine frame (the frame seat S10) until the job says it is done, and dropped after kMaxTries tries.
	class RetryList
	{
	public:
		static constexpr std::size_t   kCapacity = 2048;
		static constexpr std::uint32_t kMaxTries = 600;

		struct Entry
		{
			RepairRequest request;
			std::uint32_t tries = 0;   // tries made so far, including the one in progress
		};

		// A request for an actor already pending changes nothing: the job reads the body afresh on every try, and the
		// first cache is kept for the log line.
		void Add(const RepairRequest& request)
		{
			for (std::size_t i = 0; i < size_; ++i) {
				if (At(i).request.id == request.id) {
					return;
				}
			}
			if (size_ == kCapacity) {
				first_ = (first_ + 1) % kCapacity;
				--size_;
				++dropped_;
			}
			At(size_++) = Entry{ request, 0 };
		}

		// done(entry) -> true when the entry needs nothing more. Returns how many entries expired this call.
		template <class Done>
		std::uint32_t Tick(Done done)
		{
			std::uint32_t expired = 0;
			std::size_t   kept = 0;
			for (std::size_t i = 0; i < size_; ++i) {
				Entry entry = At(i);
				++entry.tries;
				if (done(entry)) {
					continue;
				}
				if (entry.tries >= kMaxTries) {
					++expired;
					continue;
				}
				At(kept++) = entry;
			}
			size_ = kept;
			return expired;
		}

		// Every entry goes; returns how many there were (a save load, LoadEpoch.h). The drop count is kept.
		std::size_t Clear()
		{
			const std::size_t n = size_;
			first_ = 0;
			size_ = 0;
			return n;
		}

		std::size_t   Size() const { return size_; }
		std::uint64_t TakeDropped()
		{
			const std::uint64_t d = dropped_;
			dropped_ = 0;
			return d;
		}

	private:
		Entry& At(std::size_t i) { return entries_[(first_ + i) % kCapacity]; }

		Entry         entries_[kCapacity];
		std::size_t   first_ = 0;
		std::size_t   size_ = 0;
		std::uint64_t dropped_ = 0;
	};
}
