// Runs on Linux, without the game. Checks every seat, called function, global and engine range in Seats.cpp against
// Starfield.exe and the address library with the same code the plugin uses, checks that wrong input is refused, and
// tests the parts of the plugin that are plain logic: the rule for the dead, Eligible, the S9 entry search, the
// repair list, the queues, the frame seat's gate, the INI and the suit table.
#include "AddressLibrary.h"
#include "ClothesWatch.h"
#include "Eligible.h"
#include "FrameGate.h"
#include "Game.h"
#include "IdTable.h"
#include "LoadEpoch.h"
#include "LoadWatch.h"
#include "LootSearch.h"
#include "MaskRule.h"
#include "Patch.h"
#include "Queue.h"
#include "RetryList.h"
#include "SeatCheck.h"
#include "Seats.h"
#include "Settings.h"
#include "StTable.h"
#include "SuitFamily.h"
#include "Version.h"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <initializer_list>
#include <iterator>
#include <memory>
#include <string>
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

// ---------------------------------------------------------------- seats against the exe

static void TestSeats(const char* exePath, const char* libPath)
{
	const auto exe = ReadFile(exePath);
	auto       lib = ReadFile(libPath);
	if (exe.size() < 0x1000 || lib.size() < 96) {
		Check(false, "cannot read the input files");
		return;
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

	char line[400];
	for (const Seat& seat : kSeats) {
		Check(VerifySeat(seat, library, view, line, sizeof(line)), line);
	}
	for (const Range& range : kRanges) {
		Check(VerifyRange(range, library, view, line, sizeof(line)), line);
	}

	// Which core equips and which unequips (fix round 1, bug A): the console's EquipItem (0xC3B320) and UnequipItem
	// (0xC3C070) call the two workers directly, and each core calls the same worker as its console command.
	{
		const auto callsAt = [&](std::uint32_t site, std::uint32_t target) {
			if (site + 5 > imageSize || image[site] != 0xE8) {
				return false;
			}
			std::int32_t rel;
			std::memcpy(&rel, image.data() + site + 1, 4);
			return static_cast<std::uint32_t>(static_cast<std::int64_t>(site) + 5 + rel) == target;
		};
		// lea reg, [rip + rel32] at `site` names `target` (the console command table is filled this way, 0xBFD90).
		const auto leaAt = [&](std::uint32_t site, std::uint8_t modrm, std::uint32_t target) {
			if (site + 7 > imageSize || image[site] != 0x48 || image[site + 1] != 0x8D || image[site + 2] != modrm) {
				return false;
			}
			std::int32_t rel;
			std::memcpy(&rel, image.data() + site + 3, 4);
			return static_cast<std::uint32_t>(static_cast<std::int64_t>(site) + 7 + rel) == target;
		};
		const auto nameAt = [&](std::uint32_t rva, const char* name) { return rva < imageSize && std::strcmp(reinterpret_cast<const char*>(image.data() + rva), name) == 0; };
		Check(leaAt(0xC9203, 0x05, 0x4BBE7C8) && nameAt(0x4BBE7C8, "EquipItem") && leaAt(0xC925F, 0x15, 0xC3B320) &&
		          leaAt(0xC92A2, 0x05, 0x4BBE410) && nameAt(0x4BBE410, "UnequipItem") && leaAt(0xC92FE, 0x15, 0xC3C070),
			"console command table: EquipItem runs 0xC3B320, UnequipItem runs 0xC3C070");
		const std::uint32_t equip = kSeats[kFn_Equip].At(), unequip = kSeats[kFn_Unequip].At();
		Check(callsAt(0xC3BB58, 0x19A47D0) && callsAt(equip + 0x251, 0x19A47D0),
			"Equip (0x19A20C0) calls the worker of the console's EquipItem (0x19A47D0, at 0x19A2311 and 0xC3BB58)");
		Check(callsAt(0xC3C3DA, 0x19A66B0) && callsAt(unequip + 0x11F, 0x19A66B0),
			"Unequip (0x19A2780) calls the worker of the console's UnequipItem (0x19A66B0, at 0x19A289F and 0xC3C3DA)");
		Check(callsAt(0x19A38BD, unequip) && callsAt(0xB67191, unequip),
			"the equip toggle (0x19A38BD) and TESObjectREFR::RemoveItem (0xB67191) take worn pieces off through Unequip");
		Check(callsAt(0x19481DC, equip), "Actor::RemoveItem equips a living actor's next weapon through Equip (0x19481DC)");
		Check(callsAt(0x19480DB, 0xB66680) && callsAt(0xC1EB18, 0xB665D0),
			"Actor::RemoveItem's base removal is 0xB66680; the console's RemoveItem builds its request with 0xB665D0");
		// The console's RemoveItem: request (out, &handle, count, reason 0, destination 0, 0, 0) -> xor r9d, r9d and
		// three stack arguments from r14, which is 0 on both paths there (0xC1EA8E, 0xC1EAE0), before the call at 0xC1EB18.
		const std::uint8_t consoleRequest[] = { 0x4C, 0x89, 0x74, 0x24, 0x30, 0x4C, 0x89, 0x74, 0x24, 0x28, 0x4C, 0x89, 0x74, 0x24, 0x20, 0x45, 0x33, 0xC9 };
		Check(std::memcmp(image.data() + 0xC1EAFA, consoleRequest, sizeof(consoleRequest)) == 0,
			"the console's RemoveItem passes reason 0 and no destination, drop position or rotation (0xC1EAFA)");
		// TESObjectREFR::RemoveItem drops into the world only for reasons 3 and 0x2D (0xB674B5 to 0xB674C0).
		const std::uint8_t dropReasons[] = { 0x8B, 0x40, 0x20, 0x83, 0xF8, 0x03, 0x74, 0x09, 0x83, 0xF8, 0x2D };
		Check(std::memcmp(image.data() + 0xB674B5, dropReasons, sizeof(dropReasons)) == 0,
			"TESObjectREFR::RemoveItem drops into the world only for reasons 3 and 0x2D (0xB674B5)");

		// Fix round 2, finding 3: how a removal picks its entries. Without a handle: by {object, instance} when the
		// request names an instance (0xB7C5E4 -> 0xB89FD0), by object alone when it does not (0xB7C642 -> 0xB8A8C0,
		// whose loop compares only the object: cmp [rdx+rsi], rcx at 0xB8A933). With a handle: 0xB67AEE -> 0xB89690.
		// The per-entry visitor makes and releases the entry's handle as the strip does (0xB8F598, 0xB8F690).
		const std::uint8_t compareObject[] = { 0x48, 0x39, 0x0C, 0x32 };  // cmp [rdx+rsi], rcx
		Check(callsAt(0xB7C5E4, 0xB89FD0) && callsAt(0xB7C642, 0xB8A8C0) && std::memcmp(image.data() + 0xB8A933, compareObject, sizeof(compareObject)) == 0 &&
		          callsAt(0xB67AEE, 0xB89690) && callsAt(0xB8974F, 0x63F060),
			"RemoveItem without a handle and without an instance matches entries by object alone (0xB8A8C0); with a handle it resolves the entry and takes only equal ones (0xB89690, 0x63F060)");
		Check(callsAt(0xB8F598, kSeats[kFn_MakeItemHandle].At()) && callsAt(0xB8F690, kSeats[kFn_ReleaseItemHandle].At()),
			"the per-entry removal step makes and releases the entry's stack handle with 0x63CF10 / 0x63D720 (0xB8F598, 0xB8F690)");
		Check(callsAt(0xB67191, unequip) && image[0xB6721E] == 0x48 && image[0xB6721F] == 0x8B && image[0xB67220] == 0xCB,
			"the per-entry step unequips (0xB67191) and goes on with the same entry pointer (mov rcx, rbx at 0xB6721E)");
		// Simplification (strip by the worn entry): the strip names the still-worn entry and does not unequip first.
		// The handle walk starts at index 0 (xor r15d, r15d at 0xB896C5), compares each entry (rcx = rbx at 0xB8974C)
		// with the resolved one by 0x63F060, and loops while the visitor asks for more (cmp r14d, 1 / je 0xB896D0 at
		// 0xB89F95). 0x63F060 compares the object first (mov rax, [rdx] / cmp [rcx], rax at 0x63F07F, 0x63F096) and of
		// the flags only 0x20 (test al, 0x20 at 0x63F0AB): an earlier entry of another object is never taken, and the
		// worn bits do not tell entries apart. The per-entry step tests worn (test byte [rdx+0x20], 7 at 0xB6710D),
		// compares the request count with the stack total (cmp [rax+0x1C], ecx at 0xB6714F) and passes the entry
		// itself (mov r8, rbx at 0xB6717A) to Unequip.
		{
			const auto bytesAt = [&](std::uint32_t rva, std::initializer_list<std::uint8_t> b) {
				return rva + b.size() <= imageSize && std::memcmp(image.data() + rva, b.begin(), b.size()) == 0;
			};
			Check(bytesAt(0xB896C5, { 0x45, 0x33, 0xFF }) && bytesAt(0xB8974C, { 0x48, 0x8B, 0xCB }) &&
			          bytesAt(0xB89F95, { 0x41, 0x83, 0xFE, 0x01, 0x0F, 0x84, 0x31, 0xF7, 0xFF, 0xFF }),
				"removal by handle walks the list from index 0, each entry against the resolved one by 0x63F060 (0xB896C5, 0xB8974C, 0xB89F95)");
			Check(bytesAt(0x63F07F, { 0x48, 0x8B, 0x02 }) && bytesAt(0x63F096, { 0x48, 0x39, 0x01 }) && bytesAt(0x63F0AB, { 0xA8, 0x20 }),
				"0x63F060 compares the object first and of the entry flags only 0x20, not the worn bits (0x63F096, 0x63F0AB)");
			// A stacked worn entry (owner ruling 2026-12-21): the strip's count of 1 is below the stack total, so the step
			// skips the unequip (jb 0xB67196 at 0xB67152) and the entry stays worn; the handle path passes 0 as the walk's
			// fourth argument (xor r9d, r9d at 0xB67AE3), so the walk does not split the stack into an unworn copy
			// (cmp byte [rsp+0x148], 0 / je 0xB89FB2 at 0xB89768) and visits the entry itself (0xB89FB2 -> 0xB8F540).
			Check(bytesAt(0xB67152, { 0x72, 0x42 }) && bytesAt(0xB67AE3, { 0x45, 0x33, 0xC9 }) &&
			          bytesAt(0xB89768, { 0x80, 0xBC, 0x24, 0x48, 0x01, 0x00, 0x00, 0x00, 0x0F, 0x84, 0x3C, 0x08, 0x00, 0x00 }) && callsAt(0xB89FBD, 0xB8F540),
				"a count below the stack total skips the unequip (0xB67152); the handle walk visits the named entry itself, unsplit (0xB67AE3, 0xB89768, 0xB89FBD)");
			// Fix round "stacked spare unequipped": the strip then unequips the rest of the stack with the same Unequip.
			// Its worker 0x19A66B0 re-equips other items only for the player: dil is cleared at 0x19A66F1 (xor dil, dil),
			// set at 0x19A67E7 (mov dil, 1) only after cmp r14, [0x5E61438] / jne at 0x19A67D7, and test dil, dil / je
			// 0x19A6E1E at 0x19A68EA skips the re-equip loop (Equip at 0x19A6AF1) otherwise.
			Check(callsAt(0x19A289F, 0x19A66B0) && bytesAt(0x19A66F1, { 0x40, 0x32, 0xFF }) &&
			          bytesAt(0x19A67D7, { 0x4C, 0x3B, 0x35, 0x5A, 0xAC, 0x4B, 0x04, 0x75, 0x0A }) && bytesAt(0x19A67E7, { 0x40, 0xB7, 0x01 }) &&
			          bytesAt(0x19A68EA, { 0x40, 0x84, 0xFF, 0x0F, 0x84, 0x2B, 0x05, 0x00, 0x00 }) && callsAt(0x19A6AF1, kSeats[kFn_Equip].At()),
				"Unequip's worker re-equips other items only for the player (0x19A66F1, 0x19A67D7, 0x19A67E7, 0x19A68EA; Equip at 0x19A6AF1)");
			// Self-test run 5 (T09 exempts these removals by their return address 0xB661D0): the outfit reset 0xB5F8F0
			// calls 0xB660B0 (0xB5FA6F), which collects the entries with extra 0x86 (0xB7B7B0 from 0xB660F0; mov dl, 0x86
			// and the extra lookup at 0xB7B850/0xB7B855) and removes one copy of each, reason 0 (the qword 1 at
			// [rbp+3] fills count 1 and reason 0), no destination (r13 = 0 at [rbp+0xF]), through RemoveItem (vfunc
			// +0x458 at 0xB661CA).
			Check(callsAt(0xB5FA6F, 0xB660B0) && callsAt(0xB660F0, 0xB7B7B0) && bytesAt(0xB7B850, { 0xB2, 0x86 }) && callsAt(0xB7B855, 0x347170) &&
			          bytesAt(0xB660D8, { 0x45, 0x33, 0xED }) && bytesAt(0xB661A7, { 0x48, 0xC7, 0x45, 0x03, 0x01, 0x00, 0x00, 0x00 }) &&
			          bytesAt(0xB661AF, { 0x4C, 0x89, 0x6D, 0x0F }) && bytesAt(0xB661CA, { 0xFF, 0x90, 0x58, 0x04, 0x00, 0x00 }),
				"the outfit reset removes one copy of each outfit entry, reason 0, no destination, by RemoveItem returning to 0xB661D0 (0xB5FA6F, 0xB660B0)");
			Check(bytesAt(0xB6710D, { 0xF6, 0x42, 0x20, 0x07 }) && bytesAt(0xB6714C, { 0x48, 0x8B, 0x07, 0x39, 0x48, 0x1C }) &&
			          bytesAt(0xB6717A, { 0x4C, 0x8B, 0xC3 }),
				"the per-entry step unequips a worn entry when the count covers its stack, passing the entry itself (0xB6710D, 0xB6714F, 0xB6717A)");
			// Removal stops once the count is met: the per-stack take lowers the request's remaining count
			// (sub [rax+0x1C], r8d at 0xB673A5), and the per-entry step returns 0 when its flag is 1 and that count is
			// <= 0 (cmp ecx, 1 / cmp [rax+0x1C], 0 / mov [rdx], 0 from 0xB67352, then reads the 0 back at 0xB67366).
			Check(bytesAt(0xB673A5, { 0x44, 0x29, 0x40, 0x1C }) &&
			          bytesAt(0xB67352, { 0x83, 0xF9, 0x01, 0x75, 0x1E, 0x48, 0x8B, 0x07, 0x83, 0x78, 0x1C, 0x00, 0x7F, 0x15,
			                                0xC7, 0x02, 0x00, 0x00, 0x00, 0x00, 0x48, 0x8B, 0x47, 0x28, 0x8B, 0x00 }),
				"removal stops after the count is met: the take lowers it (0xB673A5), the per-entry step then returns 0 (0xB67352..0xB67360)");
			// Fix round "clothes after the outfit reset": the reset 0xB5F8F0 ends in 0x12D4B20 (call at 0xB5FC2D), which
			// visits the inventory (0x12DBD10 from 0x12D4D58; that walk takes worn ARMO entries only: cmp byte
			// [rcx+0x2E], 0x22 at 0x12DBD7E, test byte [rsi+rax+0x20], 7 at 0x12DBD88), unequips through Unequip
			// (0x12D4EDA) and equips through Equip (0x12D5AC9). The outfit equip 0x18F8170 equips the entries whose extra
			// 0x86 names the outfit (mov dl, 0x86 / extra lookup at 0x18F82A0/0x18F82A5; Equip at 0x18F8369).
			Check(callsAt(0xB5FC2D, 0x12D4B20) && callsAt(0x12D4D58, 0x12DBD10) && bytesAt(0x12DBD7E, { 0x80, 0x79, 0x2E, 0x22 }) &&
			          bytesAt(0x12DBD88, { 0xF6, 0x44, 0x06, 0x20, 0x07 }) && callsAt(0x12D4EDA, unequip) && callsAt(0x12D5AC9, equip) &&
			          bytesAt(0x18F82A0, { 0xB2, 0x86 }) && callsAt(0x18F82A5, 0x347170) && callsAt(0x18F8369, equip),
				"the outfit reset ends in 0x12D4B20 (0xB5FC2D): worn-ARMO walk (0x12DBD10), Unequip at 0x12D4EDA, Equip at 0x12D5AC9; outfit equip by extra 0x86 (0x18F8170)");
		}

		// Fix round 3, finding 5/6: the mask function returns 0 only when it has no 3D. Past the dead early-out it asks
		// vfunc +0x560 (the 3D) and, when that is null (cmp [rax], r12 / je at 0x18E56CD), clears dil and returns r15d,
		// which is 0 on that path (0x18E5715 -> 0x18E6642). Every computed result has bit 1 or bit 8 (0x18E61B4).
		{
			const std::uint8_t noThreeD[] = { 0x48, 0x8B, 0x06, 0x48, 0x8D, 0x55, 0xB0, 0x48, 0x8B, 0xCE, 0xFF, 0x90, 0x60, 0x05, 0x00, 0x00, 0x41,
				0xBE, 0x01, 0x00, 0x00, 0x00, 0x44, 0x89, 0xB5, 0xC8, 0x00, 0x00, 0x00, 0x4C, 0x39, 0x20, 0x74, 0x06, 0x41, 0x0F, 0xB6, 0xFE,
				0xEB, 0x03, 0x40, 0x32, 0xFF };
			const std::uint8_t toReturn[] = { 0x40, 0x84, 0xFF, 0x0F, 0x84, 0x24, 0x0F, 0x00, 0x00 };
			const std::uint8_t returnR15[] = { 0x41, 0x8B, 0xC7 };
			Check(std::memcmp(image.data() + 0x18E56B0, noThreeD, sizeof(noThreeD)) == 0 && std::memcmp(image.data() + 0x18E5715, toReturn, sizeof(toReturn)) == 0 &&
			          std::memcmp(image.data() + 0x18E6642, returnR15, sizeof(returnR15)) == 0,
				"the mask function returns 0 only with no 3D (vfunc +0x560 null at 0x18E56CD, return of r15d = 0 at 0x18E6642)");
		}

		// Fix round 2, open item R6: every caller of ApplyWornVisibility that can see a corpse stores the mask
		// function's result first (mov [reg+0x570], reg in the 0x40 bytes before the call), so ApplyWornVisibility's
		// own cache-0 fallback (0x18E6660: 7 or 0x18 from base-NPC keywords) is not reached for an eligible body with a
		// second process object. The other callers copy the player's mask onto a preview actor.
		const std::uint32_t apply = kSeats[kFn_ApplyWornVisibility].At();
		std::uint32_t       applyCalls = 0;
		for (std::uint32_t site = 0x1000; site + 5 < imageSize; ++site) {
			applyCalls += callsAt(site, apply) ? 1u : 0u;
		}
		const auto storesBefore = [&](std::uint32_t site) {
			for (std::uint32_t at = site - 0x40; at + 6 <= site; ++at) {
				if (image[at] == 0x89 && (image[at + 1] & 0xC0) == 0x80 && image[at + 2] == 0x70 && image[at + 3] == 0x05 && image[at + 4] == 0 && image[at + 5] == 0) {
					return true;
				}
			}
			return false;
		};
		bool writers = true;
		for (const std::uint32_t site : { 0xB71A69u, 0x195C73Bu, 0x19A23BDu, 0x1A84243u, 0x1A849BDu, 0x1A85226u }) {
			writers &= callsAt(site, apply) && storesBefore(site);
		}
		Check(applyCalls == 16 && writers,
			"ApplyWornVisibility has 16 direct callers; the six cache writers store the mask before calling it (0xB71A69, 0x195C73B, 0x19A23BD, 0x1A84243, 0x1A849BD, 0x1A85226)");
	}

	// The dev-build self-test's own table (selftest/StTable.h, Docs/PLAN-SELFTEST.md 3.1 and 11 item 2): checked the
	// same way in every build, so a wrong id, RVA or byte fails the build even though the release DLL does not hold it.
	{
		for (const Seat& seat : selftest::kStSeats) {
			Check(VerifySeat(seat, library, view, line, sizeof(line)), (std::string("self-test ") + line).c_str());
		}
		for (const Range& range : selftest::kStRanges) {
			Check(VerifyRange(range, library, view, line, sizeof(line)), (std::string("self-test ") + line).c_str());
		}
		bool readOnly = true;
		for (const Seat& seat : selftest::kStSeats) {
			readOnly &= (seat.kind == Kind::CheckCode && seat.byteCount == 8) || (seat.kind == Kind::CheckData && seat.byteCount == 0);
			readOnly &= !patch::TouchesForbiddenSlot(seat.At(), 8);
		}
		bool apart = true;
		for (std::uint32_t i = 0; i < kHookCount; ++i) {
			const std::uint32_t at = kSeats[i].At();
			for (const Seat& seat : selftest::kStSeats) {
				apart &= seat.kind != Kind::CheckCode || at + patch::kPatchSize <= seat.At() || seat.At() + seat.byteCount <= at;
			}
			for (const Range& range : selftest::kStRanges) {
				apart &= at + patch::kPatchSize <= range.At() || range.At() + range.size <= at;
				apart &= !patch::TouchesForbiddenSlot(range.At(), range.size);
			}
		}
		Check(readOnly && apart, "self-test table: called functions and read globals only, none on a patched seat or the mask vtable slot");
		// The quick-loot request fields the take copies (0x147D38C: mov [rbp-0x40], 0x2A is request + 0x20 when the
		// request starts at rbp-0x60, lea r8, [rbp-0x60] at 0x147D589), and Actor::RemoveItem is the S9 entry.
		Check(image[0x147D38C] == 0xC7 && image[0x147D38E] == 0xC0 && image[0x147D38F] == selftest::kReason_QuickLoot &&
		          kSeats[kSeat_S9].At() == 0x19480B0,
			"quick loot sends reason 0x2A at request + 0x20 (0x147D38C) through vfunc +0x458; the take calls Actor::RemoveItem 0x19480B0 (S9)");
		Check(selftest::kStSeats[selftest::kSt_LootableCount].rva == kSeats[kSeat_S1].rva && selftest::kStSeats[selftest::kSt_IsItemShownInUI].rva == kRanges[kRange_ShownInUI].rva,
			"self-test LootableCount and IsItemShownInUI are the functions the mod's seat S1 and its range live in");

		// Plan 3.4 (self-test run 1): the engine's main thread id, the frame counter and the kill's two tests name the
		// globals of the table, read at the instruction. rip-relative target: site + length + rel32 at site + at.
		const auto ripAt = [&](std::uint32_t site, std::uint32_t at, std::uint32_t length) {
			std::int32_t rel = 0;
			if (site + length <= imageSize) {
				std::memcpy(&rel, image.data() + site + at, 4);
			}
			return static_cast<std::uint32_t>(static_cast<std::int64_t>(site) + length + rel);
		};
		const auto stRva = [&](selftest::StIndex i) { return selftest::kStSeats[i].rva; };
		const auto direct = [&](std::uint32_t site, std::uint32_t target) {
			return site + 5 <= imageSize && image[site] == 0xE8 && ripAt(site, 1, 5) == target;
		};
		const std::uint32_t mainId = kSeats[kData_EngineMainThread].rva, drainOwner = stRva(selftest::kSt_DrainOwner);
		Check(ripAt(0x18BEC3F, 2, 7) == stRva(selftest::kSt_KillDefers) && image[0x18BEC45] == 0 && ripAt(0x18BEC52, 2, 6) == drainOwner &&
		          ripAt(0x18BEC4C, 2, 6) == ripAt(0x1898895, 2, 6),
			"self-test: the kill tests [0x58D585E] and then GetCurrentThreadId() against the drain lock owner 0x5F43DC8 (same import as the startup store)");
		Check(ripAt(0x1877799, 3, 7) == mainId, "self-test: the engine's getter 0x1877790 returns 0x5E71700");
		// Soak timescale (review F7, after run 4): the setting registered at 0x8C720 as "fCalendarTimeScaleGround"
		// (lea rdx at 0x8C72C) is the object at 0x5EA64D8 (lea rcx at 0x8C733); its value, +8, is the table's row and the
		// float the calendar 0x17DF210 stores into TimeScale (vmovss xmm0, [0x5EA64E0] at 0x17DF2CE, again at 0x17DF739).
		Check(ripAt(0x8C733, 3, 7) + 8 == stRva(selftest::kSt_TimeScaleGround) && ripAt(0x17DF2CE, 4, 8) == stRva(selftest::kSt_TimeScaleGround) &&
		          ripAt(0x17DF739, 4, 8) == stRva(selftest::kSt_TimeScaleGround) && image[0x8C72C] == 0x48 && image[0x8C72D] == 0x8D &&
		          ripAt(0x8C72C, 3, 7) + 25 <= imageSize && std::memcmp(image.data() + ripAt(0x8C72C, 3, 7), "fCalendarTimeScaleGround", 25) == 0,
			"self-test: fCalendarTimeScaleGround's value (0x5EA64E0) is what the calendar 0x17DF210 writes into TimeScale (0x17DF2CE, 0x17DF739)");
		// T15's save (fix round "run 6: load detection"): the save folder 0x183A740 copies the My Games folder 0x5FD4260 and
		// appends the value of the setting at 0x5904160, whose name (+0x18) is "sLocalSavePath:General" and whose value
		// (+8) starts as "Saves\\"; the console load 0xC8A5D0 builds its file there (0xC8A664).
		{
			const std::uint64_t name = Get<std::uint64_t>(image, 0x5904178), value = Get<std::uint64_t>(image, 0x5904168);
			const auto          text = [&](std::uint64_t va, const char* want) {
				const std::size_t n = std::strlen(want) + 1;
				return va >= 0x140000000 && va - 0x140000000 + n <= imageSize && std::memcmp(image.data() + (va - 0x140000000), want, n) == 0;
			};
			Check(ripAt(0x183A77C, 3, 7) == stRva(selftest::kSt_MyGamesFolder) && ripAt(0x183A789, 3, 7) == stRva(selftest::kSt_LocalSavePath) &&
			          stRva(selftest::kSt_LocalSavePath) == 0x5904168 && text(name, "sLocalSavePath:General") && text(value, "Saves\\") &&
			          direct(0xC8A664, 0x183A740),
				"self-test: the save folder is [0x5FD4260] + sLocalSavePath's value (0x183A77C, 0x183A789); the console load names its file there");
		}
		Check(ripAt(0x18BD322, 3, 7) == drainOwner && direct(0x18BD32E, 0x22C8D10) && image[0x22C8DC7] == 0x89 && image[0x22C8DC8] == 0x2E &&
		          ripAt(0x18BD3B7, 2, 10) == drainOwner,
			"self-test: the drain 0x18BD310 write-locks 0x5F43DC8 (owner stored at 0x22C8DC7) and clears the owner at 0x18BD3B7");
		{
			// Every rip-relative store to the two thread ids in .text (0x1000 to 0x3A3F96C): mov [rip], r32 and mov [rip], imm32.
			std::uint32_t mainStores = 0, ownerStores = 0;
			for (std::uint32_t at = 0x1000; at + 10 < 0x3A3F96C && at + 10 < imageSize; ++at) {
				std::uint32_t target = 0;
				if (image[at] == 0x89 && (image[at + 1] & 0xC7) == 0x05) {
					target = ripAt(at, 2, 6);
				} else if (image[at] == 0xC7 && image[at + 1] == 0x05) {
					target = ripAt(at, 2, 10);
				} else {
					continue;
				}
				mainStores += target == mainId ? 1u : 0u;
				ownerStores += target == drainOwner ? 1u : 0u;
			}
			Check(mainStores == 1 && ownerStores == 2,
				"0x5E71700 has one store in .text (startup, 0x189889B); 0x5F43DC8 only the two drains' owner clears (0x18BD2B4, 0x18BD3B7)");
		}
	}

	// The frame seat S10 (Docs/PLAN-THREADING.md 1.2, 1.3, 2.3 and 4.4), on the file.
	{
		const auto rel = [&](std::uint32_t site, std::uint32_t at, std::uint32_t length) {
			std::int32_t r = 0;
			if (site + length <= imageSize) {
				std::memcpy(&r, image.data() + site + at, 4);
			}
			return static_cast<std::uint32_t>(static_cast<std::int64_t>(site) + length + r);
		};
		const auto direct = [&](std::uint32_t site, std::uint32_t target) { return site + 5 <= imageSize && image[site] == 0xE8 && rel(site, 1, 5) == target; };
		const auto bytesAt = [&](std::uint32_t rva, std::initializer_list<std::uint8_t> b) {
			return rva + b.size() <= imageSize && std::memcmp(image.data() + rva, b.begin(), b.size()) == 0;
		};
		const Seat&         seat = kSeats[kSeat_Frame];
		const std::uint32_t pass = seat.rva, passEnd = 0x18891E0, runQueue = seat.targetRva;
		Check(seat.At() == 0x1888504 && seat.id == 99406 && pass == 0x1888410 && seat.targetId == 139493 && runQueue == 0x28D7FD0 &&
		          kHookCount == kSeat_Frame + 1,
			"S10: id 99406 0x1888410 + 0xF4 = 0x1888504 calls id 139493 0x28D7FD0; it is the last hook (written last, undone first)");
		// Every E8 / E9 rel32 in .text (0x1000 to 0x3A3F96C) that names the pass or the queue run.
		std::vector<std::uint32_t> passRefs, runRefs, runRefsInPass;
		for (std::uint32_t at = 0x1000; at + 5 < 0x3A3F96C && at + 5 < imageSize; ++at) {
			if (image[at] != 0xE8 && image[at] != 0xE9) {
				continue;
			}
			const std::uint32_t target = rel(at, 1, 5);
			if (target == pass) {
				passRefs.push_back(at);
			}
			if (target == runQueue) {
				runRefs.push_back(at);
				if (at >= pass && at < passEnd) {
					runRefsInPass.push_back(at);
				}
			}
		}
		Check(passRefs.size() == 1 && passRefs[0] == 0x189D7F6 && image[0x189D7F6] == 0xE8,
			"S10: .text has exactly one reference to the pass 0x1888410, the main loop's call at 0x189D7F6");
		Check(runRefsInPass.size() == 1 && runRefsInPass[0] == seat.At() && runRefs.size() == 16,
			"S10: the pass 0x1888410-0x18891E0 references 0x28D7FD0 once, at 0x1888504 (16 references in all of .text)");
		Check(direct(0x1888665, 0x18A2D60) && bytesAt(0x1888ACC, { 0xFF, 0x05 }) && direct(0x1889115, 0x1885CB0) && seat.At() < 0x1888665 &&
		          0x1888665 < 0x1888ACC && 0x1888ACC < 0x1889115,
			"S10: in the pass the seat 0x1888504 comes before the first job post 0x1888665 (0x18A2D60), the inc 0x1888ACC and 0x1885CB0 at 0x1889115");
		Check(bytesAt(0x18884F5, { 0x49, 0x8B, 0xCD, 0xE8, 0x93, 0xF7, 0xFF, 0xFF, 0x49, 0x8D, 0x8D, 0x00, 0x02, 0x00, 0x00 }) && direct(0x18884F8, 0x1887C90),
			"S10: before the seat: mov rcx, r13; call 0x1887C90 (frame time); lea rcx, [r13 + 0x200] (0x18884F5-0x1888504)");
		const Range& count = kRanges[kRange_FrameCount];
		const Range& store = kRanges[kRange_MainThreadStore];
		Check(count.At() == 0x1888ACC && count.size == 6 && rel(count.At(), 2, 6) == kSeats[kData_EngineFrame].rva && store.At() == 0x1898895 &&
		          store.size == 12 && rel(store.At() + 6, 2, 6) == kSeats[kData_EngineMainThread].rva,
			"S10: the ranges' inc (0x1888ACC) names the frame counter 0x58D5870 and the store (0x189889B) the main thread id 0x5E71700");
		Check(direct(0x188155B, 0x1898870) && direct(0x1881564, 0x189D520) && image[0x189DEF0] == 0xE9 && rel(0x189DEF0, 1, 5) == 0x189D580 &&
		          direct(0x189D7F6, pass),
			"S10: 0x18814C0 calls 0x1898870 (0x188155B, stores the id) and then the main loop 0x189D520 (0x1881564, loops back at 0x189DEF0), which calls the pass (0x189D7F6)");
		Check(direct(0x188BADE, 0x2912A90) && direct(0x1885D72, 0x188B800) && direct(0x2912BF0, runQueue),
			"S10: why not a gate on the SFSE task: after the inc the pass reaches 0x28D7FD0 inside the renderer's submit (0x1885D72 -> 0x188B800, 0x188BADE -> 0x2912A90, 0x2912BF0)");
	}

	// Load detection at S10 (fix round "run 6: load detection", LoadWatch.h), on the file.
	{
		const auto rel = [&](std::uint32_t site, std::uint32_t at, std::uint32_t length) {
			std::int32_t r = 0;
			if (site + length <= imageSize) {
				std::memcpy(&r, image.data() + site + at, 4);
			}
			return static_cast<std::uint32_t>(static_cast<std::int64_t>(site) + length + r);
		};
		const auto direct = [&](std::uint32_t site, std::uint32_t target) { return site + 5 <= imageSize && image[site] == 0xE8 && rel(site, 1, 5) == target; };
		const std::uint32_t manager = kSeats[kData_SaveLoadManager].rva;
		Check(manager == 0x5E6D6E8 && kRanges[kRange_SaveLoadManagerLoad].At() == 0x18501C4 && rel(0x18501C4, 3, 7) == manager &&
		          kRanges[kRange_LoadRequestTest].At() == 0x1850222 && image[0x1850225] == kSaveLoad_Requests &&
		          Get<std::uint32_t>(image, 0x1850227) == kLoadRequestBits,
			"load watch: 0x18501B0 loads the manager [0x5E6D6E8] (0x18501C4) and tests its +0x50 against 0x40D4 (0x1850222)");
		Check(rel(0x1851E2A, 3, 7) == manager && kRanges[kRange_ConsoleLoadRequest].At() == 0x1851F47 && direct(0xC8A713, 0x1851E00),
			"load watch: the console load lambda calls 0x1851E00 (0xC8A713), which sets 0x4000 on [0x5E6D6E8] (0x1851E2A, 0x1851F47)");
		Check(kRanges[kRange_LoadStartStamp].At() == 0x184150D && Get<std::uint32_t>(image, 0x1841510) == kSaveLoad_OpStart &&
		          kRanges[kRange_SaveStartStamp].At() == 0x183C5FD && Get<std::uint32_t>(image, 0x183C600) == kSaveLoad_OpStart,
			"load watch: a load (0x184150D) and a save (0x183C5FD) store their start at +0x950");
		Check(direct(0x18507CF, 0x1841460) && direct(0x185087B, 0x1841460) && direct(0x18508B2, 0x1841460) && direct(0x185090E, 0x1841460) &&
		          direct(0x18422F3, 0x1841460) && direct(0x1850831, 0x1842110) && image[0x1841589] == 0xE9 && rel(0x1841589, 1, 5) == 0x1840F50,
			"load watch: 0x18501B0 starts loads through 0x1841460 (bits 0x4, 0x40, 0x80, 0x4000; 0x10 via 0x1842110), which goes on to 0x1840F50");
		Check(kRanges[kRange_PassRunsRequests].At() == 0x18889CB && direct(0x18889CB, 0x18844B0) && kRanges[kRange_RequestsRun].At() == 0x18846B5 &&
		          direct(0x18846B5, 0x18501B0) && kSeats[kSeat_Frame].At() < 0x18889CB,
			"load watch: the pass calls 0x18844B0 (0x18889CB, after the seat 0x1888504), which calls the request handler 0x18501B0 (0x18846B5)");
		// Every E8 / E9 in .text and every pointer in the image to the load start, the request handler, its caller and
		// 0x1842110: the ones named above and no other.
		std::vector<std::uint32_t> load, handler, caller, viaBit10, pointers;
		for (std::uint32_t at = 0x1000; at + 5 < 0x3A3F96C && at + 5 < imageSize; ++at) {
			if (image[at] != 0xE8 && image[at] != 0xE9) {
				continue;
			}
			const std::uint32_t target = rel(at, 1, 5);
			(target == 0x1841460 ? load : target == 0x18501B0 ? handler : target == 0x18844B0 ? caller : target == 0x1842110 ? viaBit10 : pointers).push_back(at);
		}
		pointers.clear();
		for (std::uint32_t at = 0; at + 8 <= imageSize; at += 8) {
			const std::uint64_t v = Get<std::uint64_t>(image, at);
			if (v == 0x141841460 || v == 0x1418501B0 || v == 0x1418844B0 || v == 0x141842110) {
				pointers.push_back(at);
			}
		}
		Check(load == std::vector<std::uint32_t>{ 0x18422F3, 0x18507CF, 0x185087B, 0x18508B2, 0x185090E } &&
		          handler == std::vector<std::uint32_t>{ 0x18846B5 } && caller == std::vector<std::uint32_t>{ 0x18889CB } &&
		          viaBit10 == std::vector<std::uint32_t>{ 0x1850831 } && pointers.empty(),
			"load watch: 0x1841460 is called only from 0x18501B0 and 0x1842110, those two and 0x18844B0 each from one place, no pointer to any");
	}

	{
		LoadWatch w;
		Check(WatchLoad(w, 0, 100, 0) == LoadSeen::None, "load watch: first seat, nothing requested: nothing");
		Check(WatchLoad(w, 0, 100, 16) == LoadSeen::None, "load watch: same start, nothing requested: nothing");
		Check(WatchLoad(w, 0x4000, 100, 16) == LoadSeen::Requested && WatchLoad(w, 0x4000, 100, 16) == LoadSeen::None,
			"load watch: a console load request is seen once, not again while it waits");
		Check(WatchLoad(w, 0, 200, 3165) == LoadSeen::Loaded && WatchLoad(w, 0, 200, 16) == LoadSeen::None,
			"load watch: the start moved while armed: the load ran, cleared once");
		Check(WatchLoad(w, 0, 300, 40) == LoadSeen::NotALoad, "load watch: the start moved with no request and no stop: a save, nothing cleared");
		Check(WatchLoad(w, 0x2, 300, 16) == LoadSeen::None && WatchLoad(w, 0, 400, 5000) == LoadSeen::NotALoad,
			"load watch: a save request seen, then the start moved after a long stop: still a save");
		Check(WatchLoad(w, 0, 500, 5000) == LoadSeen::GapLoad, "load watch: the start moved with no request seen and the main loop stopped: taken as a load");
		Check(WatchLoad(w, 0x40, 500, 16) == LoadSeen::Requested && WatchLoad(w, 0, 500, 16) == LoadSeen::None &&
		          WatchLoad(w, 0, 600, 16) == LoadSeen::NotALoad,
			"load watch: a request dropped without a load disarms; a later start is not taken as that load");
		Check(WatchLoad(w, 0x80, 600, 16) == LoadSeen::Requested && WatchLoad(w, 0x10, 700, 3000) == LoadSeen::Loaded &&
		          WatchLoad(w, 0x10, 800, 3000) == LoadSeen::Loaded,
			"load watch: a request still there after its load stays armed for the next one");
		LoadWatch first;
		Check(WatchLoad(first, 0x4, 9, 0) == LoadSeen::Requested && WatchLoad(first, 0, 10, 0) == LoadSeen::Loaded,
			"load watch: a request already there at the first seat is armed");
		// Fix round "runs 12-14: the load watch triggers the hang": only a load that has run clears (and moves the epoch).
		Check(ClearsPending(LoadSeen::Loaded) && ClearsPending(LoadSeen::GapLoad) && !ClearsPending(LoadSeen::Requested) &&
		          !ClearsPending(LoadSeen::None) && !ClearsPending(LoadSeen::NotALoad),
			"load watch: only Loaded and GapLoad clear; a request alone, a save and nothing clear nothing");
		// A console load as T15 makes it: request seen at one seat, the load run before the next; one clear, after it.
		LoadWatch t15;
		int       clears = 0;
		const struct { std::uint32_t requests; std::uint64_t stamp, gap; } seats[] = { { 0, 5, 0 }, { 0x4000, 5, 16 }, { 0x4000, 5, 16 },
			{ 0, 6, 2948 }, { 0, 6, 16 }, { 0, 6, 16 } };
		for (const auto& s : seats) {
			clears += ClearsPending(WatchLoad(t15, s.requests, s.stamp, s.gap)) ? 1 : 0;
		}
		Check(clears == 1, "load watch: a console load (request, then the load ran): exactly one clear, after the load");
	}

	// Kinds must match what Main.cpp assumes about the order.
	bool order = true;
	for (std::uint32_t i = 0; i < kSeatCount; ++i) {
		const Kind kind = kSeats[i].kind;
		const bool hook = kind == Kind::Entry || kind == Kind::CallSite;
		order &= hook == (i < kHookCount);
		order &= !hook || kSeats[i].byteCount == patch::kPatchSize;
		order &= kind != Kind::CallSite || (kSeats[i].bytes[0] == 0xE8 && kSeats[i].targetId != 0);
		order &= kind != Kind::CheckCode || kSeats[i].byteCount == 8;
		order &= i < kFn_WornCount || i >= kData_Player || kind == Kind::CheckCode;
		order &= i < kData_Player || kind == Kind::CheckData;
	}
	order &= kSeats[kData_Player].id == 922868 && kSeats[kFn_LookupFormByID].id == 47401 && kSeats[kSeat_S5].rva == 0x18E5650;
	Check(order, "seat order and kinds match the code that indexes them");

	bool apart = true;
	for (std::uint32_t i = 0; i < kHookCount; ++i) {
		for (std::uint32_t j = 0; j < i; ++j) {
			const auto a = kSeats[i].At();
			const auto b = kSeats[j].At();
			apart &= (a > b ? a - b : b - a) >= patch::kPatchSize;
		}
	}
	Check(apart, "no two patches overlap");

	// Every patch can be written with one 8-byte store.
	bool atomic = true;
	for (std::uint32_t i = 0; i < kHookCount; ++i) {
		const std::uintptr_t at = 0x140000000ull + kSeats[i].At();
		const std::uintptr_t w = patch::AtomicWindow(at, patch::kPatchSize);
		atomic &= w != ~std::uintptr_t{ 0 } && w <= at && w + 8 >= at + 5 && (w & ~std::uintptr_t{ 63 }) == ((w + 7) & ~std::uintptr_t{ 63 });
	}
	Check(atomic, "every seat fits an 8-byte window inside one cache line (written in one locked store)");

	// The ranges hold vanilla engine code; S1 sits inside the LootableCount range on purpose (checked before writing).
	{
		const Range& r = kRanges[kRange_WornClause];
		Check(kSeats[kSeat_S1].At() >= r.At() && kSeats[kSeat_S1].At() + 5 <= r.At() + r.size, "S1 lies inside the LootableCount range");
		Check(kRanges[kRange_DeadEarlyOut].At() == 0x18E5680 && kRanges[kRange_DeadEarlyOut].size == 0x30 && kRanges[kRange_ShownInUI].At() == 0x1732205 &&
				  kRanges[kRange_ShownInUI].size == 0x5D && r.At() == 0x17323A8 && r.size == 0xC8,
			"ranges: 0x18E5680-0x18E56B0, 0x17323A8-0x1732470, 0x1732205-0x1732262");
	}

	// Starfield Engine Fixes replaces this vtable slot and needs to find the vanilla pointer there. The build fails if
	// any seat or range of ours reaches it, or if any entry names its id.
	{
		bool free = patch::TouchesForbiddenSlot(0x4CB9BE8, 1) && patch::TouchesForbiddenSlot(0x4CB9BE4, 5) && !patch::TouchesForbiddenSlot(0x4CB9BE0, 8) &&
		            !patch::TouchesForbiddenSlot(0x4CB9BF0, 5);
		for (const Seat& seat : kSeats) {
			free &= seat.id != 451614 && (seat.kind == Kind::CheckData || !patch::TouchesForbiddenSlot(seat.At(), seat.byteCount));
		}
		for (const Range& range : kRanges) {
			free &= !patch::TouchesForbiddenSlot(range.At(), range.size);
		}
		std::uint64_t slot = 0;
		std::memcpy(&slot, image.data() + patch::kForbiddenMaskSlotRva, sizeof(slot));
		free &= slot == 0x1418E5650ull;  // on disk the slot holds the vanilla mask function
		Check(free, "no seat or range touches the mask vtable slot 0x4CB9BE8 (Engine Fixes owns it)");
	}

	// --- things that must be refused ---
	for (const std::uint32_t i : { std::uint32_t{ kSeat_S1 }, std::uint32_t{ kSeat_S5 }, std::uint32_t{ kFn_WornCount } }) {
		auto& byte = image[kSeats[i].At() + 1];
		byte ^= 1;
		Check(!VerifySeat(kSeats[i], library, view, line, sizeof(line)), line);
		byte ^= 1;
	}
	for (const Range& range : kRanges) {
		auto& byte = image[range.At() + range.size - 1];
		byte ^= 0x40;
		Check(!VerifyRange(range, library, view, line, sizeof(line)), line);
		byte ^= 0x40;
	}
	{
		Seat wrong = kSeats[kSeat_S9];
		wrong.id += 1;
		Check(!VerifySeat(wrong, library, view, line, sizeof(line)), line);
		wrong.id = 0xFFFFFFFF;
		Check(!VerifySeat(wrong, library, view, line, sizeof(line)), line);
		Seat call = kSeats[kSeat_S7];
		call.targetRva += 1;
		Check(!VerifySeat(call, library, view, line, sizeof(line)), line);
		const ImageView small{ image.data(), 0x1000 };
		Check(!VerifySeat(kSeats[kSeat_S9], library, small, line, sizeof(line)), line);
		Check(!VerifyRange(kRanges[0], library, small, line, sizeof(line)), line);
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
		Check(patch::BuildRelative(code, 0xE8, 0x173245E, 0xF38600) && std::memcmp(code, kSeats[kSeat_S1].bytes, 5) == 0, "BuildRelative reproduces the game's own call");
		Check(!patch::BuildRelative(code, 0xE9, 0x140000000, 0x140000000 + 0x80000005ull), "BuildRelative refuses a target 2 GB away");
		Check(patch::BuildRelative(code, 0xE9, 0x140000000, 0x140000000 + 0x80000004ull), "BuildRelative accepts the last reachable byte");
		Check(patch::AtomicWindow(0x1000, 5) == 0x1000 && patch::AtomicWindow(0x1006, 5) == 0x1003 && patch::AtomicWindow(0x103B, 5) == 0x1038 &&
				  patch::AtomicWindow(0x103D, 5) == ~std::uintptr_t{ 0 } && patch::AtomicWindow(0x1040, 9) == ~std::uintptr_t{ 0 },
			"AtomicWindow: aligned, sliding, and refused across a cache line");
	}
}

// ---------------------------------------------------------------- the rule for the dead

static Worn W(std::uint32_t bits)
{
	return Worn{ (bits & 1) != 0, (bits & 2) != 0, (bits & 4) != 0, (bits & 8) != 0, (bits & 16) != 0 };
}

static void TestRule()
{
	bool a = true, b = true, c = true, d = true, e = true;
	int  untouched = 0;
	for (std::uint32_t m = 1; m < 32; ++m) {
		for (std::uint32_t wb = 0; wb < 32; ++wb) {
			const Worn          w = W(wb);
			const std::uint32_t r = RuleForTheDead(m, w);
			a &= RuleForTheDead(r, w) == r;
			b &= !((m & 1) && w.suit) || (r & 1);
			b &= !((m & 2) && w.helmet) || (r & 2);
			b &= !((m & 4) && w.pack) || (r & 4);
			d &= ((r & 8) != 0) == !(r & 1) && ((r & 0x10) != 0) == !(r & 2);
			e &= !((r & 8) && !w.body) || !w.suit;

			// A mask the engine computed at death (bit 8 = no suit bit, 0x10 = no helmet bit, helmet and pack only with
			// the suit), and nothing taken since: each shown piece is worn, and clothes are worn where the suit is not shown.
			const bool engineMask = ((m & 8) != 0) == !(m & 1) && ((m & 0x10) != 0) == !(m & 2) && ((m & 1) || !(m & 6));
			const bool nothingTaken = (!(m & 1) || w.suit) && (!(m & 2) || w.helmet) && (!(m & 4) || w.pack) && ((m & 1) || w.body);
			// Left out: no suit worn but a helmet or pack worn. The rule draws those whatever the bit says (a fresh
			// mask sets them only with the suit bit), so such a body may gain them; it cannot have died that way with
			// them hidden once the strip has run.
			const bool noSuitButHelmetOrPack = !w.suit && (w.helmet || w.pack);
			if (engineMask && nothingTaken && !noSuitButHelmetOrPack) {
				++untouched;
				c &= r == m;
			}
		}
	}
	Check(a, "rule (a): applying it twice equals applying it once (31 masks x 32 worn states)");
	Check(b, "rule (b): a worn piece whose bit was set keeps it");
	char text[128];
	std::snprintf(text, sizeof(text), "rule (c): an untouched body keeps its mask (%d engine masks x worn states)", untouched);
	Check(c && untouched > 0, text);
	Check(d, "rule (d): bit 8 is the inverse of bit 1, bit 0x10 the inverse of bit 2");
	Check(e, "rule (e): skin (bit 8 without body apparel) only when no suit is worn");

	// (f) named cases. Worn bits: 1 suit, 2 helmet, 4 pack, 8 clothes, 0x10 hat.
	Check(RuleForTheDead(0x07, W(0x0E)) == 0x0E, "rule (f): 07 -> 0E: suit taken, helmet and pack left");
	Check(RuleForTheDead(0x0E, W(0x0C)) == 0x1C, "rule (f): 0E -> 1C: then the helmet taken");
	Check(RuleForTheDead(0x1C, W(0x08)) == 0x18, "rule (f): 1C -> 18: then the pack, clothes remain");
	Check(RuleForTheDead(0x18, W(0x07)) == 0x07, "rule (f): 18 -> 07: suit hidden at death, clothes taken, the suit shows");
	Check(RuleForTheDead(0x18, W(0x13)) == 0x11, "rule (f): 18 -> 11: same, with a hat on: suit shown, the helmet stays hidden under the hat");
	Check(RuleForTheDead(0x18, W(0x0F)) == 0x18, "rule (f): 18 -> 18: hat taken only, the helmet stays hidden (bare head)");
	Check(RuleForTheDead(0x07, W(0x0F)) == 0x07 && RuleForTheDead(0x18, W(0x0F)) == 0x18, "rule (f): untouched bodies keep 07 and 18");
	Check(RuleForTheDead(0x07, W(0x00)) == 0x18 && RuleForTheDead(0x07, W(0x08)) == 0x18, "rule (f): stripped: 07 -> 18 (skin or clothes)");
	Check(RuleForTheDead(0x07, W(0x07)) == 0x07, "rule (f): clothes taken, suit on: 07 stays");
	Check(RuleForTheDead(0x07, W(0x09)) == 0x11, "rule (f): helmet and pack taken, suit on: 07 -> 11");
	Check(RuleForTheDead(0x107, W(0x0E)) == 0x10E, "rule: bits above the five worn bits are kept");

	// Fresh computation (cache 0 after a cell return, or a save without the process): no suit bit, helmet and pack bits
	// only with the suit. A worn helmet and pack are drawn without the suit.
	Check(RuleForTheDead(0x18, W(0x0E)) == 0x0E, "rule (fresh): 18 with helmet, pack, clothes and no suit -> 0E: helmet and pack drawn");
	Check(RuleForTheDead(0x18, W(0x1E)) == 0x1C, "rule (fresh): same with a hat: pack drawn, helmet stays under the hat");
	Check(RuleForTheDead(0x18, W(0x04)) == 0x1C, "rule (fresh): only a pack worn, no clothes: skin and pack");
	bool same = true;
	for (std::uint32_t m = 1; m < 32; ++m) {
		for (std::uint32_t wb = 0; wb < 32; ++wb) {
			const Worn w = W(wb);
			if (w.suit) {  // the old rule, before the fresh-mask fix
				const bool f = !(m & 1) && !w.body;
				const bool su = (m & 1) || f, he = w.helmet && ((m & 2) || (f && !w.head)), pa = w.pack && ((m & 4) || f);
				const std::uint32_t old = (su ? 1u : 0u) | (he ? 2u : 0u) | (pa ? 4u : 0u) | (su ? 0u : 8u) | (he ? 0u : 0x10u);
				same &= RuleForTheDead(m, w) == old;
			}
		}
	}
	Check(same, "rule: with a suit worn, the fresh-mask fix changes nothing");

	// Fix round 2: a dead body whose cache is 0 starts from 7 and draws exactly what it wears (every worn suit, helmet
	// and pack was shown at death, or the strip deleted it).
	bool exact = true, dyingRaw = true, cached = true;
	for (std::uint32_t m = 1; m < 32; ++m) {
		for (std::uint32_t wb = 0; wb < 32; ++wb) {
			const Worn w = W(wb);
			for (const std::uint32_t life : { 2u, 5u }) {
				const std::uint32_t r = RuleForTheDead(MaskBase(m, 0, life), w);
				exact &= (r & 7) == (wb & 7) && RuleForTheDead(r, w) == r;
			}
			dyingRaw &= MaskBase(m, 0, 1) == m;
			cached &= MaskBase(m, m, 2) == m && MaskBase(m, 0x18, 5) == m;
		}
	}
	Check(exact, "rule (cache 0): a dead body with no cache draws exactly the suit, helmet and pack it wears, and the result is stable");
	Check(dyingRaw && cached, "rule (cache 0): a dying body (life 1) or a body with a cache keeps the engine's value as the start");
	bool same1 = true;
	for (std::uint32_t m = 1; m < 32; ++m) {
		for (const std::uint32_t bit : { 1u, 2u, 4u }) {
			same1 &= PieceHidden(bit, m) == (HiddenWorn(m, W(bit)) == bit);
		}
	}
	Check(same1, "strip: for a plain suit, helmet or pack, PieceHidden agrees with HiddenWorn over all masks");
	Check(!PieceHidden(0x01 | 0x08, 0x18) && !PieceHidden(0x02 | 0x10, 0x15 & ~0x02u) && PieceHidden(0x02 | 0x10, 0x05) && PieceHidden(0x07, 0x18),
		"strip: a piece that also carries an apparel keyword is kept when that bit was shown, removed when every bit was clear");

	// The hidden-gear strip and the rule after it: the body looks exactly as it died.
	bool look = true, onlyHidden = true;
	int  cases = 0;
	for (std::uint32_t m = 1; m < 32; ++m) {
		const bool engineMask = ((m & 8) != 0) == !(m & 1) && ((m & 0x10) != 0) == !(m & 2) && ((m & 1) || !(m & 6));
		for (std::uint32_t wb = 0; wb < 32; ++wb) {
			const Worn          w = W(wb);
			const std::uint32_t gone = HiddenWorn(m, w);
			onlyHidden &= (gone & m) == 0 && (!(gone & 1) || w.suit) && (!(gone & 2) || w.helmet) && (!(gone & 4) || w.pack);
			const Worn after = AfterStrip(w, gone);
			onlyHidden &= HiddenWorn(m, after) == 0;  // a second strip finds nothing
			// Died this way: every shown piece worn, clothes worn where the suit is not shown, any piece hidden.
			const bool died = engineMask && (!(m & 1) || w.suit) && (!(m & 2) || w.helmet) && (!(m & 4) || w.pack) && ((m & 1) || w.body);
			if (died) {
				++cases;
				look &= RuleForTheDead(m, after) == m;
			}
		}
	}
	Check(onlyHidden, "strip: removes only worn pieces whose bit is clear, never one that was shown; a second strip removes nothing");
	std::snprintf(text, sizeof(text), "strip: after it, every body keeps the mask it died with (%d death states)", cases);
	Check(look && cases > 0, text);
	Check(HiddenWorn(0x18, W(0x0F)) == 0x07 && RuleForTheDead(0x18, AfterStrip(W(0x0F), 0x07)) == 0x18,
		"strip: breathable interior, suit over clothes: suit, helmet and pack go, clothes stay shown (18)");
	Check(HiddenWorn(0x18, W(0x07)) == 0x07 && RuleForTheDead(0x18, AfterStrip(W(0x07), 0x07)) == 0x18,
		"strip: breathable interior, suit over nothing: suit, helmet and pack go, skin as at death (18)");
	Check(HiddenWorn(0x15, W(0x1F)) == 0x02 && RuleForTheDead(0x15, AfterStrip(W(0x1F), 0x02)) == 0x15,
		"strip: helmet under a hat, suit shown: the helmet goes, the body keeps 15");
	Check(HiddenWorn(0x07, W(0x0F)) == 0 && HiddenWorn(0x0E, W(0x0E)) == 0 && HiddenWorn(0x18, W(0x08)) == 0,
		"strip: nothing goes from a body that shows what it wears (07, suit taken 0E, clothes 18)");
	Check(RuleForTheDead(0x18, AfterStrip(W(0x0F), 0x07)) == 0x18 && RuleForTheDead(0x18, W(0x08)) == 0x18,
		"strip: the fallback (suit worn, hidden, no clothes) cannot arise after a strip");
}

// ---------------------------------------------------------------- Eligible over fake memory

namespace fake
{
	std::uint8_t humanKeyword[0x40];
	bool         isHuman = true;

	bool HasKeyword(void*, void* keyword, void** context)
	{
		*context = nullptr;
		return keyword == humanKeyword && isHuman;
	}

	void* keywordVtable[4] = { nullptr, reinterpret_cast<void*>(&HasKeyword), nullptr, nullptr };

	struct Actor
	{
		alignas(16) std::uint8_t bytes[0x300]{};
		Actor(std::uint8_t type, std::uint32_t life)
		{
			game::Put<std::uint8_t>(bytes, game::kForm_Type, type);
			game::Put<std::uint32_t>(bytes, game::kForm_Id, 0xFF001234);
			game::Put<std::uint32_t>(bytes, game::kActor_State, (life << 17) | 0x1);
			game::Put<void*>(bytes, game::kActor_Keywords, keywordVtable);
		}
	};
}

static void TestEligible()
{
	fake::Actor player(0x4B, 2), other(0x4B, 2);
	void*       playerPointer = player.bytes;
	void*       secondPointer = nullptr;
	g_refs = {};
	g_refs.player = &playerPointer;
	g_refs.player2 = &secondPointer;
	g_refs.humanKeyword = fake::humanKeyword;

	bool ok = true;
	for (std::uint32_t life = 0; life < 16; ++life) {
		fake::Actor a(0x4B, life);
		ok &= Eligible(a.bytes) == (life == 1 || life == 2 || life == 5);
	}
	Check(ok, "Eligible: life states 1, 2 and 5 only (3 unconscious, 7 bleedout and the living are not)");
	fake::Actor npc(0x32, 2);
	Check(!Eligible(npc.bytes) && !Eligible(nullptr), "Eligible: not a reference of type 0x4B, or null");
	Check(!Eligible(player.bytes) && Eligible(other.bytes), "Eligible: never the player");
	secondPointer = other.bytes;
	Check(!Eligible(other.bytes), "Eligible: never the second player pointer");
	secondPointer = nullptr;
	fake::isHuman = false;
	Check(!Eligible(other.bytes), "Eligible: not human (robots, creatures)");
	fake::isHuman = true;
	g_refs.humanKeyword = nullptr;
	Check(!Eligible(other.bytes), "Eligible: no ActorTypeHuman keyword resolved, nobody");
	g_refs = {};
}

// ---------------------------------------------------------------- S9 entry search

namespace fake
{
	struct Inventory
	{
		struct Item
		{
			void*         object;
			void*         instance;
			std::uint32_t stacks[4];  // counts
			std::uint32_t stackCount;
			bool          worn;
		};

		alignas(16) std::uint8_t list[0x40]{};
		std::vector<std::uint8_t> entries;
		std::vector<std::unique_ptr<std::uint8_t[]>> stackMemory;

		explicit Inventory(const std::vector<Item>& items) : entries(items.size() * game::kEntry_Size + 8)
		{
			for (std::size_t i = 0; i < items.size(); ++i) {
				std::uint8_t* e = Entry(i);
				auto          stacks = std::make_unique<std::uint8_t[]>(items[i].stackCount * game::kStack_Size + 1);
				for (std::uint32_t s = 0; s < items[i].stackCount; ++s) {
					game::Put<std::uint32_t>(stacks.get() + s * game::kStack_Size, game::kStack_Count, items[i].stacks[s]);
				}
				game::Put<void*>(e, game::kEntry_Object, items[i].object);
				game::Put<void*>(e, game::kEntry_Instance, items[i].instance);
				game::Put<std::uint32_t>(e, game::kEntry_StackCount, items[i].stackCount);
				game::Put<void*>(e, game::kEntry_Stacks, stacks.get());
				game::Put<std::uint32_t>(e, game::kEntry_Flags, items[i].worn ? 1u : 0u);
				stackMemory.push_back(std::move(stacks));
			}
			game::Put<std::uint32_t>(list, game::kList_Count, static_cast<std::uint32_t>(items.size()));
			game::Put<void*>(list, game::kList_Items, entries.data());
		}
		std::uint8_t* Entry(std::size_t i) { return entries.data() + i * game::kEntry_Size; }
	};

	struct Request
	{
		alignas(16) std::uint8_t bytes[0x40]{};
		Request(void* object, void* instance, std::uint32_t handle, std::uint32_t count)
		{
			game::Put<void*>(bytes, game::kRemove_Object, object);
			game::Put<void*>(bytes, game::kRemove_Instance, instance);
			game::Put<std::uint32_t>(bytes, game::kRemove_Handle, handle);
			game::Put<std::uint32_t>(bytes, game::kRemove_Count, count);
		}
	};
}

static void TestLootSearch()
{
	std::uint8_t suit[8], gun[8], instanceA[16], instanceB[16];
	using Inv = fake::Inventory;
	using Req = fake::Request;

	// A worn suit, an old 10% spare of the same suit, and a gun.
	Inv inv({ { suit, nullptr, { 1 }, 1, true }, { suit, nullptr, { 1 }, 1, false }, { gun, nullptr, { 1 }, 1, false } });
	void* const worn = inv.Entry(0);
	void* const spare = inv.Entry(1);

	Check(FindLeavingWorn(inv.list, Req(suit, nullptr, 7, 1).bytes, worn) == worn, "S9 search: handle inside the list on the worn entry, count = total: unequip it");
	Check(FindLeavingWorn(inv.list, Req(suit, nullptr, 7, 1).bytes, spare) == nullptr, "S9 search: handle on the spare: the body stays dressed");
	Check(FindLeavingWorn(inv.list, Req(gun, nullptr, 7, 1).bytes, inv.Entry(2)) == nullptr, "S9 search: handle on an unworn item: nothing");

	std::uint8_t outside[game::kEntry_Size * 2]{};
	Check(FindLeavingWorn(inv.list, Req(suit, nullptr, 7, 1).bytes, outside) == nullptr, "S9 search: handle outside the list: falls back, the spare covers a take of 1");
	Check(FindLeavingWorn(inv.list, Req(suit, nullptr, 7, 2).bytes, outside) == worn, "S9 search: handle outside the list: a take of 2 unequips");
	Check(FindLeavingWorn(inv.list, Req(suit, nullptr, 7, 1).bytes, static_cast<std::uint8_t*>(worn) + 8) == nullptr,
		"S9 search: a pointer into the middle of an entry is not accepted");
	Check(FindLeavingWorn(inv.list, Req(suit, nullptr, 7, 2).bytes, inv.Entry(2)) == worn, "S9 search: handle on an entry of another object: falls back");

	Check(FindLeavingWorn(inv.list, Req(suit, nullptr, game::kNoHandle, 1).bytes, nullptr) == nullptr, "S9 search: no handle, spare shares the form, take 1: the body may stay dressed");
	Check(FindLeavingWorn(inv.list, Req(suit, nullptr, game::kNoHandle, 2).bytes, nullptr) == worn, "S9 search: no handle, take more than the spares: unequip");

	Inv single({ { suit, instanceA, { 1 }, 1, true } });
	Check(FindLeavingWorn(single.list, Req(suit, nullptr, game::kNoHandle, 1).bytes, nullptr) == single.Entry(0), "S9 search: no handle, only the worn piece: unequip");
	Check(FindLeavingWorn(single.list, Req(suit, instanceA, game::kNoHandle, 1).bytes, nullptr) == single.Entry(0), "S9 search: same instance: unequip");
	Check(FindLeavingWorn(single.list, Req(suit, instanceB, game::kNoHandle, 1).bytes, nullptr) == nullptr, "S9 search: instance mismatch: nothing");
	Check(FindLeavingWorn(single.list, Req(suit, nullptr, game::kNoHandle, 0).bytes, nullptr) == nullptr, "S9 search: count 0: nothing");

	Inv stack({ { gun, nullptr, { 2, 1 }, 2, true } });
	Check(FindLeavingWorn(stack.list, Req(gun, nullptr, 9, 2).bytes, stack.Entry(0)) == nullptr, "S9 search: count below the stack total: stays worn");
	Check(FindLeavingWorn(stack.list, Req(gun, nullptr, 9, 3).bytes, stack.Entry(0)) == stack.Entry(0), "S9 search: count at the stack total: unequip");
	Check(FindLeavingWorn(nullptr, Req(gun, nullptr, 9, 3).bytes, nullptr) == nullptr && FindLeavingWorn(stack.list, nullptr, nullptr) == nullptr,
		"S9 search: no list or no request: nothing");

	// The strip's handle entry (simplification: strip by the worn entry). Nothing is unequipped first: the piece's own
	// entry is the worn one of the pair. The fake has no extras; "differing" spares stand for entries the engine's
	// equality (0x63F060) tells apart, which this search cannot see, so an earlier entry of the object is refused either way.
	{
		std::uint32_t index = 99, total = 99;
		Inv alone({ { gun, nullptr, { 1 }, 1, false }, { suit, nullptr, { 1 }, 1, true } });
		Check(FindStripEntry(alone.list, suit, nullptr, index, total) == StripEntry::Found && index == 1 && total == 1,
			"strip entry: worn entry of 1, nothing of the object before it: that entry");
		Inv two({ { suit, nullptr, { 2 }, 1, true } });
		index = 99;
		Check(FindStripEntry(two.list, suit, nullptr, index, total) == StripEntry::Stacked && index == 0 && total == 2,
			"strip entry: worn entry holding 2: stacked, that entry (one copy is deleted, then the rest is unequipped)");
		Inv twoStacks({ { gun, nullptr, { 1 }, 1, false }, { suit, nullptr, { 1, 1 }, 2, true } });
		index = 99;
		Check(FindStripEntry(twoStacks.list, suit, nullptr, index, total) == StripEntry::Stacked && index == 1 && total == 2,
			"strip entry: worn entry of two stacks of 1: stacked, that entry");
		Inv stackBehind({ { suit, nullptr, { 1 }, 1, false }, { suit, nullptr, { 2 }, 1, true } });
		Check(FindStripEntry(stackBehind.list, suit, nullptr, index, total) == StripEntry::EarlierCopy && index == 1 && total == 2,
			"strip entry: a stacked worn entry behind a spare of the object: refused (the earlier entry wins)");
		Inv spareBefore({ { suit, nullptr, { 1 }, 1, false }, { suit, nullptr, { 1 }, 1, true } });
		Check(FindStripEntry(spareBefore.list, suit, nullptr, index, total) == StripEntry::EarlierCopy && index == 1,
			"strip entry: an unworn spare of the pair before the worn entry, equal or not: refused (the walk would take an equal spare first)");
		Inv otherBefore({ { suit, instanceA, { 1 }, 1, false }, { suit, instanceB, { 1 }, 1, true } });
		Check(FindStripEntry(otherBefore.list, suit, instanceB, index, total) == StripEntry::EarlierCopy,
			"strip entry: another instance of the object before the worn entry: refused (0x63F060 compares instance data, not the pointer)");
		Inv spareAfter({ { gun, nullptr, { 1 }, 1, false }, { suit, nullptr, { 1 }, 1, true }, { suit, nullptr, { 3 }, 1, false } });
		Check(FindStripEntry(spareAfter.list, suit, nullptr, index, total) == StripEntry::Found && index == 1,
			"strip entry: spares of the object after the worn entry: the worn entry (the walk reaches it first)");
		Inv notWorn({ { suit, nullptr, { 1 }, 1, false }, { gun, nullptr, { 1 }, 1, true } });
		Check(FindStripEntry(notWorn.list, suit, nullptr, index, total) == StripEntry::NotWorn, "strip entry: no worn entry of the pair: nothing");
		Inv otherWorn({ { suit, instanceA, { 1 }, 1, true } });
		Check(FindStripEntry(otherWorn.list, suit, nullptr, index, total) == StripEntry::NotWorn,
			"strip entry: only another instance of the object is worn: nothing");
		Check(FindStripEntry(nullptr, suit, nullptr, index, total) == StripEntry::NotWorn, "strip entry: no list: nothing");
		// Review finding 1: a worn entry whose stacks sum to 0 is not Stacked (the removal would unequip it, take nothing
		// and walk on to a later equal entry, possibly a never-worn spare).
		Inv emptyWorn({ { suit, nullptr, { 0 }, 1, true }, { suit, nullptr, { 1 }, 1, false } });
		Check(FindStripEntry(emptyWorn.list, suit, nullptr, index, total) == StripEntry::NotWorn && total == 0,
			"strip entry: worn entry of one stack of 0 copies, a spare after it: nothing (not stacked)");
		Inv noStacks({ { gun, nullptr, { 1 }, 1, false }, { suit, nullptr, { 0 }, 0, true } });
		Check(FindStripEntry(noStacks.list, suit, nullptr, index, total) == StripEntry::NotWorn && total == 0,
			"strip entry: worn entry with no stacks: nothing (not stacked)");

		bool pairWorn = false;
		Check(CarriedOf(spareAfter.list, suit, nullptr, pairWorn) == 4 && pairWorn && CarriedOf(otherBefore.list, suit, instanceA, pairWorn) == 2 && !pairWorn,
			"strip success: the object's total over every instance, and whether the pair itself is still worn");
		Inv removed({ { gun, nullptr, { 1 }, 1, false } });  // alone after the removal
		bool wornBefore = false;
		Check(CarriedOf(alone.list, suit, nullptr, wornBefore) == CarriedOf(removed.list, suit, nullptr, pairWorn) + 1 && wornBefore && !pairWorn,
			"strip success: the worn entry gone, the total down by one");
		Inv spareTaken({ { gun, nullptr, { 1 }, 1, false }, { suit, nullptr, { 1 }, 1, true }, { suit, nullptr, { 2 }, 1, false } });  // a spare left instead
		Check(CarriedOf(spareAfter.list, suit, nullptr, wornBefore) == CarriedOf(spareTaken.list, suit, nullptr, pairWorn) + 1 && pairWorn,
			"strip success: total down by one with the piece still worn is not a success (a spare went, not the piece)");
		// Stacked (review finding 2): one copy deleted, then the rest unequipped; success = total down by one and nothing
		// of the pair worn. Without the unequip the rest is still worn (hidden at death): not a success.
		Inv stackUnequipped({ { suit, nullptr, { 1 }, 1, false } });
		Inv stackStillWorn({ { suit, nullptr, { 1 }, 1, true } });
		bool wornRest = true;
		Check(CarriedOf(two.list, suit, nullptr, wornBefore) == CarriedOf(stackUnequipped.list, suit, nullptr, pairWorn) + 1 && wornBefore && !pairWorn &&
		          CarriedOf(stackStillWorn.list, suit, nullptr, wornRest) + 1 == 2 && wornRest,
			"strip success, stacked: one copy gone and the spare unworn is a success; the spare still worn is not (the unequip is needed)");
	}
}

// ---------------------------------------------------------------- repair list, queues

static void TestRetryList()
{
	static RetryList list;
	list.Add({ 1, 7 });
	list.Add({ 1, 0x18 });
	list.Add({ 2, 7 });
	Check(list.Size() == 2, "repair list: one entry per actor");

	std::uint32_t triesOfOne = 0, before1 = 0;
	std::uint32_t expired = 0;
	for (std::uint32_t frame = 1; frame <= 10; ++frame) {
		expired += list.Tick([&](RetryList::Entry& e) {
			if (e.request.id == 1) {
				triesOfOne = e.tries;
				before1 = e.request.before;
				return frame == 5;  // ready on the fifth frame
			}
			return false;
		});
	}
	Check(triesOfOne == 5 && before1 == 7 && list.Size() == 1 && expired == 0, "repair list: retried each frame until ready (tries=5), the first request kept");
	for (std::uint32_t frame = 11; frame <= RetryList::kMaxTries + 5; ++frame) {
		expired += list.Tick([](RetryList::Entry&) { return false; });
	}
	Check(expired == 1 && list.Size() == 0, "repair list: an entry that never becomes ready expires after 600 tries");

	for (std::uint32_t id = 0; id < RetryList::kCapacity + 3; ++id) {
		list.Add({ 1000 + id, 7 });
	}
	std::uint32_t first = 0;
	list.Tick([&](RetryList::Entry& e) {
		first = first ? first : e.request.id;
		return true;
	});
	Check(list.TakeDropped() == 3 && first == 1003 && list.Size() == 0, "repair list: 2048 entries, when full the oldest goes");
}

static void TestFrameGate()
{
	using R = FrameGate::Result;
	FrameGate g;
	Check(g.Step(0, 0, 5) == R::NotMain && g.Step(0, 7, 5) == R::NotMain && g.Frames() == 0, "frame gate: main thread id 0: no run (fail closed)");
	Check(g.Step(7, 8, 5) == R::NotMain && g.Frames() == 0, "frame gate: another thread: no run, the frame is not claimed");
	Check(g.Step(7, 7, 5) == R::Run && g.Frames() == 1, "frame gate: the first main-thread call runs");
	Check(g.Step(7, 7, 5) == R::SameFrame && g.SameFrames() == 1, "frame gate: the same frame again: no run");
	Check(g.Step(7, 8, 6) == R::NotMain && g.Step(7, 7, 6) == R::Run && g.Frames() == 2, "frame gate: the next frame runs (another thread first did not claim it)");
	FrameGate w;
	Check(w.Step(7, 7, 0xFFFFFFFFu) == R::Run && w.Step(7, 7, 0) == R::Run && w.Step(7, 7, 0) == R::SameFrame, "frame gate: the counter wraps from 0xFFFFFFFF to 0");
	Check(g.Calls() == 7 && g.NotMainCalls() == 4 && g.SameFrames() == 1 && g.Frames() == 2, "frame gate: counters");
}

// Fix round "clothes after the outfit reset": the watch of a body that had no 3D at the clothes decision.
static void TestWatch()
{
	using clothes::Watch;
	using clothes::WatchAct;
	using clothes::WatchStep;
	using clothes::kWatchEquipEvery;
	using clothes::kWatchEquips;
	using clothes::kWatchFor3D;
	using clothes::kWatchSettle;

	// Never drawn: waits, then gives up exactly at kWatchFor3D, never equips.
	{
		Watch    w;
		WatchAct a = WatchAct::Wait;
		std::uint32_t n = 0;
		while ((a = WatchStep(w, false, false, true)) == WatchAct::Wait) {
			++n;
		}
		Check(a == WatchAct::DoneNo3D && n + 1 == kWatchFor3D && w.equips == 0, "watch: no 3D -> ends after kWatchFor3D frames, no equip");
	}
	// Run 5's body: drawn, clothes still worn after the settle -> done, no equip; nothing is looked at before the settle.
	{
		Watch w;
		Check(WatchStep(w, false, false, true) == WatchAct::Wait && WatchStep(w, false, false, true) == WatchAct::Wait, "watch: waits for the 3D");
		bool early = false;
		for (std::uint32_t i = 0; i < kWatchSettle; ++i) {
			early |= WatchStep(w, true, false, true) != WatchAct::Wait;  // unworn during the reset: not acted on yet
		}
		Check(!early, "watch: nothing done while the outfit reset may still run (kWatchSettle frames after the first 3D)");
		Check(WatchStep(w, true, true, true) == WatchAct::DoneWorn && w.equips == 0, "watch: worn after the settle -> done, no equip");
	}
	// Unworn after the reset: one equip, retried every kWatchEquipEvery, done once worn.
	{
		Watch w;
		for (std::uint32_t i = 0; i < kWatchSettle; ++i) {
			WatchStep(w, true, false, true);
		}
		Check(WatchStep(w, true, false, true) == WatchAct::Equip && w.equips == 1, "watch: unworn and carried after the settle -> equip");
		bool waited = true;
		for (std::uint32_t i = 1; i < kWatchEquipEvery; ++i) {
			waited &= WatchStep(w, true, false, true) == WatchAct::Wait;
		}
		Check(waited && WatchStep(w, true, false, true) == WatchAct::Equip && w.equips == 2, "watch: the next equip comes kWatchEquipEvery frames later");
		Check(WatchStep(w, true, true, true) == WatchAct::DoneWorn && w.equips == 2, "watch: worn -> done");
	}
	// Bounded: at most kWatchEquips equips, then FAILED.
	{
		Watch    w;
		WatchAct a = WatchAct::Wait;
		std::uint32_t steps = 0, equips = 0;
		while ((a = WatchStep(w, true, false, true)) == WatchAct::Wait || a == WatchAct::Equip) {
			equips += a == WatchAct::Equip ? 1u : 0u;
			++steps;
		}
		Check(a == WatchAct::DoneFailed && equips == kWatchEquips && w.equips == kWatchEquips && steps == kWatchSettle + kWatchEquips * kWatchEquipEvery,
			"watch: at most kWatchEquips equips, then FAILED");
	}
	// Taken (nothing carried): no equip, done. A drawn body that stops being drawn (cell left) keeps its settle count.
	{
		Watch w;
		for (std::uint32_t i = 0; i < kWatchSettle; ++i) {
			WatchStep(w, i % 2 == 0, false, false);
		}
		Check(WatchStep(w, false, false, false) == WatchAct::DoneTaken && w.equips == 0, "watch: nothing carried after the settle -> taken, no equip");
	}
}

static void TestIdTable()
{
	static IdTable<4> table;
	std::uint32_t     v = 0;
	table.Add(1, 0x18, 1000, 0);
	table.Add(1, 0x07, 1001, 0);  // a later note for the same body: the first is kept
	Check(table.Find(1, &v) && v == 0x18, "id table: the first value for an id is kept");
	Check(table.Take(1, v) && v == 0x18 && !table.Find(1), "id table: take returns it and removes it");
	table.Add(2, 1, 1000, 0);
	table.Add(3, 1, 1001, 0);
	table.Add(4, 1, 1002, 0);
	table.Add(5, 1, 1003, 0);
	Check(table.TakeEvicted() == 0, "id table: no eviction while there is room");
	table.Add(6, 1, 1004, 0);  // full: the oldest (2) makes room, counted
	Check(table.Find(6) && table.Find(3) && table.Find(4) && table.Find(5) && !table.Find(2) && table.TakeEvicted() == 1 && table.TakeEvicted() == 0,
		"id table: full, the oldest entry makes room and the eviction is counted");
	table.Tick(1004 + IdTable<4>::kMaxAgeMs + 1, IdTable<4>::kMaxAgeFrames);
	Check(table.Find(3) && table.Find(4) && table.Find(6), "id table: older than 2 seconds but not 120 frames: kept (a slow stretch does not drop a note)");
	table.Tick(1001 + IdTable<4>::kMaxAgeMs, IdTable<4>::kMaxAgeFrames + 1);
	Check(table.Find(3) && table.Find(4) && table.Find(6), "id table: older than 120 frames but not 2 seconds: kept");
	table.Tick(1001 + IdTable<4>::kMaxAgeMs + 1, IdTable<4>::kMaxAgeFrames + 1);
	Check(!table.Find(3) && table.Find(4) && table.Find(6), "id table: an entry goes once older than 2 seconds of real time and 120 frames");
	table.Tick(1004 + IdTable<4>::kMaxAgeMs + 1, IdTable<4>::kMaxAgeFrames + 1);
	Check(!table.Find(4) && !table.Find(5) && !table.Find(6),
		"id table: all gone once older than both (not proof against a save load: a note can outlive a load by up to 120 frames)");
}

static void TestQueue()
{
	struct Item
	{
		std::uint32_t thread, n, check;
	};
	static MpscQueue<Item, 1024> queue;
	constexpr std::uint32_t      kThreads = 6, kEach = 200000;
	std::atomic<std::uint32_t>   running{ kThreads };
	std::atomic<std::uint64_t>   pushed{ 0 };
	std::vector<std::thread>     threads;
	for (std::uint32_t t = 0; t < kThreads; ++t) {
		threads.emplace_back([&, t] {
			for (std::uint32_t n = 1; n <= kEach; ++n) {
				pushed += queue.Push(Item{ t, n, n ^ (t * 0x9E3779B9u) });
			}
			--running;
		});
	}
	std::uint32_t last[kThreads]{};
	std::uint64_t popped = 0;
	bool          good = true;
	Item          item{};
	for (;;) {
		const bool done = running == 0;
		while (queue.Pop(item)) {
			good &= item.thread < kThreads && item.check == (item.n ^ (item.thread * 0x9E3779B9u)) && item.n > last[item.thread];
			last[item.thread] = item.n;
			++popped;
		}
		if (done) {
			break;
		}
	}
	for (auto& t : threads) {
		t.join();
	}
	Check(good && popped == pushed && popped + queue.TakeDropped() == std::uint64_t{ kThreads } * kEach, "queue: 6 writers, order kept, nothing torn, drops counted");
}

// Fix round "pending state cleared on load" (LoadEpoch.h): the lists empty, ring items from before the load dropped
// at the pop, where the clear runs.
static void TestLoadClear()
{
	{
		static IdTable<8> table;
		table.Add(1, 7, 0, 0);
		table.Add(2, 0x18, 0, 0);
		Check(table.Clear() == 2 && !table.Find(1) && !table.Find(2) && table.Clear() == 0, "load clear: the note table empties, gives how many");
		table.Add(1, 3, 0, 0);
		std::uint32_t v = 0;
		Check(table.Take(1, v) && v == 3, "load clear: a note after the clear is the first one for that id");
	}
	{
		static RetryList list;
		for (std::uint32_t id = 0; id < RetryList::kCapacity + 2; ++id) {
			list.Add({ 10 + id, 7 });  // wraps the ring
		}
		list.TakeDropped();
		Check(list.Clear() == RetryList::kCapacity && list.Size() == 0 && list.Clear() == 0, "load clear: the repair list empties, gives how many");
		list.Add({ 10, 7 });  // was pending before the clear: a new entry, not a duplicate
		list.Add({ 5, 7 });
		std::vector<std::uint32_t> order;
		bool                       fresh = true;
		list.Tick([&](RetryList::Entry& e) {
			order.push_back(e.request.id);
			fresh &= e.tries == 1;
			return false;
		});
		Check(list.Size() == 2 && fresh && order == std::vector<std::uint32_t>{ 10, 5 }, "load clear: requests after the clear are kept, in order, tries from 1");
	}
	{
		struct Item
		{
			std::uint32_t id, epoch;
		};
		static LoadEpoch             epoch;
		static MpscQueue<Item, 16>   ring;
		const std::uint32_t          before = epoch.Now();
		ring.Push({ 1, epoch.Now() });
		ring.Push({ 2, epoch.Now() });
		epoch.Next();  // PreLoadGame
		ring.Push({ 3, epoch.Now() });
		ring.Push({ 4, before });  // a hook that read the epoch just before the message, pushed just after
		std::vector<std::uint32_t> kept;
		std::uint32_t              stale = 0;
		Item                       item{};
		while (ring.Pop(item)) {
			if (epoch.Current(item.epoch)) {
				kept.push_back(item.id);
			} else {
				++stale;
			}
		}
		Check(epoch.Now() == before + 1 && stale == 3 && kept == std::vector<std::uint32_t>{ 3 },
			"load clear: ring items stamped before the load are dropped at the pop, also one pushed after it");
		epoch.Next();
		Check(!epoch.Current(before + 1) && epoch.Current(before + 2), "load clear: each load moves the epoch on");
	}
	{
		Check(WhereToClear(7, 7, false) == ClearAt::Now, "load clear: the message on the engine's main thread, no job running: cleared in the handler");
		Check(WhereToClear(7, 8, false) == ClearAt::FrameSeat, "load clear: the message on another thread: cleared at the next frame seat");
		Check(WhereToClear(7, 7, true) == ClearAt::FrameSeat, "load clear: the message from inside a job: cleared at the next frame seat");
		Check(WhereToClear(0, 0, false) == ClearAt::FrameSeat, "load clear: main thread id unknown (0): cleared at the next frame seat");
	}
}

// ---------------------------------------------------------------- INI, names, suits

static void TestSettings()
{
	{
		Settings                 s = DefaultSettings();
		std::vector<std::string> problems;
		ParseIni("", s, problems);
		Check(s.enabled && s.takeAllTakesWornGear && s.giveClothes && !s.logChecks && problems.empty(), "INI: empty file = defaults");
		Check(s.pools[kPool_CrimsonFleet] == std::vector<std::uint32_t>{ 0x0016D50B, 0x0022766D } && s.pools[kPool_Mercenary] == std::vector<std::uint32_t>{ 0x00228826 } &&
				  s.pools[kPool_Work].size() == 4 && s.pools[kPool_Varuun] == s.pools[kPool_Work] && s.pools[kPool_Default] == std::vector<std::uint32_t>{ 0x0001D1D7 },
			"INI: default pools as in Docs/PLAN-V1.md 3.7");
		Check(s.rivalDlls == std::vector<std::string>{ "StrippingArmor.dll", "LootWornArmor.dll" } && s.rivalPlugins == std::vector<std::string>{ "StrippingArmor.esm" },
			"INI: default rival names");
	}
	{
		Settings                 s = DefaultSettings();
		std::vector<std::string> problems;
		ParseIni("\xEF\xBB\xBF[General]\r\nbEnabled = 0 ; off\r\nbTakeAllTakesWornGear=0\nbgiveclothes=1\nbLogChecks=1\n"
				 "sClothes_Work = 0x1234, abcd\nsClothes_Default=zz\nsRivalDlls=a.dll , ,b.dll\nsRivalPlugins=\nbBogus=1\nnoequals\nbGiveClothes=2\n",
			s, problems);
		Check(!s.enabled && !s.takeAllTakesWornGear && s.giveClothes && s.logChecks, "INI: flags, case of keys ignored, comments and BOM");
		Check(s.pools[kPool_Work] == std::vector<std::uint32_t>{ 0x1234, 0xABCD } && s.pools[kPool_Default] == std::vector<std::uint32_t>{ 0x0001D1D7 },
			"INI: a pool is replaced; a bad pool keeps the default");
		Check(s.rivalDlls == std::vector<std::string>{ "a.dll", "b.dll" } && s.rivalPlugins.empty(), "INI: name lists, blanks dropped, empty list");
		Check(problems.size() == 4, "INI: bad pool, unknown key, line without '=', bad flag are reported");
	}
	{
		std::vector<std::uint32_t> ids;
		Check(ParseFormIds("0x0016D50B,22766D", ids) && ids.size() == 2 && ids[1] == 0x22766D && !ParseFormIds("0x0", ids) && !ParseFormIds("123456789", ids) &&
				  ParseFormIds("", ids) && ids.empty(),
			"INI: form id lists");
		Check(SameName("StrippingArmor.ESM", "strippingarmor.esm") && !SameName("a.esm", "a.esp"), "names compare without case");
		Check(PluginsTxtHasActive("# comment\r\n*Starfield.esm\r\nStrippingArmor.esm\r\n*marthLootFix-SellPrice.esm\r\n", "marthlootfix-sellprice.esm") &&
				  !PluginsTxtHasActive("*Starfield.esm\nStrippingArmor.esm\n", "StrippingArmor.esm"),
			"Plugins.txt: only active lines count");
	}
	{
		const std::size_t n = std::size(kSuitFamilies);
		bool              sorted = n > 50;
		for (std::size_t i = 1; i < n; ++i) {
			sorted &= kSuitFamilies[i - 1].suit < kSuitFamilies[i].suit;
		}
		bool found = true;
		for (std::size_t i = 0; i < n; ++i) {
			found &= FindSuit(kSuitFamilies[i].suit) == &kSuitFamilies[i];
		}
		Check(sorted && found && !FindSuit(0) && !FindSuit(0xFFFFFFFF) && !FindSuit(kSuitFamilies[0].suit + 1), "suit table: sorted, every suit found, others not");
		const SuitFamilyEntry* cf = FindSuit(0x00004E78);
		Check(cf && cf->family == SuitFamily::Work, "suit table: Spacesuit_SpaceTrucker_Generic is a work suit");
		bool families = std::count_if(kSuitFamilies, kSuitFamilies + n, [](const SuitFamilyEntry& e) { return e.family == SuitFamily::CrimsonFleet; }) > 0 &&
		                std::count_if(kSuitFamilies, kSuitFamilies + n, [](const SuitFamilyEntry& e) { return e.family == SuitFamily::Mercenary; }) > 0 &&
		                std::count_if(kSuitFamilies, kSuitFamilies + n, [](const SuitFamilyEntry& e) { return e.family == SuitFamily::Varuun; }) > 0;
		Check(families && static_cast<std::uint32_t>(SuitFamily::Work) == kPool_Work && static_cast<std::uint32_t>(SuitFamily::Varuun) == kPool_Varuun &&
				  static_cast<std::uint32_t>(SuitFamily::Mercenary) == kPool_Mercenary && static_cast<std::uint32_t>(SuitFamily::CrimsonFleet) == kPool_CrimsonFleet,
			"suit table: every family present, family = pool index");
	}
}

// The INI that ships must parse without a problem and give exactly the built-in defaults.
static void TestShippedIni(const char* path)
{
	const auto               bytes = ReadFile(path);
	Settings                 s = DefaultSettings();
	s.pools[kPool_Work].clear();
	s.rivalDlls.clear();
	std::vector<std::string> problems;
	ParseIni(std::string_view(reinterpret_cast<const char*>(bytes.data()), bytes.size()), s, problems);
	const Settings d = DefaultSettings();
	bool           same = !bytes.empty() && problems.empty() && s.enabled == d.enabled && s.takeAllTakesWornGear == d.takeAllTakesWornGear &&
	                      s.giveClothes == d.giveClothes && s.logChecks == d.logChecks && s.rivalDlls == d.rivalDlls && s.rivalPlugins == d.rivalPlugins;
	for (std::uint32_t p = 0; p < kPoolCount; ++p) {
		same &= s.pools[p] == d.pools[p];
	}
	for (const char* key : { "bEnabled=", "bTakeAllTakesWornGear=", "bGiveClothes=", "bLogChecks=", "sRivalDlls=", "sRivalPlugins=" }) {
		same &= std::search(bytes.begin(), bytes.end(), key, key + std::strlen(key)) != bytes.end();
	}
	Check(same, "shipped marthLootFix.ini: every key present, parses cleanly, equals the built-in defaults");
}

int main(int argc, char** argv)
{
	if (argc != 4) {
		std::puts("usage: HostTest <Starfield.exe> <versionlib-1-16-244-0.bin> <marthLootFix.ini>");
		return 2;
	}
	TestShippedIni(argv[3]);
	TestSeats(argv[1], argv[2]);
	TestRule();
	TestEligible();
	TestLootSearch();
	TestRetryList();
	TestIdTable();
	TestWatch();
	TestLoadClear();
	TestFrameGate();
	TestQueue();
	TestSettings();
	std::printf("HostTest: %d failure(s)\n", g_failures);
	return g_failures != 0;
}
