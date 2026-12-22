#include "Eligible.h"

#include "Game.h"

namespace swl
{
	GameRefs g_refs;

	bool IsOtherActor(void* ref)
	{
		using namespace game;
		if (!ref || FormType(ref) != kType_Actor) {
			return false;
		}
		return !(g_refs.player && ref == *g_refs.player) && !(g_refs.player2 && ref == *g_refs.player2);
	}

	bool Eligible(void* actor)
	{
		using namespace game;
		if (!IsOtherActor(actor)) {
			return false;
		}
		if (!IsDeadState(LifeState(At<std::uint32_t>(actor, kActor_State)))) {
			return false;
		}
		return g_refs.humanKeyword && HasKeyword(actor, kActor_Keywords, g_refs.humanKeyword);
	}
}
