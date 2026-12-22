// Loads the finished DLL the way SFSE does, but inside this test program instead of the game.
// The game's file is copied to its preferred address as plain data, so every seat and range is verified and
// patched for real. The game data the plugin reads after data load (keywords, the human race, the clothes, the
// optional sell-price plugin) is faked by small stand-ins for two lookup functions. The game itself never runs.
#include <Windows.h>
#include <ShlObj.h>

#include "PluginAPI.h"

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

namespace
{
	constexpr std::uint64_t kBase = 0x140000000;
	constexpr std::uint32_t kMaskSlot = 0x4CB9BE8;
	constexpr std::uint32_t kMaskFunction = 0x18E5650;
	constexpr std::uint32_t kLookupForm = 0x5DE3B0;
	constexpr std::uint32_t kLookupFile = 0x598430;
	constexpr std::uint32_t kDataHandler = 0x5FD9B28;
	constexpr std::uint32_t kKeywordSlots[] = { 0x5F00800, 0x5F00858, 0x5F008B0, 0x5F00908, 0x5F00960, 0x5EFCB78 };  // suit, helmet, pack, body, head, ShowWorn
	constexpr std::uint32_t kSeatsPatched = 7;
	constexpr std::uint32_t kFrameSeat = 0x1888504;     // S10: call 0x28D7FD0 in the main-loop pass
	constexpr std::uint32_t kRunQueue = 0x28D7FD0;      // the command-queue run it calls
	constexpr std::uint32_t kMainThreadId = 0x5E71700;  // u32
	constexpr std::uint32_t kFrameCounter = 0x58D5870;  // u32
	constexpr std::uint32_t kSaveLoadManager = 0x5E6D6E8;  // void*: the save/load manager (LoadWatch.h)
	int                     g_failures = 0;

	void Check(bool ok, const char* what)
	{
		std::printf("%s %s\n", ok ? "ok  " : "FAIL", what);
		g_failures += !ok;
	}

	// --- stand-in for SFSE ---
	std::uint8_t*                         g_pool = nullptr;
	SFSEMessagingInterface::EventCallback g_listener = nullptr;
	SFSETaskInterface::ITaskDelegate*     g_frame = nullptr;  // the dev build's counting task (the release has none)
	int                                   g_pools = 0;
	bool                                  g_taskAsked = false;

	void* Pool(PluginHandle, std::size_t size) { ++g_pools; return size <= 0x1000 ? g_pool + 8 : nullptr; }  // odd alignment on purpose
	bool  Listen(PluginHandle, const char*, SFSEMessagingInterface::EventCallback callback) { g_listener = callback; return true; }
	void  Once(SFSETaskInterface::ITaskDelegate*) {}
	void  Permanent(SFSETaskInterface::ITaskDelegate* task) { g_frame = task; }

	SFSETrampolineInterface g_trampoline{ 1, Pool, Pool };
	SFSEMessagingInterface  g_messaging{ 1, Listen, nullptr };
	SFSETaskInterface       g_task{ 1, Once, Permanent };

	void* Query(std::uint32_t id)
	{
		switch (id) {
		case kInterface_Trampoline: return &g_trampoline;
		case kInterface_Messaging: return &g_messaging;
		case kInterface_Task: g_taskAsked = true; return &g_task;
		default: return nullptr;
		}
	}
	PluginHandle Handle() { return 7; }

	template <class T>
	void Put(void* object, std::size_t offset, T value)
	{
		std::memcpy(static_cast<std::uint8_t*>(object) + offset, &value, sizeof(value));
	}

	// --- fake game data ---
	bool g_raceShowsWorn = false;
	bool g_sellPlugin = false;
	bool g_sellLight = false;

	alignas(16) std::uint8_t g_keywords[6][0x40];
	alignas(16) std::uint8_t g_human[0x40];
	alignas(16) std::uint8_t g_race[0x200];
	alignas(16) std::uint8_t g_armor[0x300];
	alignas(16) std::uint8_t g_perk[0x80];
	alignas(16) std::uint8_t g_file[0x300];
	alignas(16) std::uint8_t g_dataHandler[0x2000];
	std::uint32_t            g_perkAsked = 0;

