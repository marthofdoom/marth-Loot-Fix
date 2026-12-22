#include "Settings.h"

#include "SuitFamily.h"

#include <cstdio>

namespace swl
{
	Settings g_settings;

	namespace
	{
		std::string_view Trim(std::string_view s)
		{
			while (!s.empty() && (s.front() == ' ' || s.front() == '\t' || s.front() == '\r' || s.front() == '\n' || s.front() == '\xEF' ||
									 s.front() == '\xBB' || s.front() == '\xBF')) {
				s.remove_prefix(1);
			}
			while (!s.empty() && (s.back() == ' ' || s.back() == '\t' || s.back() == '\r' || s.back() == '\n')) {
				s.remove_suffix(1);
			}
			return s;
		}

		char Lower(char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c; }

		bool ParseBool(std::string_view v, bool& out)
		{
			if (v == "1" || SameName(v, "true")) {
				out = true;
				return true;
			}
			if (v == "0" || SameName(v, "false")) {
				out = false;
				return true;
			}
			return false;
		}

		template <std::size_t N>
		std::vector<std::uint32_t> Ids(const std::uint32_t (&ids)[N])
		{
			return { ids, ids + N };
		}
	}

	bool SameName(std::string_view a, std::string_view b)
	{
		if (a.size() != b.size()) {
			return false;
		}
		for (std::size_t i = 0; i < a.size(); ++i) {
			if (Lower(a[i]) != Lower(b[i])) {
				return false;
			}
		}
		return true;
	}

	Settings DefaultSettings()
	{
		Settings s;
		// Defaults come from SuitFamilies.inc, which the generator checks against Starfield.esm.
		s.pools[kPool_CrimsonFleet] = Ids(kDefaultPool_CrimsonFleet);
		s.pools[kPool_Mercenary] = Ids(kDefaultPool_Mercenary);
		s.pools[kPool_Varuun] = Ids(kDefaultPool_Varuun);
		s.pools[kPool_Work] = Ids(kDefaultPool_Work);
		s.pools[kPool_Default] = Ids(kDefaultPool_Default);
		s.rivalDlls = { "StrippingArmor.dll", "LootWornArmor.dll" };
		s.rivalPlugins = { "StrippingArmor.esm" };
		return s;
	}

	std::vector<std::string> SplitNames(std::string_view list)
	{
		std::vector<std::string> out;
		while (!list.empty()) {
			const auto       comma = list.find(',');
			std::string_view part = Trim(list.substr(0, comma));
			if (!part.empty()) {
				out.emplace_back(part);
			}
			if (comma == std::string_view::npos) {
				break;
			}
			list.remove_prefix(comma + 1);
		}
		return out;
	}

	bool ParseFormIds(std::string_view list, std::vector<std::uint32_t>& out)
	{
		out.clear();
		for (const std::string& name : SplitNames(list)) {
			std::string_view s = name;
			if (s.size() > 2 && s[0] == '0' && (s[1] == 'x' || s[1] == 'X')) {
				s.remove_prefix(2);
			}
			if (s.empty() || s.size() > 8) {
				return false;
			}
			std::uint32_t value = 0;
			for (const char c : s) {
				const char l = Lower(c);
				const int  digit = l >= '0' && l <= '9' ? l - '0' : l >= 'a' && l <= 'f' ? l - 'a' + 10 : -1;
				if (digit < 0) {
					return false;
				}
				value = value << 4 | static_cast<std::uint32_t>(digit);
			}
			if (value == 0) {
				return false;
			}
			out.push_back(value);
		}
		return true;
	}

	void ParseIni(std::string_view text, Settings& settings, std::vector<std::string>& problems)
	{
		std::size_t lineNumber = 0;
		while (!text.empty()) {
			const auto       end = text.find('\n');
			std::string_view line = text.substr(0, end);
			text.remove_prefix(end == std::string_view::npos ? text.size() : end + 1);
			++lineNumber;

			if (const auto comment = line.find_first_of(";#"); comment != std::string_view::npos) {
				line = line.substr(0, comment);
			}
			line = Trim(line);
			if (line.empty() || line.front() == '[') {
				continue;
			}
			const auto equals = line.find('=');
			char       where[64];
			std::snprintf(where, sizeof(where), "line %zu: ", lineNumber);
			if (equals == std::string_view::npos) {
				problems.push_back(std::string(where) + "no '=' in \"" + std::string(line) + "\"");
				continue;
			}
			const std::string_view key = Trim(line.substr(0, equals));
			const std::string_view value = Trim(line.substr(equals + 1));

			bool* flag = SameName(key, "bEnabled")                ? &settings.enabled :
			             SameName(key, "bTakeAllTakesWornGear") ? &settings.takeAllTakesWornGear :
			             SameName(key, "bGiveClothes")          ? &settings.giveClothes :
			             SameName(key, "bLogChecks")            ? &settings.logChecks :
			                                                      nullptr;
			if (flag) {
				if (!ParseBool(value, *flag)) {
					problems.push_back(std::string(where) + std::string(key) + " must be 0 or 1, kept the default");
				}
				continue;
			}
			if (SameName(key, "sRivalDlls")) {
				settings.rivalDlls = SplitNames(value);
				continue;
			}
			if (SameName(key, "sRivalPlugins")) {
				settings.rivalPlugins = SplitNames(value);
				continue;
			}
			bool pool = false;
			for (std::uint32_t i = 0; i < kPoolCount; ++i) {
				if (SameName(key, kPoolKeys[i])) {
					pool = true;
					std::vector<std::uint32_t> ids;
					if (ParseFormIds(value, ids)) {
						settings.pools[i] = std::move(ids);
					} else {
						problems.push_back(std::string(where) + std::string(key) + " is not a list of hex form ids, kept the default");
					}
				}
			}
			if (!pool) {
				problems.push_back(std::string(where) + "unknown key " + std::string(key));
			}
		}
	}

	bool PluginsTxtHasActive(std::string_view text, std::string_view plugin)
	{
		while (!text.empty()) {
			const auto       end = text.find('\n');
			std::string_view line = Trim(text.substr(0, end));
			text.remove_prefix(end == std::string_view::npos ? text.size() : end + 1);
			if (!line.empty() && line.front() == '*' && SameName(Trim(line.substr(1)), plugin)) {
				return true;
			}
		}
		return false;
	}
}
