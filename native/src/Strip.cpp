#include "Strip.h"

#include "Eligible.h"
#include "Engine.h"
#include "Game.h"
#include "Log.h"
#include "Loot.h"
#include "LootSearch.h"
#include "MaskRule.h"
#include "Settings.h"
#ifdef LOOTFIX_DEV_SELFTEST
#include "SelfTest.h"
#endif

#include <cstddef>
#include <iterator>

namespace swl::strip
{
	namespace
	{
		// The request TESObjectREFR::RemoveItem (0xB66680) reads, as the console's RemoveItem builds it with 0xB665D0
		// (0xC1EB18): reason 0, no destination, no drop position; plus the stack handle of the entry to remove (fix
		// round 2, review finding 3). The instance and handle references are borrowed: the request's own destructor
		// (0xA85E10) would release them, and we release ours after the call instead.
		struct RemoveRequest
		{
			void*         object = nullptr;
			void*         instance = nullptr;
			void*         extra = nullptr;  // only read when there is no stack handle (0xB667AD)
			std::uint32_t handle = game::kNoHandle;
			std::uint32_t count = 0;
			std::uint32_t reason = 0;  // 3 and 0x2D drop into the world (0xB674B5); 0 deletes
			std::uint32_t pad = 0;
			void*         destination = nullptr;  // null: no container receives it, so no theft and no transfer
			void*         dropAt = nullptr;
			void*         dropRotation = nullptr;
		};
		static_assert(offsetof(RemoveRequest, object) == game::kRemove_Object && offsetof(RemoveRequest, instance) == game::kRemove_Instance &&
		              offsetof(RemoveRequest, handle) == game::kRemove_Handle && offsetof(RemoveRequest, count) == game::kRemove_Count &&
		              offsetof(RemoveRequest, reason) == 0x20 && offsetof(RemoveRequest, destination) == game::kRemove_Destination &&
		              sizeof(RemoveRequest) == 0x40);

		struct Piece
		{
			void*         object = nullptr;
			void*         instance = nullptr;  // referenced while we hold it
			std::uint32_t bits = 0;
		};

		bool Has(void* armor, void* keyword) { return keyword && game::HasKeyword(armor, game::kArmor_Keywords, keyword); }

		// Worn ARMO entries that are a suit, helmet or pack none of whose keyword bits (the apparel ones included) is set
		// in the death mask: pieces that were not drawn (PieceHidden). Never a piece with a bit that was shown.
		std::size_t FindHidden(void* actor, std::uint32_t deathMask, Piece (&out)[8])
		{
			using namespace game;
			engine::InventoryLock lock(actor);
			void* const           list = Ptr(actor, kRefr_Inventory);
			if (!list) {
				return 0;
			}
			const std::uint32_t count = At<std::uint32_t>(list, kList_Count);
			auto* const         items = static_cast<std::uint8_t*>(Ptr(list, kList_Items));
			std::size_t         n = 0;
			for (std::uint32_t i = 0; items && i < count && n < std::size(out); ++i) {
				const std::uint8_t* entry = items + std::size_t{ i } * kEntry_Size;
				void* const         form = Ptr(entry, kEntry_Object);
				if (!form || FormType(form) != kType_Armor || !IsWorn(entry)) {
					continue;
				}
				const std::uint32_t bits = (Has(form, g_refs.suit) ? kMask_Suit : 0u) | (Has(form, g_refs.helmet) ? kMask_Helmet : 0u) |
				                           (Has(form, g_refs.pack) ? kMask_Pack : 0u);
				if (bits == 0) {
					continue;
				}
				const std::uint32_t apparel = (Has(form, g_refs.body) ? kMask_Body : 0u) | (Has(form, g_refs.head) ? kMask_Head : 0u);
				if (!PieceHidden(bits | apparel, deathMask)) {
					continue;
				}
				Piece& p = out[n++];
				p = { form, Ptr(entry, kEntry_Instance), bits };
				AddRef(p.instance);
			}
			return n;
		}