	bool RaceHas(void*, void* keyword, void**) { return g_raceShowsWorn && keyword == g_keywords[5]; }
	bool ArmorHas(void*, void* keyword, void** context)
	{
		*context = nullptr;
		return keyword == g_keywords[3];
	}
	bool NotHuman(void*, void*, void** context)
	{
		*context = nullptr;
		return false;
	}
	bool Playable(void*, void*) { return true; }

	void* g_raceKeywords[4] = { nullptr, reinterpret_cast<void*>(&RaceHas) };
	void* g_armorKeywords[4] = { nullptr, reinterpret_cast<void*>(&ArmorHas) };
	void* g_notHumanKeywords[4] = { nullptr, reinterpret_cast<void*>(&NotHuman) };
	void* g_armorVtable[0x200 / 8] = {};

	void* FakeLookupForm(std::uint32_t id)
	{
		if (id == 0x0025E194) {
			return g_human;
		}
		if (id == 0x0000347D) {
			return g_race;
		}
		if (id == 0x0001D1D7) {
			return g_armor;
		}
		if ((id & 0xFFF) == 0x800 && (id >> 24) >= 0xFD) {
			g_perkAsked = id;
			return g_perk;
		}
		if (id == 0x05000800) {
			g_perkAsked = id;
			return g_perk;
		}
		return nullptr;
	}

	void* FakeLookupFile(void* dataHandler, const char* name)
	{
		if (dataHandler != g_dataHandler || !g_sellPlugin || _stricmp(name, "marthLootFix-SellPrice.esm") != 0) {
			return nullptr;
		}
		Put<std::uint32_t>(g_file, 0x1B8, g_sellLight ? 0x100u : 0u);
		Put<std::uint8_t>(g_file, 0x218, g_sellLight ? 0xFE : 0x05);
		Put<std::uint16_t>(g_file, 0x21A, 0x003);
		return g_file;
	}

	void MakeFakeData(std::uint8_t* image, std::vector<std::uint8_t>& pristine)
	{
		for (auto& k : g_keywords) {
			Put<std::uint8_t>(k, 0x2E, 0x04);
		}
		Put<std::uint8_t>(g_human, 0x2E, 0x04);
		Put<std::uint8_t>(g_race, 0x2E, 0x11);
		Put<void*>(g_race, 0xA0, g_raceKeywords);
		g_armorVtable[0x130 / 8] = reinterpret_cast<void*>(&Playable);
		Put<void*>(g_armor, 0, g_armorVtable);
		Put<std::uint8_t>(g_armor, 0x2E, 0x22);
		Put<std::uint32_t>(g_armor, 0x28, 0x0001D1D7u);
		Put<void*>(g_armor, 0x230, g_armorKeywords);
		Put<std::uint8_t>(g_perk, 0x2E, 0x6A);
		for (std::size_t i = 0; i < std::size(kKeywordSlots); ++i) {
			Put<void*>(image, kKeywordSlots[i], g_keywords[i]);
			Put<void*>(pristine.data(), kKeywordSlots[i], g_keywords[i]);
		}
		Put<void*>(image, kDataHandler, g_dataHandler);
		Put<void*>(pristine.data(), kDataHandler, g_dataHandler);
	}

	// mov rax, imm64; jmp rax over the first 12 bytes of a game function. Only between Load (which checks the
	// first bytes of every called function) and data load (which checks only the six seats and the ranges).
	std::uint8_t g_saved[2][12];
	void Stub(std::uint8_t* image, bool on)
	{
		const std::uint32_t at[2] = { kLookupForm, kLookupFile };
		const void*         to[2] = { reinterpret_cast<void*>(&FakeLookupForm), reinterpret_cast<void*>(&FakeLookupFile) };
		for (int i = 0; i < 2; ++i) {
			if (on) {
				std::memcpy(g_saved[i], image + at[i], 12);
				image[at[i]] = 0x48;
				image[at[i] + 1] = 0xB8;
				Put<const void*>(image, at[i] + 2, to[i]);
				image[at[i] + 10] = 0xFF;
				image[at[i] + 11] = 0xE0;
			} else {
				std::memcpy(image + at[i], g_saved[i], 12);
			}
		}
		FlushInstructionCache(GetCurrentProcess(), image, 0x6000000);
	}

