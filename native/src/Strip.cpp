#include "Strip.h"

#include "Eligible.h"
#include "Engine.h"
#include "Game.h"
#include "Log.h"
#include "Loot.h"
#include "LootSearch.h"
#include "MaskRule.h"
#include "Settings.h"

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
			std::uint32_t count = 1;  // one copy: the one that was worn (fix round 4: a worn entry may hold more)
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
				p = { form, Ptr(entry, kEntry_Instance), 1, bits };
				AddRef(p.instance);
			}
			return n;
		}

		std::uint32_t CarriedNow(void* actor, const Piece& p, bool& pairWorn)
		{
			engine::InventoryLock lock(actor);
			return CarriedOf(game::Ptr(actor, game::kRefr_Inventory), p.object, p.instance, pairWorn);
		}

		// Just before the unequip, under the lock: which entry holds the worn piece (fix round 5, review finding 1). Taken
		// per piece, not in FindHidden: an earlier piece's removal may have emptied an entry and moved the ones after it.
		WornMark MarkNow(void* actor, const Piece& p)
		{
			engine::InventoryLock lock(actor);
			WornMark              mark;
			MarkWorn(game::Ptr(actor, game::kRefr_Inventory), p.object, p.instance, mark);
			return mark;
		}

		// After the unequip: the stack handle of the entry that held the worn piece, referenced (0x63CF10, as the
		// per-entry removal step makes it under the list's lock, 0xB8F598). The unequip leaves the entry where it was:
		// the engine's own per-entry step unequips at 0xB67191 and goes on with the same entry pointer (0xB6720C,
		// 0xB6721E). The entry named is the one MarkNow found worn (fix round 5): the removal takes the first entry the
		// engine counts equal to the named one, so naming an earlier never-worn spare that differs from the piece would
		// delete the spare and leave the piece. With no mark (nothing of the pair worn at MarkNow), or when the marked
		// entry cannot be found again (merged away, or moved with a new stacks array) or is still worn, FindStripEntry
		// names an entry only when it is the pair's single entry; two or more: NoEntry, nothing deleted (fix round 6).
		//
		// Why a handle (READ): without one, TESObjectREFR::RemoveItem matches entries by {object, instance} when the
		// request names an instance (0xB7C5E4 -> 0xB89FD0) and by object alone when it does not (0xB7C642 -> 0xB8A8C0,
		// compare at 0xB8A933), removing from the first matching entries in list order (visitor 0xB8F540 -> 0xB67100
		// until the count is met). A null-instance piece would take a different carried copy first. With a handle it
		// resolves the entry (0xB89690 -> 0xB84890) and removes only from entries equal to it by the engine's own test
		// 0x63F060 (same object, instance data, flag 0x20 and extra data; the worn bits are not compared), the first
		// such entry in list order. So the handle is made only once no entry of the pair is worn, or when the worn
		// piece is the only entry of its object and holds that one copy alone (FindStripEntry, fix rounds 3 and 4):
		// then whatever entry the removal takes is one the engine treats as the same item, and the piece is no longer
		// worn. A worn entry holding more than one copy, still worn, is refused: the removal's own step would unequip
		// and the request names one copy of a stack the engine treats as one worn item (0xB67191).
		StripEntry MakeHandle(void* actor, const Piece& p, const WornMark* mark, std::uint32_t& handle)
		{
			engine::InventoryLock lock(actor);
			void* const         list = game::Ptr(actor, game::kRefr_Inventory);
			std::uint32_t       index = 0;
			const StripEntry    found = FindStripEntry(list, p.object, p.instance, p.count, index, mark);
			if (found != StripEntry::Found) {
				return found;
			}
			engine::g.makeItemHandle(&handle, game::At<std::uint32_t>(list, game::kList_OwnerHandle), index);
			// Never fall back to a removal without a handle: that is the matching this replaces.
			return handle != game::kNoHandle ? StripEntry::Found : StripEntry::NoEntry;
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
			Piece&                   p = pieces[i];
			const engine::ObjectPair pair{ p.object, p.instance };
			// Off first, as TESObjectREFR::RemoveItem would do itself for a whole worn stack (0xB67191), so the body's
			// 3D and mask follow the engine's own unequip path.
			const WornMark mark = MarkNow(actor, p);
			if (!mark.set && g_settings.logChecks) {
				// Fix round 6 (review finding 1): FindHidden saw it worn, MarkNow did not (an earlier piece's unequip or
				// removal, or another writer). No entry is known to be the piece's own: only the pair's single entry
				// may be named below; with two or more, NoEntry and nothing is deleted.
				log::Line("strip %08X item=%08X bit=%u no mark: not worn before the unequip, single entry only", game::FormId(actor),
					game::FormId(p.object), p.bits);
			}
			engine::g.unequip(*engine::g.equipManager, actor, &pair, nullptr, false, false, true, false, nullptr);
			std::uint32_t    handle = game::kNoHandle;
			const StripEntry made = MakeHandle(actor, p, mark.set ? &mark : nullptr, handle);
			bool             gone = false;
			if (made == StripEntry::Found) {
				bool                wornBefore = false;
				const std::uint32_t carried = CarriedNow(actor, p, wornBefore);  // all entries of this object (old spares too)
				RemoveRequest request;
				request.object = p.object;
				request.instance = p.instance;
				request.handle = handle;
				request.count = p.count;
				std::uint32_t outHandle = game::kNoHandle;
				// Actor::RemoveItem's original, through the S9 gateway: our S9 code does not see it, the engine does all
				// of it (TESObjectREFR::RemoveItem, then nothing more for a dead actor).
				loot::g_removeItem(actor, &outHandle, &request);
				if (void* const registry = *engine::g.handleRegistry; registry && handle != game::kNoHandle) {
					engine::g.releaseItemHandle(registry, &handle);
				}
				// Gone: the object's total fell by exactly the one copy and nothing of the pair is still worn (the piece
				// itself, not only an equal copy, has left the body's worn set; no other copy went with it).
				bool                wornAfter = true;
				const std::uint32_t left = CarriedNow(actor, p, wornAfter);
				gone = left + p.count == carried && !wornAfter;
			}
			removed |= gone ? p.bits : 0u;
			if (g_settings.logChecks) {
				const char* why = made == StripEntry::NoEntry   ? " FAILED: no entry or no handle after the unequip" :
				                  made == StripEntry::StillWorn ? " FAILED: still worn after the unequip, with another copy of it carried, not removed" :
				                  gone                          ? "" :
				                                                  " FAILED: total did not fall by exactly one, or still worn";
				log::Line("strip %08X item=%08X bit=%u%s", game::FormId(actor), game::FormId(p.object), p.bits, why);
			}
			game::Release(p.instance);
		}
		return removed;
	}
}