		std::uint32_t CarriedNow(void* actor, const Piece& p, bool& pairWorn)
		{
			engine::InventoryLock lock(actor);
			return CarriedOf(game::Ptr(actor, game::kRefr_Inventory), p.object, p.instance, pairWorn);
		}

		// Under the lock: the stack handle of the piece's own entry, referenced (0x63CF10, as the per-entry removal step
		// makes it under the list's lock, 0xB8F598). Nothing is unequipped first, so that entry is the one of the pair
		// still worn (FindStripEntry); it is named only when no entry of the same object is before it (Found: one copy,
		// Stacked: more than one).
		//
		// Why a handle (READ): without one, TESObjectREFR::RemoveItem matches entries by {object, instance} when the
		// request names an instance (0xB7C5E4 -> 0xB89FD0) and by object alone when it does not (0xB7C642 -> 0xB8A8C0,
		// compare at 0xB8A933), removing from the first matching entries in list order. With a handle (0xB67AEE ->
		// 0xB89690) it resolves the entry once (0xB84890) and walks the list from index 0 (0xB896C5), visiting each entry
		// the engine's own test counts equal to the resolved one (0x63F060 at 0xB8974F: object first, 0x63F096, then flag
		// 0x20, the quest-item test, playability, instance data and extras; the worn bits are not compared). So an earlier
		// equal spare would be taken first: refused (EarlierCopy). With none, the first equal entry is the worn one
		// itself; the per-entry step (0xB67100) unequips it because the count covers its whole stack (worn test 0xB6710D,
		// count 0xB6714F, Unequip 0x19A2780 at 0xB67191: manager, actor, the entry, null, 0, 0, 1, 0, null) and goes on removing
		// that same entry pointer (0xB6720C, 0xB6721E). The body's mask and 3D follow the engine's own unequip. A stacked
		// worn entry (owner ruling 2026-12-21): the count of 1 is below its total, so the step skips the unequip (jb at
		// 0xB67152; the handle path passes 0 as the walk's fourth argument, 0xB67AE3, so the walk visits the entry itself,
		// 0xB89768 -> 0xB89FB2), takes one copy (the take lowers the count, 0xB673A5) and stops (0xB67352); the entry
		// stays worn with the rest. StripHidden then unequips the rest (UnequipRest).
		// `carried`: the object's total over all its entries, read under the same lock.
		StripEntry MakeHandle(void* actor, const Piece& p, std::uint32_t& handle, std::uint32_t& total, std::uint32_t& carried)
		{
			engine::InventoryLock lock(actor);
			void* const         list = game::Ptr(actor, game::kRefr_Inventory);
			std::uint32_t       index = 0;
			bool                pairWorn = false;
			const StripEntry    found = FindStripEntry(list, p.object, p.instance, index, total);
			carried = CarriedOf(list, p.object, p.instance, pairWorn);
			if (found == StripEntry::Found || found == StripEntry::Stacked) {
				// Never fall back to a removal without a handle: that is the matching this replaces.
				engine::g.makeItemHandle(&handle, game::At<std::uint32_t>(list, game::kList_OwnerHandle), index);
			}
			return found;
		}

		// Stacked, after its one copy was deleted (review finding 2): the rest of the stack is still worn, though it was
		// hidden at death, and S5 from 7 after a cache rebuild (3.3) would draw it. Unequip it with the call and
		// arguments the engine's own removal uses at 0xB67191 (and S9, Loot.cpp): the same Unequip 0x19A2780 the Found
		// path goes through inside the removal, so the mask and 3D follow the same engine unequip path. No lock held
		// (the unequip takes it itself, 0x19A2853). READ: its worker 0x19A66B0 re-equips other items only for the
		// player (dil set at 0x19A67E7 only when the actor is [0x5E61438]; 0x19A68ED skips 0x19A68F3..0x19A6B37
		// otherwise); its one other Equip (0x19A706B) is the skin path that follows every unequip, Found's included.
		// It does not call Actor::RemoveItem, so S9 does not see it. Worn is per entry (flags & 7), so the whole rest
		// leaves worn; if the entry merges with a later equal unworn one, the object's total is unchanged and the
		// success test (total, pair worn) does not depend on which entry holds it.
		void UnequipRest(void* actor, const Piece& p)
		{
			const engine::ObjectPair pair{ p.object, p.instance };  // instance referenced by the Piece
			engine::g.unequip(*engine::g.equipManager, actor, &pair, nullptr, false, false, true, false, nullptr);
		}
	}