	std::vector<std::uint8_t> MapGame(const wchar_t* path)
	{
		std::ifstream             in(path, std::ios::binary);
		std::vector<std::uint8_t> file{ std::istreambuf_iterator<char>(in), {} };
		if (file.size() < 0x1000) {
			return {};
		}
		const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS64*>(file.data() + reinterpret_cast<const IMAGE_DOS_HEADER*>(file.data())->e_lfanew);
		auto*       image = static_cast<std::uint8_t*>(VirtualAlloc(reinterpret_cast<void*>(kBase), nt->OptionalHeader.SizeOfImage, MEM_COMMIT | MEM_RESERVE | MEM_WRITE_WATCH, PAGE_EXECUTE_READWRITE));
		if (!image) {
			return {};
		}
		std::memcpy(image, file.data(), nt->OptionalHeader.SizeOfHeaders);
		const auto* section = IMAGE_FIRST_SECTION(nt);
		for (int i = 0; i < nt->FileHeader.NumberOfSections; ++i) {
			std::memcpy(image + section[i].VirtualAddress, file.data() + section[i].PointerToRawData, (std::min)(section[i].SizeOfRawData, section[i].Misc.VirtualSize));
		}
		g_pool = static_cast<std::uint8_t*>(VirtualAlloc(image + nt->OptionalHeader.SizeOfImage + 0x100000, 0x2000, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE));
		return { image, image + nt->OptionalHeader.SizeOfImage };
	}

	// Makes GetModuleHandle(nullptr) treat the copied image as the main program.
	void PretendToBeGame()
	{
		auto* peb = reinterpret_cast<std::uint8_t*>(__readgsqword(0x60));
		auto* ldr = *reinterpret_cast<std::uint8_t**>(peb + 0x18);
		auto* first = *reinterpret_cast<std::uint8_t**>(ldr + 0x10);  // InLoadOrder: the exe comes first
		*reinterpret_cast<std::uint64_t*>(first + 0x30) = kBase;
		*reinterpret_cast<std::uint64_t*>(peb + 0x10) = kBase;
	}

	// True when the page was written since the last reset, even if the old bytes were put back.
	bool PageWritten(std::uint32_t rva)
	{
		void*     page = nullptr;
		ULONG_PTR count = 1;
		DWORD     granularity = 0;
		if (GetWriteWatch(0, reinterpret_cast<void*>(kBase + (rva & ~0xFFFu)), 0x1000, &page, &count, &granularity) != 0) {
			std::puts("FAIL GetWriteWatch");
			++g_failures;
		}
		return count != 0;
	}

	std::wstring KnownFolder(REFKNOWNFOLDERID id)
	{
		PWSTR path = nullptr;
		if (FAILED(SHGetKnownFolderPath(id, KF_FLAG_CREATE, nullptr, &path))) {
			return {};
		}
		std::wstring out = path;
		CoTaskMemFree(path);
		return out;
	}

