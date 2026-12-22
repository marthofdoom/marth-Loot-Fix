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

		bool g_toggled = false;  // tgm, tcai and tdetect are toggled once (odd count = on)
	}

	bool Spawn(std::uint32_t base, std::uint32_t& id, std::string& why)
	{
		id = 0;
		Console("player.placeatme %X 1", base);
		std::uint32_t       handle = 0;
		const std::uint32_t count = LastCreated(handle);
		if (count != 1) {
			why = "placeatme made " + Num(count) + " references, not 1";
			return false;
		}
		std::uint32_t made = 0;
		std::uint8_t  type = 0;
		if (!ResolveRef(handle, made, type)) {
			why = "the new handle did not resolve";
			return false;
		}
		if (type != game::kType_Actor || made < 0xFF000000u) {
			why = "the new reference " + Hex8(made) + " is not a dynamic actor (type " + Hex2(type) + ")";
			return false;
		}
		if (std::find(g_registry.begin(), g_registry.end(), made) == g_registry.end()) {
			g_registry.push_back(made);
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

	void Select(std::uint32_t id) { Console("prid %08X", id); }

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
		return left;
	}
}
