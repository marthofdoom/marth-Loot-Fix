#pragma once
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstring>

// Minimal declarations of the game objects this plugin touches. Every offset was read in Starfield.exe 1.16.244.0
// (Docs/PLAN-V1.md section 4). No engine headers are used.
namespace swl::game
{
	template <class T>
	inline T At(const void* base, std::size_t offset)
	{
		T value;
		std::memcpy(&value, static_cast<const std::uint8_t*>(base) + offset, sizeof(T));
		return value;
	}

	template <class T>
	inline void Put(void* base, std::size_t offset, T value)
	{
		std::memcpy(static_cast<std::uint8_t*>(base) + offset, &value, sizeof(T));
	}

	inline void* Ptr(const void* base, std::size_t offset) { return At<void*>(base, offset); }

	// TESForm
	inline constexpr std::size_t  kForm_Id = 0x28;    // u32
	inline constexpr std::size_t  kForm_Type = 0x2E;  // u8
	inline constexpr std::uint8_t kType_Keyword = 0x04;
	inline constexpr std::uint8_t kType_Race = 0x11;
	inline constexpr std::uint8_t kType_Armor = 0x22;
	inline constexpr std::uint8_t kType_Actor = 0x4B;
	inline constexpr std::uint8_t kType_Perk = 0x6A;

	inline constexpr std::size_t kForm_VfPlayable = 0x130;  // bool (form, instance): vfunc used by the UI and the 10% roll

	// Keyword interfaces (IKeywordFormBase). vfunc +8: bool HasKeyword(interface, keyword, context**)
	inline constexpr std::size_t kActor_Keywords = 0x68;
	inline constexpr std::size_t kArmor_Keywords = 0x230;
	inline constexpr std::size_t kRace_Keywords = 0xA0;
	inline constexpr std::size_t kKeywords_VfHas = 0x08;

	// TESObjectREFR / Actor
	inline constexpr std::size_t kRefr_RefCount = 0x08;   // u64, the engine adds 0x80000200001 around a 3D update
	inline constexpr std::size_t kRefr_Inventory = 0xA0;  // inventory list*
	inline constexpr std::size_t kRefr_InvLock = 0xA8;    // its lock (owner thread u32, then counts u32)
	inline constexpr std::size_t kRefr_ParentCell = 0xB0; // TESObjectCELL*, null outside the world (0x208B990)
	inline constexpr std::size_t kActor_State = 0xF8;     // u32, life state in bits 17..20
	inline constexpr std::size_t kActor_Process = 0x228;  // AI process*
	inline constexpr std::uint64_t kRefAdd3DUpdate = 0x80000200001ull;

	// AI process, and the object behind its second pointer
	inline constexpr std::size_t kProcess_Second = 0x08;
	inline constexpr std::size_t kSecond_WornMask = 0x570;  // u32, cached worn-visibility mask

	// Inventory list and entry
	inline constexpr std::size_t kList_Count = 0x28;  // u32
	inline constexpr std::size_t kList_Items = 0x30;  // entry*
	inline constexpr std::size_t kList_OwnerHandle = 0x38;  // u32, the owning reference's handle (0xB8F570, as 0x63CF10's owner)
	inline constexpr std::size_t kEntry_Size = 0x28;
	inline constexpr std::size_t kEntry_Object = 0x00;      // TESForm*
	inline constexpr std::size_t kEntry_Instance = 0x08;    // ref-counted instance data*, may be null
	inline constexpr std::size_t kEntry_StackCount = 0x10;  // u32
	inline constexpr std::size_t kEntry_Stacks = 0x18;      // 16-byte stacks, count u32 at +8
	inline constexpr std::size_t kEntry_Flags = 0x20;       // u32, low 3 bits = equipped
	inline constexpr std::size_t kStack_Size = 0x10;
	inline constexpr std::size_t kStack_Count = 0x08;

	// Actor::RemoveItem request
	inline constexpr std::size_t kRemove_Object = 0x00;
	inline constexpr std::size_t kRemove_Instance = 0x08;
	inline constexpr std::size_t kRemove_Handle = 0x18;  // u32 stack handle, kNoHandle = none
	inline constexpr std::size_t kRemove_Count = 0x1C;   // u32
	inline constexpr std::size_t kRemove_Destination = 0x28;  // ref the items go to (the player in quick loot)
	inline constexpr std::uint32_t kNoHandle = 0xFFFFFFFF;

