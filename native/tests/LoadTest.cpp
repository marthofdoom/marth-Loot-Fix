// Loads the finished DLL the way SFSE does, but inside this test program instead of the game.
// The game's file is copied to its preferred address as plain data, so every seat is verified and patched
// for real, and two small, self-contained game functions are then called through their patches.
// The game itself is never started.
#include <Windows.h>
#include <ShlObj.h>

#include "PluginAPI.h"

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
	int                     g_failures = 0;

	void Check(bool ok, const char* what)
	{
		std::printf("%s %s\n", ok ? "ok  " : "FAIL", what);
		g_failures += !ok;
	}

	// --- stand-in for SFSE ---
	std::uint8_t*                          g_pool = nullptr;
	SFSEMessagingInterface::EventCallback  g_listener = nullptr;
	SFSETaskInterface::ITaskDelegate*      g_frame = nullptr;
	int                                    g_pools = 0;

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
		case kInterface_Task: return &g_task;
		default: return nullptr;
		}
	}
	PluginHandle Handle() { return 7; }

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
			std::memcpy(image + section[i].VirtualAddress, file.data() + section[i].PointerToRawData, min(section[i].SizeOfRawData, section[i].Misc.VirtualSize));
		}
		g_pool = static_cast<std::uint8_t*>(VirtualAlloc(image + nt->OptionalHeader.SizeOfImage + 0x100000, 0x2000, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE));
		return { image, image + nt->OptionalHeader.SizeOfImage };
	}

	// Makes GetModuleHandle(nullptr) and GetModuleFileName(nullptr) treat the copied image as the main program.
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

	std::string ReadLog()
	{
		PWSTR documents = nullptr;
		if (FAILED(SHGetKnownFolderPath(FOLDERID_Documents, 0, nullptr, &documents))) {
			return {};
		}
		std::wstring path = documents;
		CoTaskMemFree(documents);
		path += L"\\My Games\\Starfield\\SFSE\\Logs\\StarfieldWornLoot.log";
		const HANDLE file = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr);
		std::string  text(1 << 20, 0);
		DWORD        done = 0;
		if (file != INVALID_HANDLE_VALUE) {
			ReadFile(file, text.data(), static_cast<DWORD>(text.size()), &done, nullptr);
			CloseHandle(file);
		}
		text.resize(done);
		return text;
	}

	bool Logged(const char* text) { return ReadLog().find(text) != std::string::npos; }

	template <class T>
	void Put(std::uint8_t* object, std::size_t offset, T value)
	{
		std::memcpy(object + offset, &value, sizeof(value));
	}
}