	std::uint32_t StripHidden(void* actor, std::uint32_t deathMask)
	{
		if (!actor || deathMask == 0 || !Eligible(actor)) {
			return 0;
		}
		Piece             pieces[8];
		const std::size_t n = FindHidden(actor, deathMask, pieces);
		std::uint32_t     removed = 0;
		for (std::size_t i = 0; i < n; ++i) {
			Piece&           p = pieces[i];
			std::uint32_t    handle = game::kNoHandle, total = 0, carried = 0;
			const StripEntry made = MakeHandle(actor, p, handle, total, carried);
			const bool       stacked = made == StripEntry::Stacked;
			const bool       named = (made == StripEntry::Found || stacked) && handle != game::kNoHandle;
			bool             gone = false, unequipped = false;
			if (named) {
				RemoveRequest request;
				request.object = p.object;
				request.instance = p.instance;
				request.handle = handle;
				request.count = 1;
				std::uint32_t outHandle = game::kNoHandle;
				// Actor::RemoveItem's original, through the S9 gateway: our S9 code does not see it, the engine does all
				// of it (TESObjectREFR::RemoveItem: unequip of the named worn entry, then its removal).
				loot::g_removeItem(actor, &outHandle, &request);
#ifdef LOOTFIX_DEV_SELFTEST
				selftest::NoteStripRemoval(game::FormId(actor), game::FormId(p.object), outHandle);
#endif
				if (void* const registry = *engine::g.handleRegistry; registry) {
					engine::g.releaseItemHandle(registry, &handle);
				}
				// Gone: the object's total fell by exactly one, and nothing of the pair is worn any more. Stacked: the
				// removal leaves the rest worn; only when it took exactly one copy is the rest unequipped, then the same
				// test runs again (the rest stays carried, unworn, as loot).
				bool          wornAfter = true;
				std::uint32_t left = CarriedNow(actor, p, wornAfter);
				if (stacked && left + 1 == carried && wornAfter) {
					UnequipRest(actor, p);
					unequipped = true;
					left = CarriedNow(actor, p, wornAfter);
				}
				gone = left + 1 == carried && !wornAfter;
			}
			removed |= gone ? p.bits : 0u;  // nothing of the pair is worn any more: every piece the body wears was shown
			if (g_settings.logChecks) {
				const std::uint32_t id = game::FormId(actor), item = game::FormId(p.object);
				if (stacked && named) {
					log::Line(gone && unequipped ? "strip %08X item=%08X bit=%u one of %u copies deleted, the spare unequipped" :
					          gone               ? "strip %08X item=%08X bit=%u one of %u copies deleted, the spare already unworn (no unequip)" :
					          unequipped         ? "strip %08X item=%08X bit=%u one of %u copies deleted, FAILED: still worn after the unequip, or the total changed" :
					                               "strip %08X item=%08X bit=%u one of %u copies FAILED: total did not fall by exactly one, not unequipped",
						id, item, p.bits, total);
				} else {
					const char* why = made == StripEntry::NotWorn     ? " FAILED: no worn entry of it left, not removed" :
					                  made == StripEntry::EarlierCopy ? " FAILED: an entry of the same object is before the worn one, not removed" :
					                  !named                          ? " FAILED: no stack handle, not removed" :
					                  gone                            ? "" :
					                                                    " FAILED: total did not fall by exactly one, or still worn";
					log::Line("strip %08X item=%08X bit=%u%s", id, item, p.bits, why);
				}
			}
			game::Release(p.instance);
		}
		return removed;
	}
}
