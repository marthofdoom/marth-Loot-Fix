#include "AddressLibrary.h"
#include "Log.h"
#include "Patch.h"
#include "Probes.h"
#include "Report.h"
#include "ProbeSeats.h"
#include "Version.h"

#include <Windows.h>

#include "PluginAPI.h"

#include <cstdio>
#include <cstring>
#include <string>

// Stage 1: a probe. It observes and logs; it never changes what the game does.
namespace
{
	using namespace swl;

	struct PlannedWrite
	{
		std::uint8_t* at;
		std::uint8_t  original[patch::kPatchSize];
		std::uint8_t  replacement[patch::kPatchSize];
	};

	bool Refuse(const char* reason)
	{
		log::Line("****************************************************************");
		log::Line("*** marth Loot Fix PROBE IS OFF: %s", reason);
		log::Line("*** Nothing was patched. The game runs as if this plugin were not installed.");
		log::Line("****************************************************************");
		log::Close();  // SFSE may unload a plugin that returns false
		return false;
	}

	ImageView GameImage()
	{
		const auto* base = reinterpret_cast<const std::uint8_t*>(GetModuleHandleW(nullptr));
		const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(base);
		const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS64*>(base + dos->e_lfanew);
		return { base, nt->OptionalHeader.SizeOfImage };
	}

	// Reads <game folder>\Data\SFSE\Plugins\versionlib-1-16-244-0.bin into fresh pages.
	std::uint8_t* ReadAddressLibrary(std::size_t& size)
	{
		wchar_t     exe[MAX_PATH * 4];
		const DWORD length = GetModuleFileNameW(nullptr, exe, static_cast<DWORD>(std::size(exe)));
		if (length == 0 || length == std::size(exe)) {
			return nullptr;
		}
		std::wstring path(exe, length);
		path.resize(path.find_last_of(L"\\/") + 1);
		path += L"Data\\SFSE\\Plugins\\";
		path += kAddressLibraryFile;
		log::Line("address library: %ls", path.c_str());

		const HANDLE file = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
		if (file == INVALID_HANDLE_VALUE) {
			return nullptr;
		}
		std::uint8_t* data = nullptr;
		LARGE_INTEGER bytes{};
		if (GetFileSizeEx(file, &bytes) && bytes.QuadPart > 0 && bytes.QuadPart < 64 * 1024 * 1024) {
			size = static_cast<std::size_t>(bytes.QuadPart);
			data = static_cast<std::uint8_t*>(VirtualAlloc(nullptr, size, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE));
			DWORD done = 0;
			if (data && (!ReadFile(file, data, static_cast<DWORD>(size), &done, nullptr) || done != size)) {
				VirtualFree(data, 0, MEM_RELEASE);
				data = nullptr;
			}
		}
		CloseHandle(file);
		return data;
	}

	// Checks every seat and prints one line for each, even after the first failure.
	bool VerifyAll(const AddressLibrary& library, const ImageView& image)
	{
		std::uint32_t bad = 0;
		for (const Seat& seat : kSeats) {
			char line[320];
			bad += VerifySeat(seat, library, image, line, sizeof(line)) ? 0 : 1;
			log::Line("seat %s [%s]", line, seat.probe);
		}
		log::Line("seats: %u checked, %u refused", static_cast<std::uint32_t>(kSeatCount), bad);
		return bad == 0;
	}

	// Per stub seat: a near jump to the asm stub, and for Entry seats a gateway with the displaced bytes.
	constexpr std::size_t kNearJump = 16;
	constexpr std::size_t kNearGateway = 32;
	constexpr std::size_t kNearSize = kNearJump + kNearGateway;
	static_assert(patch::kAbsoluteJumpSize <= kNearJump && patch::kGatewaySize <= kNearGateway);

