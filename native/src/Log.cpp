#include "Log.h"
#ifdef LOOTFIX_DEV_SELFTEST
#include "SelfTest.h"
#endif

#include <Windows.h>
#include <ShlObj.h>

#include <cstdarg>
#include <cstdio>
#include <string>

namespace swl::log
{
	namespace
	{
		constexpr std::uint64_t kMaxBytes = 16u * 1024 * 1024;

		HANDLE        g_file = INVALID_HANDLE_VALUE;
		std::uint64_t g_written = 0;

		void Write(const char* text, int length)
		{
			DWORD done = 0;
			WriteFile(g_file, text, static_cast<DWORD>(length), &done, nullptr);
			g_written += done;
		}
	}

	bool Open(const wchar_t* name)
	{
		PWSTR documents = nullptr;
		if (FAILED(SHGetKnownFolderPath(FOLDERID_Documents, KF_FLAG_DEFAULT, nullptr, &documents))) {
			CoTaskMemFree(documents);
			return false;
		}
		std::wstring path = documents;
		CoTaskMemFree(documents);
		for (const wchar_t* part : { L"\\My Games", L"\\Starfield", L"\\SFSE", L"\\Logs" }) {
			path += part;
			CreateDirectoryW(path.c_str(), nullptr);
		}
		const std::wstring file = path + L"\\" + name + L".log";
		const std::wstring previous = path + L"\\" + name + L".previous.log";
		Close();
		g_written = 0;
		MoveFileExW(file.c_str(), previous.c_str(), MOVEFILE_REPLACE_EXISTING);
		g_file = CreateFileW(file.c_str(), GENERIC_WRITE, FILE_SHARE_READ, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
		return g_file != INVALID_HANDLE_VALUE;
	}

	void Close()
	{
		if (g_file != INVALID_HANDLE_VALUE) {
			CloseHandle(g_file);
			g_file = INVALID_HANDLE_VALUE;
		}
	}

	void Line(const char* format, ...)
	{
		if (g_file == INVALID_HANDLE_VALUE || g_written > kMaxBytes) {
#ifdef LOOTFIX_DEV_SELFTEST
			selftest::OnLogDropped();
#endif
			return;
		}
		char       text[1024];
		SYSTEMTIME now;
		GetLocalTime(&now);
		int length = std::snprintf(text, sizeof(text), "[%02u:%02u:%02u.%03u] ", now.wHour, now.wMinute, now.wSecond, now.wMilliseconds);
#ifdef LOOTFIX_DEV_SELFTEST
		const int stamp = length;
#endif

		va_list arguments;
		va_start(arguments, format);
		const int body = std::vsnprintf(text + length, sizeof(text) - length - 2, format, arguments);
		va_end(arguments);
		if (body > 0) {
			const int room = static_cast<int>(sizeof(text)) - length - 3;
			length += body < room ? body : room;
		}
#ifdef LOOTFIX_DEV_SELFTEST
		selftest::OnLogLine(text + stamp, length - stamp);
#endif
		text[length++] = '\r';
		text[length++] = '\n';
		Write(text, length);

		if (g_written > kMaxBytes) {
			static constexpr char kFull[] = "LOG FULL: 16 MB reached, nothing more is written this session\r\n";
			Write(kFull, sizeof(kFull) - 1);
		}
	}
}