	std::string ReadLog()
	{
		const std::wstring path = KnownFolder(FOLDERID_Documents) + L"\\My Games\\Starfield\\SFSE\\Logs\\marthLootFix.log";
		const HANDLE       file = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr);
		std::string        text(1 << 20, 0);
		DWORD              done = 0;
		if (file != INVALID_HANDLE_VALUE) {
			ReadFile(file, text.data(), static_cast<DWORD>(text.size()), &done, nullptr);
			CloseHandle(file);
		}
		text.resize(done);
		return text;
	}

	bool Logged(const char* text) { return ReadLog().find(text) != std::string::npos; }

	void WriteText(const std::wstring& path, const char* text)
	{
		std::ofstream out(path, std::ios::binary | std::ios::trunc);
		out << text;
	}

	std::wstring IniPath()
	{
		wchar_t exe[MAX_PATH];
		GetModuleFileNameW(nullptr, exe, MAX_PATH);
		std::wstring path = exe;
		path.resize(path.find_last_of(L"\\/") + 1);
		return path + L"Data\\SFSE\\Plugins\\marthLootFix.ini";
	}

	std::size_t PatchedPlaces(const std::uint8_t* image, const std::vector<std::uint8_t>& pristine, std::size_t* bytes)
	{
		std::size_t changed = 0, runs = 0;
		for (std::size_t i = 0; i < pristine.size(); ++i) {
			if (image[i] != pristine[i]) {
				++changed;
				runs += i < 8 || std::memcmp(image + i - 8, pristine.data() + i - 8, 8) == 0;
			}
		}
		if (bytes) {
			*bytes = changed;
		}
		return runs;
	}

	// None of the pages that hold a seat, or the mask slot, written since the last ResetWriteWatch.
	constexpr std::uint32_t kSeatPages[] = { 0x173245E, 0x1EAE022, 0x18E5650, 0x19480B0, 0x18DA76D, 0x1EAF3D2, kFrameSeat, kMaskSlot };
	bool Untouched()
	{
		bool none = true;
		for (const std::uint32_t rva : kSeatPages) {
			none &= !PageWritten(rva);
		}
		return none;
	}

	// Stand-in for the command-queue run 0x28D7FD0 that S10 calls: records its argument, returns a known value.
	void*        g_queueSeen = nullptr;
	int          g_queueRuns = 0;
	bool         g_queueResult = true;
	std::uint8_t g_runQueueSaved[12];
	bool         FakeRunQueue(void* queue)
	{
		g_queueSeen = queue;
		++g_queueRuns;
		return g_queueResult;
	}
	void StubRunQueue(std::uint8_t* image, bool on)
	{
		if (on) {
			std::memcpy(g_runQueueSaved, image + kRunQueue, 12);
			image[kRunQueue] = 0x48;
			image[kRunQueue + 1] = 0xB8;
			Put<const void*>(image, kRunQueue + 2, reinterpret_cast<void*>(&FakeRunQueue));
			image[kRunQueue + 10] = 0xFF;
			image[kRunQueue + 11] = 0xE0;
		} else {
			std::memcpy(image + kRunQueue, g_runQueueSaved, 12);
		}
		FlushInstructionCache(GetCurrentProcess(), image + kRunQueue, 12);
	}

	// Runs the patched call at 0x1888504 as the pass would: to where its rel32 now points, rcx = the queue.
	bool CallFrameSeat(std::uint8_t* image, void* queue)
	{
		std::int32_t rel = 0;
		std::memcpy(&rel, image + kFrameSeat + 1, 4);
		const auto target = reinterpret_cast<bool (*)(void*)>(kBase + kFrameSeat + 5 + static_cast<std::int64_t>(rel));
		return target(queue);
	}

	std::size_t Count(const std::string& text, const char* what)
	{
		std::size_t n = 0;
		for (std::size_t at = text.find(what); at != std::string::npos; at = text.find(what, at + 1)) {
			++n;
		}
		return n;
	}

	void Send(std::uint32_t type)
	{
		SFSEMessagingInterface::Message message{ "SFSE", type, 0, nullptr };
		g_listener(&message);
	}

	void DataLoaded()
	{
		SFSEMessagingInterface::Message message{ "SFSE", SFSEMessagingInterface::kMessage_PostDataLoad, 0, nullptr };
		g_listener(&message);
	}
}

