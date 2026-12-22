#pragma once
#include <cstdint>

namespace swl
{
	// The gate of the frame seat S10 (Docs/PLAN-THREADING.md 2.1 and 4.2). No OS calls: the seat passes in the engine's
	// main thread id (0x5E71700), its own thread id and the engine frame counter (0x58D5870); HostTest drives it alone.
	//
	// Run: the engine's main thread, in a frame the jobs have not run in yet; the frame is claimed before they run.
	// SameFrame: that frame already ran (a main-loop pass abandoned before its increment). NotMain: the main thread id
	// is 0 or another thread called; the frame is not claimed. Frames are compared for inequality only (the counter
	// may wrap). Only the seat calls it, and by reading only the main loop's thread reaches the seat.
	class FrameGate
	{
	public:
		enum class Result : std::uint8_t
		{
			Run,
			SameFrame,
			NotMain,
		};

		Result Step(std::uint32_t mainId, std::uint32_t threadId, std::uint32_t frame)
		{
			++calls_;
			if (mainId == 0 || threadId != mainId) {
				++notMain_;
				return Result::NotMain;
			}
			if (have_ && frame == last_) {
				++sameFrame_;
				return Result::SameFrame;
			}
			have_ = true;
			last_ = frame;
			++frames_;
			return Result::Run;
		}

		std::uint64_t Calls() const { return calls_; }
		std::uint64_t Frames() const { return frames_; }
		std::uint64_t SameFrames() const { return sameFrame_; }
		std::uint64_t NotMainCalls() const { return notMain_; }

	private:
		bool          have_ = false;
		std::uint32_t last_ = 0;
		std::uint64_t calls_ = 0;
		std::uint64_t frames_ = 0;
		std::uint64_t sameFrame_ = 0;
		std::uint64_t notMain_ = 0;
	};
}