	const char* Plan(const ImageView& image, std::uint8_t* near_, PlannedWrite (&writes)[kHookSeatCount])
	{
		const auto address = [&](std::uint32_t rva) { return reinterpret_cast<std::uint64_t>(image.base) + rva; };

		for (std::uint32_t i = 0; i < kHookSeatCount; ++i) {
			const Seat&   seat = kSeats[i];
			PlannedWrite& write = writes[i];
			write.at = const_cast<std::uint8_t*>(image.base) + seat.rva + seat.offset;
			std::memcpy(write.original, write.at, sizeof(write.original));

			std::uint8_t* jump = near_ + i * kNearSize;
			std::uint64_t observer = 0;
			if (i == kSeat_ItemOwner) {
				g_swlOriginalItemOwner = reinterpret_cast<void* (*)(void*)>(address(seat.targetRva));
				observer = reinterpret_cast<std::uint64_t>(&SwlItemOwner);
			} else {
				observer = g_swlStubs[i];
				if (seat.kind == Kind::Entry) {
					std::uint8_t* gateway = jump + kNearJump;
					std::uint8_t  displaced[patch::kPatchSize];
					std::memcpy(displaced, seat.bytes, sizeof(displaced));
					patch::WriteGateway(gateway, displaced, address(seat.rva + seat.offset) + patch::kPatchSize);
					g_swlNext[i] = reinterpret_cast<std::uint64_t>(gateway);
				} else {
					g_swlNext[i] = address(seat.targetRva);
				}
			}
			patch::WriteAbsoluteJump(jump, observer);

			std::uint8_t code[patch::kPatchSize];
			if (!patch::BuildRelative(code, seat.kind == Kind::Entry ? 0xE9 : 0xE8, reinterpret_cast<std::uint64_t>(write.at),
					reinterpret_cast<std::uint64_t>(jump))) {
				return "SFSE's branch pool is too far from the game code";
			}
			std::memcpy(write.replacement, code, sizeof(code));
		}
		return nullptr;
	}

	// All or nothing. `stuck` is set when a failed install could not be fully undone.
	bool Install(const PlannedWrite (&writes)[kHookSeatCount], bool& stuck)
	{
		for (std::uint32_t i = 0; i < kHookSeatCount; ++i) {
			if (patch::ReplaceBytes(writes[i].at, writes[i].original, writes[i].replacement, patch::kPatchSize, reinterpret_cast<std::uintptr_t>(GetModuleHandleW(nullptr)))) {
				continue;
			}
			log::Line("could not write seat %s, undoing the earlier ones", kSeats[i].name);
			for (std::uint32_t j = i; j-- > 0;) {
				if (!patch::ReplaceBytes(writes[j].at, writes[j].replacement, writes[j].original, patch::kPatchSize, reinterpret_cast<std::uintptr_t>(GetModuleHandleW(nullptr)))) {
					log::Line("!!!! could not undo seat %s", kSeats[j].name);
					stuck = true;
				}
			}
			return false;
		}
		return true;
	}

	struct FrameTask final : SFSETaskInterface::ITaskDelegate
	{
		void Run() override { probes::OnFrame(); }
		void Destroy() override {}
	};

	FrameTask                g_frameTask;
	const SFSETaskInterface* g_tasks = nullptr;

	void OnMessage(SFSEMessagingInterface::Message* message)
	{
		switch (message->type) {
		case SFSEMessagingInterface::kMessage_PostPostDataLoad:
			probes::PushMarker(Marker::DataLoaded);
			if (g_tasks) {
				g_tasks->AddTaskPermanent(&g_frameTask);
				g_tasks = nullptr;  // once only
			}
			break;
		case SFSEMessagingInterface::kMessage_PreSaveGame:
			probes::PushMarker(Marker::SaveStarting);
			break;
		case SFSEMessagingInterface::kMessage_PreLoadGame:
			probes::PushMarker(Marker::LoadStarting);
			break;
		case SFSEMessagingInterface::kMessage_PostLoadGame:
			probes::PushMarker(Marker::LoadFinished);
			probes::OnLoadFinished();
			break;
		default:
			break;
		}
	}
}

extern "C" __declspec(dllexport) SFSEPluginVersionData SFSEPlugin_Version = {
	SFSEPluginVersionData::kVersion,
	0x00010000u,
	"marth Loot Fix (probe)",
	LOOTFIX_PLUGIN_AUTHOR,
	0,  // not address independent: exactly the version listed below, although we do use the address library
	0,  // not structure independent
	{ swl::kGameVersionPacked, 0 },
	0,
	0,
	0,
};

