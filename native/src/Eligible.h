#pragma once
#include <cstdint>

namespace swl
{
	// Game objects resolved once after data load, before any seat is installed; read-only afterwards.
	struct GameRefs
	{
		void* const* player = nullptr;   // address of the PlayerCharacter* global
		void* const* player2 = nullptr;  // address of the second player pointer
		void*        humanKeyword = nullptr;  // KYWD ActorTypeHuman (0x0025E194)
		void*        suit = nullptr;          // the five worn-visibility keywords (default-object slots)
		void*        helmet = nullptr;
		void*        pack = nullptr;
		void*        body = nullptr;
		void*        head = nullptr;
	};

	extern GameRefs g_refs;

	// Docs/PLAN-V1.md 3.1: a dead human that is not the player. Pure reads plus the engine's own keyword test:
	// no lock of ours, no allocation, no logging, so it is safe on any thread under any engine lock.
	bool Eligible(void* actor);

	// The cheap part of Eligible: an actor reference, not the player. Used to log life states of the living.
	bool IsOtherActor(void* ref);
}
