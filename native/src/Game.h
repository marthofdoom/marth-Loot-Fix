#pragma once
#include <cstddef>
#include <cstdint>

// Minimal declarations: only what the probes read. Every offset was read in Starfield.exe 1.16.244.0
// (Docs/PLAN-HOOKS.md section 6, re-checked for this build). Everything here is read-only.
namespace swl::game
{
	template <class T>
	inline T At(const void* base, std::size_t offset)
	{
		return *reinterpret_cast<const T*>(static_cast<const std::uint8_t*>(base) + offset);
	}

	// TESForm
	inline constexpr std::size_t kForm_RefId = 0x28;    // u32
	inline constexpr std::size_t kForm_Type = 0x2E;     // u8
	inline constexpr std::uint8_t kType_Armor = 0x22;
	inline constexpr std::uint8_t kType_Actor = 0x4B;

	// TESObjectREFR
	inline constexpr std::size_t kRefr_Base = 0x98;     // TESForm*
	inline constexpr std::size_t kRefr_InvLock = 0xAC;  // u32, reader/writer counts of the inventory lock at +0xA8

	// Actor
	inline constexpr std::size_t kActor_State = 0xF8;      // u32, life state in bits 17..20
	inline constexpr std::size_t kActor_Process = 0x228;   // AI process*
	inline constexpr std::size_t kActor_Flags378 = 0x378;  // u32, bit 18 turns a requested death into life state 7

	// AI process, and the object behind its second pointer
	inline constexpr std::size_t kProcess_Second = 0x08;
	inline constexpr std::size_t kSecond_WornMask = 0x570;  // u32, cached worn-visibility mask

	// Inventory list and item
	inline constexpr std::size_t kList_Count = 0x28;  // u32
	inline constexpr std::size_t kList_Items = 0x30;  // item*
	inline constexpr std::size_t kItem_Size = 0x28;
	inline constexpr std::size_t kItem_Object = 0x00;  // TESForm*
	inline constexpr std::size_t kItem_Flags = 0x20;   // u32, low 3 bits = equipped

	// ContainerMenu
	inline constexpr std::size_t kMenu_Container = 0xD58;  // u32 ref handle
	inline constexpr std::size_t kMenu_D7C = 0xD7C;        // i32
	inline constexpr std::size_t kMenu_Mode = 0xD80;       // u8
	inline constexpr std::size_t kMenu_D81 = 0xD81;        // u8

	inline constexpr std::uint32_t LifeState(std::uint32_t stateBits) { return (stateBits >> 17) & 0xF; }

	// Same test as Actor::IsDead(true) (id 100522): states 1, 2 and 5.
	inline constexpr bool IsDeadState(std::uint32_t life) { return life == 1 || life == 2 || life == 5; }
}