// Returning false tells SFSE the plugin did not load. That is only done while nothing of ours is reachable
// from the game: no patch written, no listener, no thread.
extern "C" __declspec(dllexport) bool SFSEPlugin_Load(const SFSEInterface* sfse)
{
	if (!log::Open(L"marthLootFixProbe")) {
		OutputDebugStringA("marth Loot Fix probe: cannot open its log file, not loading\n");
		return false;  // a probe without a log is useless
	}

	const std::uint32_t game = sfse->runtimeVersion;
	log::Line("%s %s, SFSE %08X", "marth Loot Fix (probe)", "0.1.0-probe", sfse->sfseVersion);
	log::Line("game version %u.%u.%u.%u (%08X), built for %u.%u.%u.%u", game >> 24, (game >> 16) & 0xFF, (game >> 4) & 0xFFF, game & 0xF, game,
		kGameVersion[0], kGameVersion[1], kGameVersion[2], kGameVersion[3]);
	if (game != kGameVersionPacked) {
		return Refuse("wrong game version");
	}

	std::size_t   librarySize = 0;
	std::uint8_t* libraryData = ReadAddressLibrary(librarySize);
	if (!libraryData) {
		return Refuse("the address library file is missing or unreadable");
	}
	AddressLibrary library;
	if (const char* error = library.Load(libraryData, librarySize, kGameVersion)) {
		log::Line("address library: %s", error);
		VirtualFree(libraryData, 0, MEM_RELEASE);
		return Refuse("the address library file is not usable");
	}
	log::Line("address library: format 5, %u ids", library.Count());

	const ImageView image = GameImage();
	const bool      verified = VerifyAll(library, image);
	VirtualFree(libraryData, 0, MEM_RELEASE);
	if (!verified) {
		return Refuse("a seat check failed, see the REFUSED lines above");
	}

	const PluginHandle handle = sfse->GetPluginHandle();
	const auto*        trampoline = static_cast<const SFSETrampolineInterface*>(sfse->QueryInterface(kInterface_Trampoline));
	if (!trampoline) {
		return Refuse("SFSE gave no trampoline interface");
	}
	constexpr std::size_t kPoolBytes = kNearSize * kHookSeatCount + 15;
	void*                 pool = trampoline->AllocateFromBranchPool(handle, kPoolBytes);
	if (!pool || !patch::IsWritableCode(pool, kPoolBytes)) {
		return Refuse("SFSE's branch pool is full or not writable");
	}
	auto* near_ = reinterpret_cast<std::uint8_t*>((reinterpret_cast<std::uintptr_t>(pool) + 15) & ~std::uintptr_t{ 15 });

	probes::Init(image);
	static PlannedWrite writes[kHookSeatCount];
	if (const char* error = Plan(image, near_, writes)) {
		return Refuse(error);
	}

	// From here on the DLL must never be unloaded.
	HMODULE self = nullptr;
	if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_PIN, reinterpret_cast<LPCWSTR>(&SFSEPlugin_Load), &self)) {
		return Refuse("the plugin could not pin itself in memory");
	}
	bool stuck = false;
	if (!Install(writes, stuck)) {
		if (stuck) {
			log::Line("!!!! SOME PATCHES ARE STILL IN PLACE. They only pass calls through, but restart the game.");
			return true;
		}
		return Refuse("writing the patches failed; all of them were undone");
	}
	for (std::uint32_t i = 0; i < kHookSeatCount; ++i) {
		log::Line("installed %s at 0x%X (pass-through)", kSeats[i].name, kSeats[i].rva + kSeats[i].offset);
	}

	g_tasks = static_cast<const SFSETaskInterface*>(sfse->QueryInterface(kInterface_Task));
	const auto* messaging = static_cast<const SFSEMessagingInterface*>(sfse->QueryInterface(kInterface_Messaging));
	if (!g_tasks || !messaging || !messaging->RegisterListener(handle, "SFSE", OnMessage)) {
		log::Line("!!!! no SFSE messages or tasks: the P6 corpse check after a load and the mask slot line will be missing");
	}

	log::Line("PROBE READY: all %u seats installed", static_cast<std::uint32_t>(kHookSeatCount));
	if (!report::Start(GetCurrentThreadId())) {
		log::Line("!!!! the log thread did not start: nothing more will be written");
	}
	return true;
}
