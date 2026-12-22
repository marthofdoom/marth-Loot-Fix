#include "Events.h"

#include "Log.h"
#include "Queue.h"
#include "Settings.h"

#include <unordered_map>

namespace swl::events
{
	namespace
	{
		MpscQueue<Event, 4096>                       g_queue;
		std::unordered_map<std::uint32_t, std::uint32_t> g_lastLife;  // main thread only
	}

	void Push(Kind kind, std::uint32_t actor, std::uint32_t a, std::uint32_t b)
	{
		if (g_settings.logChecks) {
			g_queue.Push(Event{ kind, actor, a, b });
		}
	}

	void Drain()
	{
		Event e;
		while (g_queue.Pop(e)) {
			switch (e.kind) {
			case Kind::Unequip:
				log::Line("S9 unequip %08X item=%08X by=%s", e.actor, e.a, e.b == 1 ? "player" : e.b == 2 ? "npc" : "other");
				break;
			case Kind::Life:
				{
					// One line per actor and state: S1 runs for every worn piece every time a list is built.
					const auto [it, fresh] = g_lastLife.try_emplace(e.actor, e.a);
					if (fresh || it->second != e.a) {
						it->second = e.a;
						log::Line("life %08X state=%u", e.actor, e.a);
					}
					if (g_lastLife.size() > 4096) {
						g_lastLife.clear();
					}
					break;
				}
			}
		}
		if (const std::uint64_t dropped = g_queue.TakeDropped()) {
			log::Line("(%llu check lines dropped: queue full)", static_cast<unsigned long long>(dropped));
		}
	}
}
