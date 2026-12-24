#pragma once

#ifdef _WIN32
#include <windows.h>
#include <string>

namespace ParaEngine
{
	// Keep engine paths (including asset and search keys) in their original form.
	// Only use extended paths at the native filesystem boundary. Directory walks
	// must opt in even for a short root: a child may cross MAX_PATH.
	inline std::wstring WindowsLongPath(std::wstring path, bool force = false)
	{
		if (path.empty() || path.compare(0, 4, L"\\\\?\\") == 0 || path.compare(0, 4, L"\\\\.\\") == 0)
			return path;

		// Directory creation needs room for a short (8.3) name. A relative
		// filename can cross this boundary once the working directory is added.
		constexpr size_t limit = MAX_PATH - 12;
		if (!force && path.size() < limit && path.size() >= 3 && path[1] == L':' &&
			(path[2] == L'\\' || path[2] == L'/'))
			return path;

		// Resolve relative paths, slashes and dot segments before disabling
		// Win32 normalization. Never prefix a relative or device path.
		wchar_t buffer[MAX_PATH];
		DWORD n = ::GetFullPathNameW(path.c_str(), MAX_PATH, buffer, nullptr);
		if (!n || (!force && n < limit)) return path;
		std::wstring full;
		if (n < MAX_PATH)
			full.assign(buffer, n);
		else
		{
			full.resize(n);
			const DWORD written = ::GetFullPathNameW(path.c_str(), n, &full[0], nullptr);
			if (!written || written >= n) return path;
			full.resize(written);
		}
		if (full.compare(0, 4, L"\\\\?\\") == 0 || full.compare(0, 4, L"\\\\.\\") == 0)
			return full;
		if (full.compare(0, 2, L"\\\\") == 0)
			return L"\\\\?\\UNC\\" + full.substr(2);
		if (full.size() >= 3 && full[1] == L':' && full[2] == L'\\')
			return L"\\\\?\\" + full;
		return path;
	}

	inline std::wstring WindowsPathWithoutPrefix(const std::wstring& path)
	{
		if (path.compare(0, 8, L"\\\\?\\UNC\\") == 0)
			return L"\\\\" + path.substr(8);
		if (path.compare(0, 4, L"\\\\?\\") == 0 && path.size() >= 7 && path[5] == L':')
			return path.substr(4);
		return path;
	}
}
#endif
