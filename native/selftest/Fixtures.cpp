#include "SelfTest_internal.h"

#include "Engine.h"

#include <algorithm>

namespace swl::selftest
{
	namespace
	{
		constexpr std::uint32_t kPlayerId = 0x14;

		std::vector<std::uint32_t> g_registry;  // ids of the references this run created (2.2)

		struct Taken
		{
			std::uint32_t form;
			std::uint32_t count;
		};
		std::vector<Taken> g_taken;

		bool g_toggled = false;   // tgm, tcai and tdetect are toggled once (odd count = on)
		bool g_selected = false;  // a prid ran
	}

	bool Spawn(std::uint32_t base, std::uint32_t& id, std::string& why)
	{
		id = 0;
		const std::vector<std::uint32_t> before = LastCreated();
		Console("player.placeatme %X 1", base);
		const std::vector<std::uint32_t> list = LastCreated();
		if (list == before) {
			why = "the last-created list did not change (" + Num(list.size()) + " handles): placeatme did not run";
			return false;
		}
		// The list is this line's own (PlaceAtMe cleared it): every dynamic actor in it is ours to remove.
		std::uint32_t made = 0;
		std::uint8_t  type = 0;
		bool          single = false;
		for (const std::uint32_t handle : list) {
			std::uint32_t one = 0;
			std::uint8_t  oneType = 0;
			if (!ResolveRef(handle, one, oneType)) {
				continue;
			}
			made = one;
			type = oneType;
			single = list.size() == 1;
			if (oneType == game::kType_Actor && one >= 0xFF000000u && one != kPlayerId &&
			    std::find(g_registry.begin(), g_registry.end(), one) == g_registry.end()) {
				g_registry.push_back(one);
			}
		}
		if (list.size() != 1) {
			why = "placeatme made " + Num(list.size()) + " references, not 1";
			return false;
		}
		if (!single) {
			why = "the new handle did not resolve";
			return false;
		}
		if (type != game::kType_Actor || made < 0xFF000000u) {
			why = "the new reference " + Hex8(made) + " is not a dynamic actor (type " + Hex2(type) + ")";
			return false;
		}
		id = made;
		return true;
	}

	void* Fixture(std::uint32_t id)
	{
		if (id < 0xFF000000u || std::find(g_registry.begin(), g_registry.end(), id) == g_registry.end()) {
			return nullptr;
		}
		void* const actor = engine::g.lookupForm(id);
		if (!actor || game::FormType(actor) != game::kType_Actor || actor == Player()) {
			return nullptr;
		}
		return actor;
	}

	void Select(std::uint32_t id)
	{
		g_selected = true;
		Console("prid %08X", id);
	}

	void Kill(std::uint32_t id)
	{
		Select(id);
		Console("kill");
	}

	void NoteTaken(std::uint32_t form, std::uint32_t count)
	{
		for (Taken& t : g_taken) {
			if (t.form == form) {
				t.count += count;
				return;
			}
		}
		g_taken.push_back({ form, count });
	}

	void ToggleWorld()
	{
		Console("tgm");
		Console("tcai");
		Console("tdetect");
		g_toggled = !g_toggled;
	}

	std::uint32_t FixtureCount() { return static_cast<std::uint32_t>(g_registry.size()); }

	std::uint32_t Cleanup()
	{
		if (g_taken.empty() && g_registry.empty() && !g_toggled && !g_selected) {
			return 0;  // the run changed nothing: no console line
		}
		if (!OnMainThread()) {
			const auto left = static_cast<std::uint32_t>(g_registry.size());
			Out("cleanup refused: not on the main thread; %u actors, %zu taken forms and the toggles (%d) are left as they are", left, g_taken.size(),
				g_toggled);
			return left;
		}
		for (const Taken& t : g_taken) {
			if (t.count) {
				Console("player.removeitem %X %u", t.form, t.count);
			}
		}
		g_taken.clear();
		std::uint32_t left = 0;
		for (const std::uint32_t id : g_registry) {
			if (!Fixture(id)) {
				++left;  // counted, not chased
				continue;
			}
			Select(id);
			Console("disable");
			Console("markfordelete");
		}
		g_registry.clear();
		if (g_toggled) {
			ToggleWorld();
		}
		Select(kPlayerId);
		g_selected = false;
		return left;
	}
}
