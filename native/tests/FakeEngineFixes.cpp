// Stand-in for Starfield Engine Fixes (own code, only the behaviour matters): replaces the mask vtable slot,
// but only while it holds the vanilla pointer, and calls that function from its own.
#include <Windows.h>

#include <cstdint>

using Mask = std::uint32_t (*)(void*);
static Mask g_original = nullptr;

static std::uint32_t Replacement(void* actor)
{
	return g_original(actor);
}

extern "C" __declspec(dllexport) bool TakeSlot(Mask* slot, Mask vanilla)
{
	if (*slot != vanilla) {
		return false;
	}
	g_original = *slot;
	*slot = Replacement;
	return true;
}