int wmain(int argc, wchar_t** argv)
{
	std::setvbuf(stdout, nullptr, _IONBF, 0);
	if (argc != 3) {
		std::puts("usage: LoadTest <StarfieldWornLoot.dll> <Starfield.exe>");
		return 2;
	}
	const HMODULE dll = LoadLibraryW(argv[1]);
	if (!dll) {
		std::printf("FAIL LoadLibrary: %lu\n", GetLastError());
		return 1;
	}
	const auto  load = reinterpret_cast<bool (*)(const SFSEInterface*)>(GetProcAddress(dll, "SFSEPlugin_Load"));
	const auto* version = reinterpret_cast<const SFSEPluginVersionData*>(GetProcAddress(dll, "SFSEPlugin_Version"));
	Check(load && version && version->dataVersion == 1 && version->compatibleVersions[0] == 0x01100F40 && version->compatibleVersions[1] == 0 &&
			  version->addressIndependence == 0 && version->structureIndependence == 0,
		"version data: 1.16.244 only");

	SFSEInterface sfse{ 0x00020150, 0x01100F20, 1, Query, Handle, nullptr };
	Check(!load(&sfse) && g_pools == 0 && Logged("PROBE IS OFF: wrong game version"), "game 1.16.242 is refused, with the reason in the log");
	sfse.runtimeVersion = 0x01100F40;
	Check(!load(&sfse) && g_pools == 0 && Logged("outside the game image") && Logged("PROBE IS OFF"), "a program that is not Starfield is refused");

	auto pristine = MapGame(argv[2]);
	Check(!pristine.empty() && g_pool, "game file copied to its preferred address");
	if (pristine.empty() || !g_pool) {
		return 1;
	}
	PretendToBeGame();
	auto* image = reinterpret_cast<std::uint8_t*>(kBase);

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

	image[0x18DA76D + 1] ^= 1;
	Check(!load(&sfse) && g_pools == 0 && Logged("seats: 32 checked, 1 refused") && Logged("PROBE IS OFF"), "one changed byte in one seat refuses everything");
	image[0x18DA76D + 1] ^= 1;
	Check(std::memcmp(image, pristine.data(), pristine.size()) == 0, "after three refusals not one byte of the image has changed");

	Check(load(&sfse) && Logged("seats: 32 checked, 0 refused") && Logged("PROBE READY"), "the correct game is accepted");
	std::size_t changed = 0;
	std::size_t runs = 0;
	for (std::size_t i = 0; i < pristine.size(); ++i) {
		if (image[i] != pristine[i]) {
			++changed;
			runs += i < 8 || std::memcmp(image + i - 8, pristine.data() + i - 8, 8) == 0;
		}
	}
	std::printf("     %zu bytes changed in %zu places\n", changed, runs);
	Check(runs == 18 && changed <= 18 * 5, "exactly the 18 seats changed");
	Check(PageWritten(0x1732350) && PageWritten(kMaskFunction), "write watch sees our patches");
	Check(!PageWritten(kMaskSlot) && *slot == taken, "the mask slot 0x4CB9BE8 was never written, not even temporarily");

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

	// The mask function on a dead actor with a cached mask, called through the other plugin's slot.
	{
		alignas(16) std::uint8_t actor[0x600]{};
		alignas(16) std::uint8_t process[0x20]{};
		static std::uint8_t      second[0x600]{};
		std::vector<std::uint64_t> vtable(0x200);
		vtable[0x868 / 8] = kBase + 0x18E4540;  // the game's own IsDead
		Put(second, 0x570, 0x15u);
		Put(process, 8, static_cast<void*>(second));
		Put(actor, 0, vtable.data());
		Put(actor, 0x28, 0xFF001234u);
		Put(actor, 0x2E, std::uint8_t{ 0x4B });
		Put(actor, 0xF8, 2u << 17);
		Put(actor, 0x228, static_cast<void*>(process));
		Check((*slot)(actor) == 0x15, "a dead actor gets its cached mask back, through the other plugin and our patch");
	}

	Check(g_listener != nullptr, "listens to SFSE messages");
	SFSEMessagingInterface::Message message{ "SFSE", SFSEMessagingInterface::kMessage_PostPostDataLoad, 0, nullptr };
	g_listener(&message);
	Check(g_frame != nullptr, "frame task registered after data load");
	g_frame->Run();
	message.type = SFSEMessagingInterface::kMessage_PostLoadGame;
	g_listener(&message);
	g_frame->Run();
	Sleep(700);
	Check(Logged("actor=FF001234") && Logged("cachedMask=0x15") && Logged("load finished"), "the calls above are in the log");
	Check(Logged("mask slot 0x4CB9BE8 holds") && Logged("= FakeEngineFixes.dll+0x"), "the log names the owner of the mask slot");
	Check(!Logged("OBSERVER FAULT"), "no observer fault");

	// The corpse re-read after a load, first with a readable form, then with one that is gone.
	{
		alignas(16) static std::uint8_t body[0x600]{};
		Put(body, 0x28, 0xFF005678u);
		Put(body, 0x2E, std::uint8_t{ 0x4B });
		Put(body, 0xF8, 2u << 17);

		// The seat inside DeathDropWornArmor makes the plugin remember this body. Its original callee, and the
		// form lookup, are replaced in this copy because the game has no data here.
		image[0x18DA1C0] = 0xC3;
		std::int32_t distance;
		std::memcpy(&distance, image + 0x18DA6D4 + 1, sizeof(distance));
		reinterpret_cast<void (*)(void*, void*)>(kBase + 0x18DA6D4 + 5 + distance)(nullptr, body);

		void* const gone = VirtualAlloc(nullptr, 0x1000, MEM_COMMIT | MEM_RESERVE, PAGE_NOACCESS);
		const auto  loadWith = [&](void* form) {
			image[0x5DE3B0] = 0x48;  // mov rax, form; ret
			image[0x5DE3B1] = 0xB8;
			Put(image, 0x5DE3B2, form);
			image[0x5DE3BA] = 0xC3;
			FlushInstructionCache(GetCurrentProcess(), image, pristine.size());
			g_listener(&message);
			g_frame->Run();
			Sleep(700);
		};
		loadWith(body);
		Check(Logged("corpse re-read after load: actor=FF005678 base=00000000 life=2") && !Logged("OBSERVER FAULT"), "a known body is read again after a load");
		loadWith(gone);
		Check(Logged("UNREADABLE"), "a body that is gone does not crash the re-read");
		Check(Logged("!!!! OBSERVER FAULT corpse re-read after load: 1 bad reads"), "the fault is in the log at the next flush, not after a minute");
	}
	Check(!PageWritten(kMaskSlot) && *slot == taken, "the mask slot was not written later either");

	std::printf("LoadTest: %d failure(s)\n", g_failures);
	std::fflush(stdout);
	TerminateProcess(GetCurrentProcess(), g_failures != 0);
}
