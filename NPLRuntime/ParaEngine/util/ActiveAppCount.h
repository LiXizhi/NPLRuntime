#pragma once

#include <Windows.h>
#include <TlHelp32.h>
#include <cwchar>
#include <unordered_set>

namespace ParaEngine
{
	namespace ActiveAppCountDetail
	{
		struct Windows
		{
			std::unordered_set<DWORD> candidates;
			std::unordered_set<DWORD> active;
		};

		inline BOOL CALLBACK CountWindow(HWND window, LPARAM parameter)
		{
			auto& windows = *reinterpret_cast<Windows*>(parameter);
			DWORD pid = 0;
			GetWindowThreadProcessId(window, &pid);
			if (windows.candidates.count(pid) == 0 || windows.active.count(pid) != 0 ||
				!IsWindowVisible(window) || GetWindow(window, GW_OWNER) != nullptr ||
				IsHungAppWindow(window))
				return TRUE;

			// Minimized windows remain visible. Windowless shutdown leftovers and
			// hidden helper windows must not consume a client slot. Check the hung
			// state before probing, since Windows ghost windows can answer messages.
			DWORD_PTR result = 0;
			const bool responsive = SendMessageTimeoutW(window, WM_NULL, 0, 0,
				SMTO_ABORTIFHUNG | SMTO_BLOCK | SMTO_ERRORONEXIT, 200, &result) != 0;
			// A short timeout alone can be normal loading work or an access error.
			// Exclude only windows that Windows also considers persistently hung.
			if (IsWindow(window) && (responsive || !IsHungAppWindow(window)))
				windows.active.insert(pid);
			return TRUE;
		}
	}

	// Includes this process even before its window is created. Each other
	// matching client needs a visible, non-hung main window and counts once.
	inline int CountActiveAppProcesses()
	{
		wchar_t filename[MAX_PATH] = {};
		const DWORD length = GetModuleFileNameW(nullptr, filename, MAX_PATH);
		if (length == 0 || length >= MAX_PATH)
			return 1;
		const wchar_t* name = std::wcsrchr(filename, L'\\');
		name = name ? name + 1 : filename;

		const HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
		if (snapshot == INVALID_HANDLE_VALUE)
			return 1;

		ActiveAppCountDetail::Windows windows;
		const DWORD currentPid = GetCurrentProcessId();
		PROCESSENTRY32W process = {};
		process.dwSize = sizeof(process);
		if (Process32FirstW(snapshot, &process))
		{
			do
			{
				if (process.th32ProcessID != currentPid &&
					(_wcsicmp(process.szExeFile, name) == 0 ||
					 _wcsicmp(process.szExeFile, L"ParaEngineClient.exe") == 0))
					windows.candidates.insert(process.th32ProcessID);
			} while (Process32NextW(snapshot, &process));
		}
		CloseHandle(snapshot);

		// Process snapshots also work across 32/64-bit clients, without opening
		// their modules or depending on a fixed-size process ID buffer.
		if (!windows.candidates.empty())
			EnumWindows(ActiveAppCountDetail::CountWindow, reinterpret_cast<LPARAM>(&windows));
		return 1 + static_cast<int>(windows.active.size());
	}
}
