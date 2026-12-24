#pragma once
#include <windows.h>
#include <shlobj.h>
#include <cstdint>
#include <string>
#include <cwctype>

namespace ParaEngine
{
namespace WindowsStorage
{
	inline bool CanWrite(const std::wstring& dir)
	{
		if (dir.empty()) return false;
		const auto probe = dir + L"\\.para-probe-" + std::to_wstring(GetCurrentProcessId()) +
			L"-" + std::to_wstring(GetCurrentThreadId()) + L"-" + std::to_wstring(GetTickCount64());
		HANDLE handle = CreateFileW(probe.c_str(), GENERIC_WRITE | DELETE, 0, nullptr,
			CREATE_NEW, FILE_ATTRIBUTE_TEMPORARY | FILE_FLAG_DELETE_ON_CLOSE, nullptr);
		if (handle == INVALID_HANDLE_VALUE) return false;
		DWORD written = 0;
		const bool ok = WriteFile(handle, "1", 1, &written, nullptr) && written == 1;
		CloseHandle(handle);
		return ok;
	}

	// Keep installs separate even if both use the same launcher name.
	inline std::wstring UserDirectory(const std::wstring& root, const std::wstring& local)
	{
		if (local.empty()) return {};
		std::uint64_t id = 14695981039346656037ull;
		for (wchar_t c : root)
			id = (id ^ (c == L'/' ? L'\\' : std::towlower(c))) * 1099511628211ull;
		return local + L"\\ParaEngine\\Installs\\" + std::to_wstring(id);
	}

	inline std::wstring WritableRoot(const std::wstring& root, const std::wstring& local)
	{
		auto path = UserDirectory(root, local);
		// Keep an established profile active across elevation or ACL changes.
		// Reverting to the install on the next launch would hide saved worlds.
		if (!path.empty())
		{
			const auto attrs = GetFileAttributesW(path.c_str());
			if (attrs != INVALID_FILE_ATTRIBUTES && (attrs & FILE_ATTRIBUTE_DIRECTORY) &&
				!(attrs & FILE_ATTRIBUTE_REPARSE_POINT) && CanWrite(path)) return path;
		}
		if (CanWrite(root)) return root;
		if (!path.empty())
		{
			const int result = SHCreateDirectoryExW(nullptr, path.c_str(), nullptr);
			const auto attrs = GetFileAttributesW(path.c_str());
			if ((result == ERROR_SUCCESS || result == ERROR_ALREADY_EXISTS) &&
				attrs != INVALID_FILE_ATTRIBUTES && (attrs & FILE_ATTRIBUTE_DIRECTORY) &&
				!(attrs & FILE_ATTRIBUTE_REPARSE_POINT) && CanWrite(path)) return path;
		}
		return {}; // Never silently fall back to a shared temporary directory.
	}
}
}