	// TESFile (plugin file)
	inline constexpr std::size_t  kFile_CompileIndex = 0x218;  // u8, 0xFF = not loaded (Game.IsPluginInstalled)

	// Worn-visibility mask bits
	inline constexpr std::uint32_t kMask_Suit = 0x01;
	inline constexpr std::uint32_t kMask_Helmet = 0x02;
	inline constexpr std::uint32_t kMask_Pack = 0x04;
	inline constexpr std::uint32_t kMask_Body = 0x08;  // body apparel, or the naked skin
	inline constexpr std::uint32_t kMask_Head = 0x10;  // head apparel

	inline constexpr std::uint32_t LifeState(std::uint32_t stateBits) { return (stateBits >> 17) & 0xF; }

	// Same test as Actor::IsDead(true) (id 100522): states 1, 2 and 5.
	inline constexpr bool IsDeadState(std::uint32_t life) { return life == 1 || life == 2 || life == 5; }

	inline std::uint8_t FormType(const void* form) { return At<std::uint8_t>(form, kForm_Type); }
	inline std::uint32_t FormId(const void* form) { return At<std::uint32_t>(form, kForm_Id); }

	// The cached mask's address, or null when the actor has no process.
	inline std::uint32_t* MaskCache(void* actor)
	{
		void* const process = Ptr(actor, kActor_Process);
		void* const second = process ? Ptr(process, kProcess_Second) : nullptr;
		return second ? reinterpret_cast<std::uint32_t*>(static_cast<std::uint8_t*>(second) + kSecond_WornMask) : nullptr;
	}

	inline std::uint32_t ReadMask(const std::uint32_t* cache)
	{
		return reinterpret_cast<const std::atomic<std::uint32_t>*>(cache)->load(std::memory_order_relaxed);
	}

	// Intrusive ref counts (keyword contexts, instance data): u32 at +8, vfunc 0 (this, 1) destroys.
	inline void AddRef(void* p)
	{
		if (p) {
			reinterpret_cast<std::atomic<std::uint32_t>*>(static_cast<std::uint8_t*>(p) + 8)->fetch_add(1);
		}
	}

	inline void Release(void* p)
	{
		if (p && reinterpret_cast<std::atomic<std::uint32_t>*>(static_cast<std::uint8_t*>(p) + 8)->fetch_sub(1) == 1) {
			using Destroy = void (*)(void*, std::uint32_t);
			(*reinterpret_cast<Destroy*>(*static_cast<void**>(p)))(p, 1);
		}
	}

	// The engine's keyword test through an IKeywordFormBase at `owner + offset` (pattern at 0x173242B and 0x18E5826).
	inline bool HasKeyword(void* owner, std::size_t offset, void* keyword)
	{
		void* const iface = static_cast<std::uint8_t*>(owner) + offset;
		using Has = bool (*)(void*, void*, void**);
		const Has has = At<Has>(*static_cast<void**>(iface), kKeywords_VfHas);
		void*     context = nullptr;
		const bool result = has(iface, keyword, &context);
		Release(context);
		return result;
	}

	inline bool IsPlayable(void* form)
	{
		using Playable = bool (*)(void*, void*);
		return At<Playable>(*static_cast<void**>(form), kForm_VfPlayable)(form, nullptr);
	}

	// Sum of an entry's stack counts (as LootableCount does).
	inline std::uint32_t StackTotal(const void* entry)
	{
		const std::uint32_t  stacks = At<std::uint32_t>(entry, kEntry_StackCount);
		const std::uint8_t*  p = static_cast<const std::uint8_t*>(Ptr(entry, kEntry_Stacks));
		std::uint32_t        total = 0;
		for (std::uint32_t i = 0; p && i < stacks; ++i) {
			total += At<std::uint32_t>(p + i * kStack_Size, kStack_Count);
		}
		return total;
	}

	inline bool IsWorn(const void* entry) { return (At<std::uint32_t>(entry, kEntry_Flags) & 7) != 0; }
}
