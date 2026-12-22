#include "SelfTest.h"
#include "SelfTest_internal.h"

#include "Log.h"

#include <Windows.h>

#include <atomic>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace swl::selftest
{
	namespace
	{
		constexpr std::size_t kLines = 1024;
		constexpr std::size_t kLineBytes = 240;

		char          g_lines[kLines][kLineBytes];
		std::uint64_t g_next = 0;  // number of the next line
		std::uint64_t g_lost = 0;  // see LostLines
		DyingStats    g_dying;
		std::vector<Row> g_rows;

		constexpr char kPrefix[] = "[selftest] ";

		// The strip tap (NoteStripRemoval). Main thread only. Bounded: reserved at RUN start (StripTapReset), so a note
		// never allocates; past the bound a note is counted as a lost line (a verdict that might rest on it is INVALID).
		struct StripNote
		{
			std::uint32_t actor;
			std::uint32_t form;
			std::uint32_t outHandle;
		};
		constexpr std::size_t  kStripNotes = 4096;
		std::vector<StripNote> g_strips;

		// The S9 tap (NoteRemoveCall): any thread. A slot is claimed by the counter, written, then published.
		struct RemoveSlot
		{
			std::atomic<bool> ready{ false };
			RemoveNote        note;
		};
		constexpr std::size_t      kRemoveNotes = 4096;
		constexpr std::size_t      kRemoveReason = 0x20;  // u32 (Strip.cpp RemoveRequest): 3 and 0x2D drop into the world, 0 deletes
		RemoveSlot                 g_removes[kRemoveNotes];
		std::atomic<std::uint64_t> g_removeNext{ 0 };
		std::uintptr_t             g_imageBase = 0;  // SetImageBase, at plugin load (before any seat is installed)

		// The clothes tap: the clothes the job settled on per body ("clothes <id> added=<form>", "kept=<form>", or the
		// watch's "after 3D: ... form=<form>"), the last line winning. Fixed table, never reset; past kGiven bodies a
		// note is counted as a lost line.
		struct Given
		{
			std::uint32_t actor;
			std::uint32_t form;
		};
		constexpr std::size_t kGiven = 1024;
		Given                 g_given[kGiven];
		std::size_t           g_givenCount = 0;

		void NoteClothes(const char* line)
		{
			char*               end = nullptr;
			const char* const   id = line + 8;  // "clothes "
			const unsigned long actor = std::strtoul(id, &end, 16);
			if (end != id + 8 || *end != ' ') {
				return;
			}
			const char* at = nullptr;
			if (std::strncmp(end + 1, "added=", 6) == 0) {
				at = end + 7;
			} else if (std::strncmp(end + 1, "kept=", 5) == 0) {
				at = end + 6;
			} else if (std::strncmp(end + 1, "after 3D:", 9) == 0) {
				at = std::strstr(end, " form=");
				at = at ? at + 6 : nullptr;
			}
			char*               formEnd = nullptr;
			const unsigned long form = at ? std::strtoul(at, &formEnd, 16) : 0;
			if (!at || formEnd != at + 8 || form == 0) {
				return;
			}
			for (std::size_t i = 0; i < g_givenCount; ++i) {
				if (g_given[i].actor == actor) {
					g_given[i].form = static_cast<std::uint32_t>(form);
					return;
				}
			}
			if (g_givenCount == kGiven) {
				++g_lost;
				return;
			}
			g_given[g_givenCount++] = { static_cast<std::uint32_t>(actor), static_cast<std::uint32_t>(form) };
		}

		void NoteDying(const char* line)
		{
			// "dying <8 hex> life1=<n> frames" (Clothes.cpp)
			char*                    end = nullptr;
			const char* const        id = line + 6;
			std::strtoul(id, &end, 16);
			char*                    tail = nullptr;
			const bool               exact = end == id + 8 && std::strncmp(end, " life1=", 7) == 0;
			const unsigned long      frames = exact ? std::strtoul(end + 7, &tail, 10) : 0;
			if (exact && tail && std::strcmp(tail, " frames") == 0) {
				const auto f = static_cast<std::uint32_t>(frames);
				g_dying.min = g_dying.n == 0 || f < g_dying.min ? f : g_dying.min;
				g_dying.max = g_dying.n == 0 || f > g_dying.max ? f : g_dying.max;
				++g_dying.n;
			} else if (std::strstr(line, " life1>=")) {
				++g_dying.open;
			}
		}
	}

	void OnLogLine(const char* text, int length)
	{
		if (length <= 0 || std::strncmp(text, kPrefix, sizeof(kPrefix) - 1) == 0) {
			return;  // the self-test's own lines are not the mod's
		}
		char* const       slot = g_lines[g_next % kLines];
		const std::size_t n = static_cast<std::size_t>(length) < kLineBytes - 1 ? static_cast<std::size_t>(length) : kLineBytes - 1;
		std::memcpy(slot, text, n);
		slot[n] = 0;
		++g_next;
		if (std::strncmp(slot, "dying ", 6) == 0) {
			NoteDying(slot);
		} else if (std::strncmp(slot, "clothes ", 8) == 0) {
			NoteClothes(slot);
		}
	}

	void OnLogDropped() { ++g_lost; }

	void NoteStripRemoval(std::uint32_t actorId, std::uint32_t formId, std::uint32_t outHandle)
	{
		if (g_strips.size() < g_strips.capacity() && g_strips.size() < kStripNotes) {
			g_strips.push_back({ actorId, formId, outHandle });
		} else {
			++g_lost;  // not reserved yet (no run) or full: a test that reads the tap now may miss a removal
		}
	}

	void StripTapReset()
	{
		g_strips.clear();
		g_strips.reserve(kStripNotes);
	}

	std::uint64_t StripTapMark() { return g_strips.size(); }

	bool StripTapOf(std::uint64_t mark, std::uint32_t actor, std::uint32_t form, std::uint32_t& outHandle)
	{
		for (std::size_t i = static_cast<std::size_t>(mark); i < g_strips.size(); ++i) {
			if (g_strips[i].actor == actor && g_strips[i].form == form) {
				outHandle = g_strips[i].outHandle;
				return true;
			}
		}
		return false;
	}

	void NoteRemoveCall(void* actor, void* request, std::uintptr_t returnAddress)
	{
		const std::uint64_t i = g_removeNext.fetch_add(1, std::memory_order_relaxed);
		if (i >= kRemoveNotes) {
			return;  // RemoveTapComplete is false from now on
		}
		const std::uintptr_t base = g_imageBase;  // a plain global: no magic static (its init guard) in a hook
		void* const       destination = game::Ptr(request, game::kRemove_Destination);
		RemoveNote&       n = g_removes[i].note;
		n.actor = game::FormId(actor);
		n.form = game::FormId(game::Ptr(request, game::kRemove_Object));
		n.count = game::At<std::uint32_t>(request, game::kRemove_Count);
		n.reason = game::At<std::uint32_t>(request, kRemoveReason);
		n.destination = destination ? game::FormId(destination) : 0;
		n.caller = returnAddress > base && returnAddress - base < 0xFFFFFFFFu ? static_cast<std::uint32_t>(returnAddress - base) : 0;
		g_removes[i].ready.store(true, std::memory_order_release);
	}

	void SetImageBase(std::uintptr_t base) { g_imageBase = base; }

	std::uint64_t RemoveTapMark() { return g_removeNext.load(std::memory_order_acquire); }

	bool RemoveTapComplete() { return g_removeNext.load(std::memory_order_acquire) <= kRemoveNotes; }

	std::vector<RemoveNote> RemoveTapSince(std::uint64_t mark, std::uint32_t actor)
	{
		std::vector<RemoveNote> out;
		const std::uint64_t     end = RemoveTapMark();
		for (std::uint64_t i = mark; i < end && i < kRemoveNotes; ++i) {
			// A slot claimed but not yet published is a removal still inside S9 on another thread: not counted.
			if (g_removes[i].ready.load(std::memory_order_acquire) && g_removes[i].note.actor == actor) {
				out.push_back(g_removes[i].note);
			}
		}
		return out;
	}

	bool ClothesGivenOf(std::uint32_t actor, std::uint32_t& form)
	{
		for (std::size_t i = 0; i < g_givenCount; ++i) {
			if (g_given[i].actor == actor) {
				form = g_given[i].form;
				return true;
			}
		}
		return false;
	}

	std::uint64_t LostLines() { return g_lost; }

	std::uint64_t LineMark() { return g_next; }

	bool SawLine(std::uint64_t mark, const std::string& start, const char* contains, std::string* got)
	{
		const bool          gone = g_next > kLines && mark < g_next - kLines;
		const std::uint64_t first = gone ? g_next - kLines : mark;
		g_lost += gone ? 1u : 0u;
		for (std::uint64_t i = first; i < g_next; ++i) {
			const char* line = g_lines[i % kLines];
			if (std::strncmp(line, start.c_str(), start.size()) == 0 && (!contains || std::strstr(line, contains))) {
				if (got) {
					*got = line;
				}
				return true;
			}
		}
		return false;
	}

	std::vector<std::string> LinesSince(std::uint64_t mark, const std::string& start)
	{
		const bool               gone = g_next > kLines && mark < g_next - kLines;
		const std::uint64_t      first = gone ? g_next - kLines : mark;
		std::vector<std::string> out;
		g_lost += gone ? 1u : 0u;
		for (std::uint64_t i = first; i < g_next; ++i) {
			const char* line = g_lines[i % kLines];
			if (std::strncmp(line, start.c_str(), start.size()) == 0) {
				out.emplace_back(line);
			}
		}
		return out;
	}

	const DyingStats& Dying() { return g_dying; }

	void Out(const char* format, ...)
	{
		char    text[900];
		va_list arguments;
		va_start(arguments, format);
		std::vsnprintf(text, sizeof(text), format, arguments);
		va_end(arguments);
		log::Line("%s%s", kPrefix, text);
	}

	std::string Hex2(std::uint32_t v)
	{
		char text[16];
		std::snprintf(text, sizeof(text), "%02X", v);
		return text;
	}

	std::string Hex8(std::uint32_t v)
	{
		char text[16];
		std::snprintf(text, sizeof(text), "%08X", v);
		return text;
	}

	std::string Num(std::uint64_t v) { return std::to_string(v); }

	const char* ResultName(Result r)
	{
		switch (r) {
		case Result::Pass: return "PASS";
		case Result::Fail: return "FAIL";
		case Result::Invalid: return "INVALID";
		case Result::Skip: return "SKIP";
		}
		return "?";
	}

	void Ctx::End(Result r, const std::string& why)
	{
		if (done) {
			return;
		}
		done = true;
		result = r;
		reason = why;
		if (r == Result::Fail && LostLines() != lost) {
			result = Result::Invalid;  // the verdict may rest on lines the run never saw
			reason = "log lines lost (" + Num(LostLines() - lost) + "): " + why;
		}
	}

	void Ctx::EndByChecks(const std::string& why)
	{
		End(bad == 0 ? Result::Pass : Result::Fail, bad == 0 ? why : Num(bad) + " check(s) BAD" + (why.empty() ? "" : ", " + why));
	}

	bool Ctx::Check(const char* what, bool ok, const std::string& got, const std::string& want)
	{
		Out("CHECK %s %s %s got=%s want=%s", id, what, ok ? "ok" : "BAD", got.c_str(), want.c_str());
		bad += ok ? 0 : 1;
		return ok;
	}

	void Ctx::Step(const char* format, ...)
	{
		char    buffer[600];
		va_list arguments;
		va_start(arguments, format);
		std::vsnprintf(buffer, sizeof(buffer), format, arguments);
		va_end(arguments);
		Out("STEP %s %s", id, buffer);
	}

	void AddRow(const char* id, const char* name, Result result, const std::string& reason)
	{
		g_rows.push_back({ id, name, result, reason });
		Out("ROW %s %s %s reason=\"%s\"", id, name, ResultName(result), reason.c_str());
	}

	void Summary(std::uint64_t frames, std::uint64_t seconds)
	{
		std::uint32_t counts[4]{};
		Out("==== SUMMARY ====");
		Out("| id  | name            | result  | reason");
		for (const Row& r : g_rows) {
			++counts[static_cast<std::uint32_t>(r.result)];
			Out("| %-3s | %-15s | %-7s | %s", r.id, r.name, ResultName(r.result), r.reason.c_str());
		}
		Out("TOTAL pass=%u fail=%u invalid=%u skip=%u frames=%llu seconds=%llu", counts[0], counts[1], counts[2], counts[3],
			static_cast<unsigned long long>(frames), static_cast<unsigned long long>(seconds));
	}
}
