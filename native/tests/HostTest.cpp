// Runs on Linux, without the game: checks every seat in Seats.cpp against Starfield.exe and the address
// library file with the same code the plugin uses, and checks that wrong input is refused.
#include "AddressLibrary.h"
#include "Patch.h"
#include "RateLimit.h"
#include "Ring.h"
#include "Seats.h"
#include "Version.h"

#include <cstdio>
#include <cstring>
#include <fstream>
#include <iterator>
#include <memory>
#include <thread>
#include <vector>

using namespace swl;

static int g_failures = 0;

static void Check(bool ok, const char* what)
{
	std::printf("%s %s\n", ok ? "ok  " : "FAIL", what);
	g_failures += !ok;
}

static std::vector<std::uint8_t> ReadFile(const char* path)
{
	std::ifstream in(path, std::ios::binary);
	return { std::istreambuf_iterator<char>(in), {} };
}

template <class T>
static T Get(const std::vector<std::uint8_t>& data, std::size_t offset)
{
	T value;
	std::memcpy(&value, data.data() + offset, sizeof(value));
	return value;
}

int main(int argc, char** argv)
{
	if (argc != 3) {
		std::puts("usage: HostTest <Starfield.exe> <versionlib-1-16-244-0.bin>");
		return 2;
	}
	const auto exe = ReadFile(argv[1]);
	auto       lib = ReadFile(argv[2]);
	if (exe.size() < 0x1000 || lib.size() < 96) {
		std::puts("FAIL cannot read the input files");
		return 1;
	}

	// Lay the file out the way Windows would map it.
	const auto pe = Get<std::uint32_t>(exe, 0x3C);
	const auto sections = Get<std::uint16_t>(exe, pe + 6);
	const auto optional = pe + 24;
	const auto imageSize = Get<std::uint32_t>(exe, optional + 56);
	std::vector<std::uint8_t> image(imageSize);
	for (std::uint32_t i = 0; i < sections; ++i) {
		const auto header = optional + Get<std::uint16_t>(exe, pe + 20) + i * 40;
		const auto virtualSize = Get<std::uint32_t>(exe, header + 8);
		const auto rva = Get<std::uint32_t>(exe, header + 12);
		const auto rawSize = Get<std::uint32_t>(exe, header + 16);
		const auto raw = Get<std::uint32_t>(exe, header + 20);
		std::memcpy(image.data() + rva, exe.data() + raw, std::min(virtualSize, rawSize));
	}
	const ImageView view{ image.data(), imageSize };

	AddressLibrary library;
	const char*    error = library.Load(lib.data(), lib.size(), kGameVersion);
	Check(!error, error ? error : "address library loads");

	char line[320];
	for (const Seat& seat : kSeats) {
		const bool ok = VerifySeat(seat, library, view, line, sizeof(line));
		Check(ok, line);
	}

	// Kinds must match what Main.cpp and Stubs.asm assume about the order.
	bool order = true;
	for (std::uint32_t i = 0; i < kSeatCount; ++i) {
		const Kind kind = kSeats[i].kind;
		const bool hook = kind == Kind::Entry || kind == Kind::CallSite;
		order &= hook == (i < kHookSeatCount);
		order &= !hook || kSeats[i].byteCount == patch::kPatchSize;
	}
	order &= kSeats[kSeat_ItemOwner].kind == Kind::CallSite && kSeats[kCheck_PlayerPointer].id == 922868 && kSeats[kCheck_LookupForm].id == 47401;
	Check(order, "seat order matches the code that indexes it");

	// No two patches may overlap.
	bool apart = true;
	for (std::uint32_t i = 0; i < kHookSeatCount; ++i) {
		for (std::uint32_t j = 0; j < i; ++j) {
			const auto a = kSeats[i].rva + kSeats[i].offset;
			const auto b = kSeats[j].rva + kSeats[j].offset;
			apart &= (a > b ? a - b : b - a) >= 8;
		}
	}
	Check(apart, "no two patches overlap");

	// Starfield Engine Fixes replaces this vtable slot and needs to find the vanilla pointer there.
	{
		constexpr std::uint32_t kMaskSlot = 0x4CB9BE8;
		const Seat&             slot = kSeats[kCheck_MaskSlot];
		bool                    free = slot.kind == Kind::CheckData && slot.rva + slot.offset == kMaskSlot;
		for (std::uint32_t i = 0; i < kHookSeatCount; ++i) {
			const auto at = kSeats[i].rva + kSeats[i].offset;
			free &= at + patch::kPatchSize <= kMaskSlot || at >= kMaskSlot + 8;
		}
		Check(free, "no patch touches the mask vtable slot 0x4CB9BE8");
		auto& byte = image[kMaskSlot];
		byte ^= 1;
		Check(VerifySeat(slot, library, view, line, sizeof(line)), "a mask slot replaced by another plugin is accepted");
		byte ^= 1;
	}

	// --- things that must be refused ---
	for (const std::uint32_t i : { std::uint32_t{ kSeat_S1_WornSubtract }, std::uint32_t{ kSeat_LootableCount } }) {
		auto& byte = image[kSeats[i].rva + kSeats[i].offset + 1];
		byte ^= 1;
		Check(!VerifySeat(kSeats[i], library, view, line, sizeof(line)), line);
		byte ^= 1;
	}
	{
		Seat wrong = kSeats[kSeat_LootableCount];
		wrong.id += 1;
		Check(!VerifySeat(wrong, library, view, line, sizeof(line)), line);
		wrong.id = 0xFFFFFFFF;
		Check(!VerifySeat(wrong, library, view, line, sizeof(line)), line);
		const ImageView small{ image.data(), 0x1000 };
		Check(!VerifySeat(kSeats[kSeat_LootableCount], library, small, line, sizeof(line)), line);
	}
	{
		AddressLibrary other;
		const auto     refused = [&](std::vector<std::uint8_t> data) { return other.Load(data.data(), data.size(), kGameVersion) != nullptr && other.Rva(96190) == 0; };
		auto           copy = lib;
		copy[0] = 2;
		Check(refused(copy), "library of another format is refused");
		copy = lib;
		copy[12] ^= 1;
		Check(refused(copy), "library of another game version is refused");
		copy = lib;
		copy.resize(copy.size() - 4);
		Check(refused(copy), "truncated library is refused");
		Check(refused(std::vector<std::uint8_t>(lib.begin(), lib.begin() + 50)), "library shorter than its header is refused");
	}

	// --- byte builders ---
	{
		std::uint8_t code[5];
		Check(patch::BuildRelative(code, 0xE8, 0x173245E, 0xF38600) && std::memcmp(code, kSeats[kSeat_S1_WornSubtract].bytes, 5) == 0,
			"BuildRelative reproduces the game's own call");
		Check(!patch::BuildRelative(code, 0xE9, 0x140000000, 0x140000000 + 0x80000005ull), "BuildRelative refuses a target 2 GB away");
		Check(patch::BuildRelative(code, 0xE9, 0x140000000, 0x140000000 + 0x80000004ull), "BuildRelative accepts the last reachable byte");
	}

	// --- ring and rate limits ---
	{
		static Ring<1024> ring;
		ring.Reset();
		constexpr std::uint32_t kThreads = 6, kEach = 200000;
		std::atomic<std::uint32_t> running{ kThreads };
		std::vector<std::thread>   threads;
		std::atomic<std::uint64_t> pushed{ 0 };
		for (std::uint32_t t = 0; t < kThreads; ++t) {
			threads.emplace_back([&, t] {
				for (std::uint32_t n = 1; n <= kEach; ++n) {
					Event e;
					e.thread = t;
					e.x[0] = n;
					e.x[7] = n ^ t;
					pushed += ring.Push(e);
				}
				--running;
			});
		}
		std::uint32_t last[kThreads]{};
		std::uint64_t popped = 0;
		bool          good = true;
		Event         e;
		for (;;) {
			const bool done = running == 0;
			while (ring.Pop(e)) {
				good &= e.thread < kThreads && e.x[7] == (e.x[0] ^ e.thread) && e.x[0] > last[e.thread];
				last[e.thread] = e.x[0];
				++popped;
			}
			if (done) {
				break;
			}
		}
		for (auto& t : threads) {
			t.join();
		}
		Check(good && popped == pushed && popped + ring.Dropped() == std::uint64_t{ kThreads } * kEach, "ring: 6 writers, order kept, nothing torn, drops counted");
	}
	{
		RepeatFilter<64> filter;
		const auto       key = MixKey(MixKey(0, 1), 0xFF001234);
		Check(filter.Allow(key, 5000, 1000) && !filter.Allow(key, 5999, 1000) && filter.Allow(key, 6000, 1000), "repeat filter window");
		PerSecondCap cap;
		int          allowed = 0;
		for (int i = 0; i < 100; ++i) {
			allowed += cap.Allow(1500, 60);
		}
		Check(allowed == 60 && cap.Allow(2000, 60), "per-second cap");
	}

	std::printf("HostTest: %d failure(s)\n", g_failures);
	return g_failures != 0;
}
