#pragma once
#include <cstdint>

// The rule for the dead (Docs/PLAN-V1.md section 3.3). Pure: the same input always gives the same output, and the
// output fed back in gives itself, because the engine stores the result and hands it back as the next input.
namespace swl
{
	// What the body wears now, one flag per worn-visibility keyword.
	struct Worn
	{
		bool suit = false;
		bool helmet = false;
		bool pack = false;
		bool body = false;  // body apparel (clothes); the skin is not an inventory item and does not count
		bool head = false;  // head apparel (hats)
	};

	// m: the mask the engine returns (for a dead body with a cache: the mask frozen at death). Not called for 0.
	// Bits above the five worn bits are kept as they are.
	constexpr std::uint32_t RuleForTheDead(std::uint32_t m, const Worn& w)
	{
		const bool fallback = w.suit && !(m & 1) && !w.body;  // the suit was hidden and the clothes shown instead are gone
		const bool suit = w.suit && ((m & 1) || fallback);
		// No suit worn (or the fallback): a worn helmet or pack is drawn, whatever the bit says. A fresh computation
		// (cache 0 after a cell return or a save without the process) sets helmet and pack only with the suit bit, so
		// without this a body whose suit was taken would lose its worn helmet and pack from view.
		const bool open = fallback || !w.suit;
		const bool helmet = w.helmet && ((m & 2) || (open && !w.head));
		const bool pack = w.pack && ((m & 4) || open);
		return (m & ~0x1Fu) | (suit ? 1u : 0u) | (helmet ? 2u : 0u) | (pack ? 4u : 0u) | (suit ? 0u : 8u) | (helmet ? 0u : 0x10u);
	}

	static_assert(RuleForTheDead(0x07, { false, true, true, false, false }) == 0x0E, "suit taken, helmet and pack left");
	static_assert(RuleForTheDead(0x0E, { false, false, true, false, false }) == 0x1C, "then the helmet");
	static_assert(RuleForTheDead(0x18, { true, true, true, false, false }) == 0x07, "suit hidden at death, clothes taken");
	static_assert(RuleForTheDead(0x18, { false, true, true, true, false }) == 0x0E, "fresh mask, no suit: helmet and pack drawn");

	// Fix round 2 (Docs/PLAN-V1.md 3.3, "cache 0"): the mask the rule starts from. With a cached mask (or while the
	// body is dying, life state 1) that is what the engine returned. With the cache at 0 on a body that is already dead
	// (2 or 5: the process was rebuilt on a cell return), the engine's fresh computation follows the living rules of
	// the place the body lies in now, and would hide a suit the body wore in view at death. The hidden-gear strip
	// deletes at death every suit, helmet and pack that was not shown, so on a dead body every worn one was shown:
	// the start is 7 (suit, helmet and pack bits set), and the rule then draws exactly what is worn.
	constexpr std::uint32_t MaskBase(std::uint32_t m, std::uint32_t cache, std::uint32_t life)
	{
		return cache != 0 || life == 1 ? m : (m & ~0x1Fu) | 0x07u;
	}

	static_assert(MaskBase(0x18, 0, 2) == 0x07 && MaskBase(0x18, 0, 1) == 0x18 && MaskBase(0x18, 0x18, 2) == 0x18, "fresh start only for the dead with no cache");
	static_assert(RuleForTheDead(MaskBase(0x18, 0, 2), { true, true, true, true, false }) == 0x07, "cache 0, suit worn: the suit is drawn");
	static_assert(RuleForTheDead(MaskBase(0x07, 0, 2), { false, true, true, true, false }) == 0x0E, "cache 0, suit taken: clothes, helmet, pack");

	// Whether a worn piece was hidden at death: it is a suit, helmet or pack (its keyword bits 1, 2, 4) and none of its
	// keyword bits, the apparel ones (8, 0x10) included, is set in the death mask. ApplyWornVisibility shows a part when
	// any of its keywords has its bit set (0x18E6A80), so a piece with any set bit was drawn and is never removed.
	// (DATA: no ARMO in Starfield.esm carries a suit, helmet or pack keyword and an apparel keyword; mods may.)
	constexpr bool PieceHidden(std::uint32_t pieceBits, std::uint32_t deathMask)
	{
		return (pieceBits & 0x07u) != 0 && (pieceBits & deathMask & 0x1Fu) == 0;
	}

	static_assert(PieceHidden(0x01, 0x18) && !PieceHidden(0x01, 0x07) && !PieceHidden(0x09, 0x18) && !PieceHidden(0x08, 0x00) && PieceHidden(0x07, 0x18) &&
	              !PieceHidden(0x07, 0x02), "hidden only with every one of its bits clear");

	// The hidden-gear strip (Docs/PLAN-V1.md 3.5): the suit, helmet and pack bits (1, 2, 4) of pieces the body wears
	// although the mask frozen at death hides them. Those pieces are removed; nothing whose bit is set is touched.
	constexpr std::uint32_t HiddenWorn(std::uint32_t deathMask, const Worn& w)
	{
		return (w.suit && !(deathMask & 1) ? 1u : 0u) | (w.helmet && !(deathMask & 2) ? 2u : 0u) | (w.pack && !(deathMask & 4) ? 4u : 0u);
	}

	// What is worn once the hidden pieces are gone.
	constexpr Worn AfterStrip(const Worn& w, std::uint32_t stripped)
	{
		return Worn{ w.suit && !(stripped & 1), w.helmet && !(stripped & 2), w.pack && !(stripped & 4), w.body, w.head };
	}

	static_assert(HiddenWorn(0x18, { true, true, true, true, false }) == 0x07, "breathable interior: suit, helmet and pack go");
	static_assert(HiddenWorn(0x15, { true, true, true, true, true }) == 0x02, "helmet hidden under a hat: the helmet goes");
	static_assert(HiddenWorn(0x07, { true, true, true, true, false }) == 0, "everything shown: nothing goes");
	static_assert(RuleForTheDead(0x18, AfterStrip({ true, true, true, true, false }, 0x07)) == 0x18, "after the strip the body looks as it died");
}
