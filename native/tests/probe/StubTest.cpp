// Proves, outside the game, that a patched seat is invisible to the code around it:
// the observer sees the right registers, the original receives every register, stack argument, rsp and
// return address unchanged, its result comes back, and the stack can be walked and unwound through a stub.
#include "Patch.h"
#include "Probes.h"

#include <Windows.h>

#include <cstdio>
#include <cstring>
#include <stdexcept>

extern "C"
{
	struct alignas(16) Registers
	{
		std::uint64_t rax, rcx, rdx, r8, r9, r10, r11, rsp, ret, arg5, arg9, pad;
		std::uint8_t  xmm[6][16];
	};
	static_assert(offsetof(Registers, xmm) == 0x60);

	Registers g_before{};
	Registers g_after{};

	std::uint64_t g_swlNext[swl::kStubSeatCount]{};
	std::uint64_t TestTarget();
	std::uint64_t TestCall(std::uint64_t address);
}

namespace
{
	int           g_failures = 0;
	std::uint32_t g_expectedSeat = 0;
	int           g_observed = 0;
	bool          g_throw = false;

	void Check(bool ok, const char* what, std::uint32_t seat)
	{
		if (!ok) {
			std::printf("FAIL seat %u: %s\n", seat, what);
			++g_failures;
		}
	}

	std::uint8_t* AllocateNear(std::uint64_t anchor)
	{
		for (std::uint64_t step = 0x10000; step < 0x40000000; step += 0x10000) {
			if (void* p = VirtualAlloc(reinterpret_cast<void*>((anchor & ~0xFFFFull) + step), 0x1000, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE)) {
				return static_cast<std::uint8_t*>(p);
			}
		}
		return nullptr;
	}

	__declspec(noinline) std::uint64_t Thrower()
	{
		if (g_throw) {
			throw std::runtime_error("from behind the stub");
		}
		return 7;
	}
}

extern "C" void SwlObserveChecked(const swl::StubContext* c, std::uint32_t seat)
{
	++g_observed;
	Check(seat == g_expectedSeat, "seat number", seat);
	if (g_throw) {
		return;
	}
	Check(std::memcmp(c, &g_before, 7 * 8) == 0, "observer sees the integer registers", seat);
	Check(std::memcmp(c->xmm, g_before.xmm, sizeof(c->xmm)) == 0, "observer sees xmm0-5", seat);

	void*        frames[32];
	const USHORT count = RtlCaptureStackBackTrace(0, 32, frames, nullptr);
	bool         found = false;
	for (USHORT i = 0; i < count; ++i) {
		found |= reinterpret_cast<std::uint64_t>(frames[i]) == *reinterpret_cast<const std::uint64_t*>(c->rsp);
	}
	Check(found, "stack walk reaches the caller through the stub", seat);
}

__declspec(noinline) static void RunSeat(std::uint32_t seat, std::uint64_t entry, bool callSite, int observers = 1)
{
	std::memset(&g_after, 0, sizeof(g_after));
	g_expectedSeat = seat;
	g_observed = 0;
	const std::uint64_t result = TestCall(entry);
	Check(g_observed == observers, "observer ran the expected number of times", seat);
	Check(result == 0x1122334455667788ull, "result of the original comes back", seat);
	Check(std::memcmp(&g_after, &g_before, 7 * 8) == 0, "original sees the integer registers", seat);
	Check(std::memcmp(g_after.xmm, g_before.xmm, sizeof(g_after.xmm)) == 0, "original sees xmm0-5", seat);
	if (!callSite) {
		Check(g_after.arg5 == 0x5555 && g_after.arg9 == 0x9999, "stack arguments", seat);
	}
	Check(*reinterpret_cast<std::uint64_t*>(&g_after.ret) != 0, "return address", seat);
}

int main()
{
	using namespace swl;
	auto* bytes = reinterpret_cast<std::uint8_t*>(&g_before);
	for (std::size_t i = 0; i < sizeof(g_before); ++i) {
		bytes[i] = static_cast<std::uint8_t>(i * 37 + 11);
	}

	const auto    target = reinterpret_cast<std::uint64_t>(&TestTarget);
	std::uint8_t* pool = AllocateNear(target);
	Check(pool && patch::IsWritableCode(pool, 0x1000), "near pool", 0);
	if (!pool) {
		return 1;
	}

	static const std::uint8_t kExpected[5] = { 0x48, 0x89, 0x5C, 0x24, 0x18 };
	Check(std::memcmp(&TestTarget, kExpected, 5) == 0, "dummy target prologue", 0);

	// Undisturbed baseline, through the same RunSeat frame so that rsp is comparable.
	RunSeat(0, target, false, 0);
	const Registers baseline = g_after;

	std::uint8_t* gateway = pool;
	std::uint8_t* jump = pool + 32;
	std::uint8_t* caller = pool + 64;
	patch::WriteGateway(gateway, kExpected, target + 5);

	for (std::uint32_t seat = 0; seat < kStubSeatCount; ++seat) {
		// Entry patch on the target, exactly as Main.cpp does it.
		g_swlNext[seat] = reinterpret_cast<std::uint64_t>(gateway);
		patch::WriteAbsoluteJump(jump, g_swlStubs[seat]);
		std::uint8_t code[5];
		Check(patch::BuildRelative(code, 0xE9, target, reinterpret_cast<std::uint64_t>(jump)), "reach", seat);
		Check(patch::ReplaceBytes(&TestTarget, kExpected, code, 5, 0), "write entry", seat);
		RunSeat(seat, target, false);
		Check(g_after.rsp == baseline.rsp && g_after.ret == baseline.ret, "same rsp and return address as without a patch", seat);
		Check(!patch::ReplaceBytes(&TestTarget, kExpected, code, 5, 0), "a changed seat is not written again", seat);
		Check(patch::ReplaceBytes(&TestTarget, code, kExpected, 5, 0), "undo entry", seat);

		// Call-site patch: a small caller whose E8 goes to the stub, which continues in the original callee.
		g_swlNext[seat] = target;
		static const std::uint8_t kPrologue[4] = { 0x48, 0x83, 0xEC, 0x28 };
		static const std::uint8_t kEpilogue[5] = { 0x48, 0x83, 0xC4, 0x28, 0xC3 };
		std::memcpy(caller, kPrologue, 4);
		Check(patch::BuildRelative(code, 0xE8, reinterpret_cast<std::uint64_t>(caller) + 4, reinterpret_cast<std::uint64_t>(jump)), "reach", seat);
		std::memcpy(caller + 4, code, 5);
		std::memcpy(caller + 9, kEpilogue, 5);
		FlushInstructionCache(GetCurrentProcess(), pool, 0x1000);
		RunSeat(seat, reinterpret_cast<std::uint64_t>(caller), true);
		Check(g_after.ret == reinterpret_cast<std::uint64_t>(caller) + 9, "return address is the original call site", seat);
	}

	// An exception thrown behind the stub is caught in front of it.
	g_throw = true;
	g_expectedSeat = 3;
	g_swlNext[3] = reinterpret_cast<std::uint64_t>(&Thrower);
	bool caught = false;
	try {
		reinterpret_cast<std::uint64_t (*)()>(g_swlStubs[3])();
	} catch (const std::runtime_error&) {
		caught = true;
	}
	Check(caught, "exception passes the stub", 3);

	std::printf(g_failures ? "StubTest: %d FAILURES\n" : "StubTest: all passed (%d failures)\n", g_failures);
	return g_failures != 0;
}