int wmain(int argc, wchar_t** argv)
{
	std::setvbuf(stdout, nullptr, _IONBF, 0);
	if (argc != 3) {
		std::puts("usage: LoadTest <marthLootFix.dll> <Starfield.exe>");
		return 2;
	}
	const std::wstring ini = IniPath();
	const std::wstring pluginsTxt = KnownFolder(FOLDERID_LocalAppData) + L"\\Starfield\\Plugins.txt";
	CreateDirectoryW((KnownFolder(FOLDERID_LocalAppData) + L"\\Starfield").c_str(), nullptr);
	DeleteFileW(ini.c_str());
	DeleteFileW(pluginsTxt.c_str());

	const HMODULE dll = LoadLibraryW(argv[1]);
	if (!dll) {
		std::printf("FAIL LoadLibrary: %lu\n", GetLastError());
		return 1;
	}
	const auto  load = reinterpret_cast<bool (*)(const SFSEInterface*)>(GetProcAddress(dll, "SFSEPlugin_Load"));
	const auto* version = reinterpret_cast<const SFSEPluginVersionData*>(GetProcAddress(dll, "SFSEPlugin_Version"));
	Check(load && version && version->dataVersion == 1 && version->compatibleVersions[0] == 0x01100F40 && version->compatibleVersions[1] == 0 &&
			  version->addressIndependence == 0 && version->structureIndependence == 0 && std::strcmp(version->name, "marth Loot Fix") == 0 &&
			  version->pluginVersion == 0x01000000,
		"version data: \"marth Loot Fix\" 1.0.0, game 1.16.244 only");

	SFSEInterface sfse{ 0x00020150, 0x01100F20, 1, Query, Handle, nullptr };
	Check(!load(&sfse) && g_pools == 0 && Logged("marth Loot Fix is OFF: wrong game version"), "game 1.16.242 is refused, with the reason in the log");
	sfse.runtimeVersion = 0x01100F40;
	Check(!load(&sfse) && g_pools == 0 && Logged("outside the game image") && Logged("is OFF: a check failed"), "a program that is not Starfield is refused");

	WriteText(ini, "[General]\nbEnabled=0\n");
	Check(load(&sfse) && g_pools == 0 && !g_listener && Logged("bEnabled=0 in marthLootFix.ini: nothing is installed"), "bEnabled=0: loads, installs nothing");
	DeleteFileW(ini.c_str());

	auto pristine = MapGame(argv[2]);
	Check(!pristine.empty() && g_pool, "game file copied to its preferred address");
	if (pristine.empty() || !g_pool) {
		return 1;
	}
	PretendToBeGame();
	auto* image = reinterpret_cast<std::uint8_t*>(kBase);
	MakeFakeData(image, pristine);

	// Another plugin has taken the mask vtable slot before we load, as Starfield Engine Fixes does.
	using Mask = std::uint32_t (*)(void*);
	auto* const   slot = reinterpret_cast<Mask*>(kBase + kMaskSlot);
	const HMODULE other = LoadLibraryW(L"FakeEngineFixes.dll");
	const auto    takeSlot = other ? reinterpret_cast<bool (*)(Mask*, Mask)>(GetProcAddress(other, "TakeSlot")) : nullptr;
	Check(takeSlot && takeSlot(slot, reinterpret_cast<Mask>(kBase + kMaskFunction)), "another plugin takes the mask slot first");
	const Mask taken = *slot;
	std::memcpy(pristine.data() + kMaskSlot, &taken, sizeof(taken));
	Check(PageWritten(kMaskSlot), "write watch notices that write");
	ResetWriteWatch(image, pristine.size());

	// --- refused at load: nothing written, no listener ---
	g_listener = nullptr;
	image[0x18DA76D + 1] ^= 1;
	ResetWriteWatch(image, pristine.size());
	Check(!load(&sfse) && Untouched() && g_pools == 0 && !g_listener && Logged("REFUSED  S7") && Logged("checks: 41 seats and 12 ranges, 1 refused") && Logged("is OFF"),
		"one changed byte in one seat refuses everything at load");
	image[0x18DA76D + 1] ^= 1;
	image[0x18E5690] ^= 1;
	ResetWriteWatch(image, pristine.size());
	Check(!load(&sfse) && Untouched() && g_pools == 0 && !g_listener && Logged("REFUSED  range mask function dead early-out") && Logged("is OFF"),
		"one changed byte in the dead early-out refuses everything at load");
	image[0x18E5690] ^= 1;
	image[0x1732210] ^= 1;
	Check(!load(&sfse) && !g_listener && Logged("REFUSED  range IsItemShownInUI worn-armour clause"), "one changed byte in IsItemShownInUI's clause refuses everything");
	image[0x1732210] ^= 1;
	image[0xB6B750 + 3] ^= 1;
	Check(!load(&sfse) && !g_listener && Logged("REFUSED  WornCount"), "a changed called function refuses everything");
	image[0xB6B750 + 3] ^= 1;
	Check(std::memcmp(image, pristine.data(), pristine.size()) == 0, "after the refusals not one byte of the image has changed");

	// --- accepted at load, refused at data load: still nothing written ---
	const auto standDown = [&](const char* what, const char* expect, auto&& before, auto&& after) {
		g_listener = nullptr;
		const bool loaded = load(&sfse) && g_listener && Logged("all checks passed; the seats are installed once the game data has loaded");
		Stub(image, true);
		before();
		ResetWriteWatch(image, pristine.size());
		DataLoaded();
		const bool untouched = Untouched();
		after();
		Stub(image, false);
		Check(loaded && untouched && Logged(expect) && Logged("**** marth Loot Fix is OFF") && !Logged("READY") && std::memcmp(image, pristine.data(), pristine.size()) == 0, what);
	};
	standDown("a LootableCount byte changed by another plugin after our load: stand down", "REFUSED  range LootableCount worn-armour clause",
		[&] { image[0x1732440] ^= 1; }, [&] { image[0x1732440] ^= 1; });
	standDown("a seat changed after our load: stand down", "REFUSED  S9 Actor::RemoveItem", [&] { image[0x19480B0] = 0xE9; },
		[&] { image[0x19480B0] = 0x48; });
	standDown("another plugin rewrote the call at 0x1888504 after our load: stand down", "REFUSED  S10 main-loop pass: command-queue run call",
		[&] { image[kFrameSeat + 1] ^= 1; }, [&] { image[kFrameSeat + 1] ^= 1; });
	WriteText(ini, "[General]\nsRivalDlls=SomethingElse.dll,FakeEngineFixes.dll\n");
	standDown("a rival DLL in sRivalDlls: stand down", "FakeEngineFixes.dll is loaded, a mod that does the same job", [] {}, [] {});
	DeleteFileW(ini.c_str());
	WriteText(pluginsTxt, "# test\r\n*Starfield.esm\r\n*StrippingArmor.esm\r\n");
	standDown("a rival plugin active in Plugins.txt: stand down", "StrippingArmor.esm is active in Plugins.txt", [] {}, [] {});
	WriteText(pluginsTxt, "*Starfield.esm\r\nStrippingArmor.esm\r\n");
	standDown("HumanRace already shows worn items: stand down", "HumanRace already carries ShowWornItemsKeyword", [] { g_raceShowsWorn = true; },
		[] { g_raceShowsWorn = false; });

	// --- installed ---
	ResetWriteWatch(image, pristine.size());
	g_sellPlugin = true;
	g_sellLight = true;
	g_listener = nullptr;
	g_frame = nullptr;
	g_taskAsked = false;
	WriteText(ini, "[General]\nbLogChecks=1\n");  // for the frame seat's "first run" line
	Check(load(&sfse) && g_listener, "the correct game is accepted at load");
	Stub(image, true);
	DataLoaded();
	Stub(image, false);
	DeleteFileW(ini.c_str());
	const bool dev = Logged("DEV BUILD");
	Check(Logged("marth Loot Fix READY: all 7 seats installed, 12 engine ranges vanilla, clothes on, take all takes worn gear"), "installed at data load: READY line (7 seats, 12 ranges)");
	Check(Logged("installed S10 main-loop pass: command-queue run call at 0x1888504"), "S10 installed at 0x1888504");
	Check(g_perkAsked == 0xFE003800 && Logged("sell price: marthLootFix-SellPrice.esm is loaded, perk FE003800 will be given to the player"),
		"sell-price perk found in a light plugin: FE + small index 003 + 800");
	Check(Logged("clothes: sClothes_CrimsonFleet: 0016D50B is not a playable ARMO") && !Logged("sClothes_Default: 0001D1D7"), "clothes pools checked, the default kept");
	std::size_t changed = 0;
	const std::size_t runs = PatchedPlaces(image, pristine, &changed);
	std::printf("     %zu bytes changed in %zu places\n", changed, runs);
	Check(runs == kSeatsPatched && changed <= kSeatsPatched * 5 && image[kFrameSeat] == 0xE8, "exactly the 7 seats changed (S10 still a call)");
	Check(PageWritten(0x1732350) && PageWritten(kMaskFunction) && PageWritten(0x19480B0) && PageWritten(kFrameSeat), "write watch sees our patches");
	Check(!PageWritten(kMaskSlot) && *slot == taken, "the mask slot 0x4CB9BE8 was never written, not even temporarily");
	if (dev) {
		Check(g_taskAsked && g_frame != nullptr, "dev build: the counting SFSE task is registered");
		for (int i = 0; i < 3; ++i) {
			g_frame->Run();  // counts only
		}
	} else {
		Check(!g_taskAsked && g_frame == nullptr, "release: no SFSE task interface asked for, no SFSE task registered");
	}

	// The frame seat, driven through the patched call with a stand-in for 0x28D7FD0 (Docs/PLAN-THREADING.md 4.4).
	{
		auto* const   mainId = reinterpret_cast<std::uint32_t*>(image + kMainThreadId);
		auto* const   frame = reinterpret_cast<std::uint32_t*>(image + kFrameCounter);
		std::uint32_t queue[4]{};
		StubRunQueue(image, true);
		*mainId = 0;
		*frame = 5;
		g_queueRuns = 0;
		g_queueResult = true;
		bool ok = CallFrameSeat(image, queue) && g_queueRuns == 1 && g_queueSeen == queue;
		Check(ok && Logged("!!!! frame seat: called on thread ") && Logged("the engine main thread is 0: the jobs do not run") && !Logged("frame seat: first run"),
			"S10 with main thread id 0: the original ran once with the queue, its value returned, the !!!! line, no jobs");
		*mainId = GetCurrentThreadId();
		g_queueResult = false;
		ok = !CallFrameSeat(image, queue + 1) && g_queueRuns == 2 && g_queueSeen == queue + 1;
		char firstRun[160];
		std::snprintf(firstRun, sizeof(firstRun), "frame seat: first run on thread %lu (engine main thread), engine frame 5", GetCurrentThreadId());
		Check(ok && Logged(firstRun), "S10 on the main thread, frame 5: the original ran, its value (false) returned, the first-run line");
		// Three more frames, the same frame once more in between: the jobs run on the fake world.
		g_queueResult = true;
		for (const std::uint32_t f : { 5u, 6u, 7u, 7u, 8u }) {
			*frame = f;
			ok &= CallFrameSeat(image, queue);
		}
		const std::string text = ReadLog();
		Check(ok && g_queueRuns == 7 && Count(text, "frame seat: first run") == 1 && Count(text, "!!!! frame seat: called on thread") == 1,
			"S10: frames 5, 6, 7, 7, 8: the original runs every call, each line only once");
		// Fix round "pending state cleared on load": PreLoadGame on the main thread empties the lists in the handler;
		// on another thread the next frame seat does it, once.
		Check(Count(text, "load: cleared") == 0, "no load line before a PreLoadGame message");
		Send(SFSEMessagingInterface::kMessage_PreLoadGame);
		Check(Count(ReadLog(), "load: cleared 0 clothes jobs, 0 notes; kept 0 repair requests") == 1 && !Logged("(at the frame seat"),
			"PreLoadGame on the main thread: cleared in the handler, one line");
		*mainId = GetCurrentThreadId() + 1;  // the message now comes on "another" thread
		Send(SFSEMessagingInterface::kMessage_PreLoadGame);
		Check(Count(ReadLog(), "load: cleared") == 1, "PreLoadGame on another thread: nothing cleared in the handler");
		*mainId = GetCurrentThreadId();
		*frame = 9;
		ok = CallFrameSeat(image, queue);
		*frame = 10;
		ok &= CallFrameSeat(image, queue);
		char deferred[200];
		std::snprintf(deferred, sizeof(deferred),
			"load: cleared 0 clothes jobs, 0 notes; kept 0 repair requests (at the frame seat: PreLoadGame came on thread %lu, main thread %lu, another thread)",
			GetCurrentThreadId(), GetCurrentThreadId() + 1);
		Check(ok && Logged(deferred) && Count(ReadLog(), "load: cleared") == 2, "PreLoadGame on another thread: cleared at the next frame seat, once");
		// Fix round "run 6: load detection": the seat's own watch of the save/load manager (SFSE 0.2.21 sends no
		// PreLoadGame). Until now [0x5E6D6E8] was 0: the watch did nothing.
		{
			alignas(16) static std::uint8_t manager[0x980]{};
			Put(image, kSaveLoadManager, static_cast<void*>(manager));
			*frame = 11;
			ok = CallFrameSeat(image, queue);  // first seat with a manager: nothing requested
			Put(manager, 0x50, 0x4000u);       // the console `load`
			*frame = 12;
			ok &= CallFrameSeat(image, queue);
			*frame = 13;
			ok &= CallFrameSeat(image, queue);  // still waiting: no second line
			// Fix round "runs 12-14: the load watch triggers the hang": a request arms the watch and clears nothing.
			Check(ok && Count(ReadLog(), "load: a load was requested (requests 4000): nothing cleared until it has run") == 1 &&
			          Count(ReadLog(), "load: cleared") == 2,
				"load watch: a load request in +0x50 is logged once at the frame seat and clears nothing (the load has not run)");
			Put(manager, 0x50, 0u);
			Put(manager, 0x950, std::uint64_t{ 123456789 });  // the load started (and ran) since the last seat
			*frame = 14;
			ok = CallFrameSeat(image, queue);
			Check(ok && Count(ReadLog(), "load: cleared 0 clothes jobs, 0 notes; kept 0 repair requests (after the load)") == 1 &&
			          Count(ReadLog(), "load: cleared") == 3,
				"load watch: +0x950 moved while armed: cleared once, after the load, repair requests kept");
			Put(manager, 0x950, std::uint64_t{ 123456790 });  // a save: no request seen, no stop
			*frame = 15;
			ok = CallFrameSeat(image, queue);
			Check(ok && Count(ReadLog(), "load: cleared") == 3, "load watch: +0x950 moved with no load request and no stop: a save, nothing cleared");
			Put(image, kSaveLoadManager, static_cast<void*>(nullptr));
		}
		*mainId = 0;
		*frame = 0;
		StubRunQueue(image, false);
	}

	// LootableCount on a weapon: sums the stack counts and touches nothing else.
	{
		alignas(16) std::uint8_t form[0x40]{};
		alignas(16) std::uint8_t stacks[32]{};
		alignas(16) std::uint8_t item[0x28]{};
		std::uint32_t            handle = 0x1234;
		Put(form, 0x28, 0x00ABCDEFu);
		Put(form, 0x2E, std::uint8_t{ 0x30 });
		Put(stacks, 8, 3u);
		Put(stacks, 24, 4u);
		Put(item, 0, static_cast<void*>(form));
		Put(item, 0x10, 2u);
		Put(item, 0x18, static_cast<void*>(stacks));
		const auto count = reinterpret_cast<std::uint32_t (*)(void*, std::uint32_t*)>(kBase + 0x1732350);
		Check(count(item, &handle) == 7, "LootableCount works through its patch");
	}

	// The mask function on a dead non-human actor with a cached mask, called through the other plugin's slot.
	{
		alignas(16) std::uint8_t   actor[0x600]{};
		alignas(16) std::uint8_t   process[0x20]{};
		static std::uint8_t        second[0x600]{};
		std::vector<std::uint64_t> vtable(0x200);
		vtable[0x868 / 8] = kBase + 0x18E4540;  // the game's own IsDead
		Put(second, 0x570, 0x15u);
		Put(process, 8, static_cast<void*>(second));
		Put(actor, 0, vtable.data());
		Put(actor, 0x28, 0xFF001234u);
		Put(actor, 0x2E, std::uint8_t{ 0x4B });
		Put(actor, 0x68, static_cast<void*>(g_notHumanKeywords));
		Put(actor, 0xF8, 2u << 17);
		Put(actor, 0x228, static_cast<void*>(process));
		Check((*slot)(actor) == 0x15, "a dead robot gets its cached mask back, through the other plugin, our patch and the gateway");
	}
	Check(!PageWritten(kMaskSlot) && *slot == taken, "the mask slot was not written later either");
	DeleteFileW(pluginsTxt.c_str());

	std::printf("LoadTest: %d failure(s)\n", g_failures);
	std::fflush(stdout);
	TerminateProcess(GetCurrentProcess(), g_failures != 0);
}
