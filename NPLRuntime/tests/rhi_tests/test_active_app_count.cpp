#include "util/ActiveAppCount.h"
#include "util/ClientProcessCleanup.h"
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

namespace
{
	LRESULT CALLBACK FixtureWindowProc(HWND window, UINT message, WPARAM wparam, LPARAM lparam)
	{
		if (message == WM_DESTROY)
			PostQuitMessage(0);
		return DefWindowProcW(window, message, wparam, lparam);
	}

	int RunFixture(const wchar_t* mode, HANDLE ready, HANDLE stop, const wchar_t* lockFile = nullptr)
	{
		HANDLE resource = INVALID_HANDLE_VALUE;
		if (lockFile)
		{
			resource = CreateFileW(lockFile, GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
			if (resource == INVALID_HANDLE_VALUE) return 4;
		}
		// Committed memory and an exclusive file handle represent owned resources.
		void* memory = VirtualAlloc(nullptr, 16 * 1024 * 1024, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
		if (!memory) return 5;
		memset(memory, 0x61, 16 * 1024 * 1024);
		const HINSTANCE instance = GetModuleHandleW(nullptr);
		WNDCLASSW windowClass = {};
		windowClass.lpfnWndProc = FixtureWindowProc;
		windowClass.hInstance = instance;
		windowClass.lpszClassName = L"ActiveAppCountFixture";
		if (!RegisterClassW(&windowClass))
			return 2;

		std::vector<HWND> windows;
		if (std::wcscmp(mode, L"windowless") != 0 && std::wcscmp(mode, L"busy") != 0 && std::wcscmp(mode, L"delayed") != 0)
		{
			const int count = std::wcscmp(mode, L"multiple") == 0 ||
				std::wcscmp(mode, L"owned") == 0 ? 2 : 1;
			for (int i = 0; i < count; ++i)
			{
				const bool owned = std::wcscmp(mode, L"owned") == 0;
				HWND window = CreateWindowExW(WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW,
					windowClass.lpszClassName, L"AppCount test fixture", WS_OVERLAPPEDWINDOW,
					-32000, -32000, 100, 100, owned && i > 0 ? windows[0] : nullptr,
					nullptr, instance, nullptr);
				if (!window)
					return 3;
				windows.push_back(window);
				if (std::wcscmp(mode, L"hidden") != 0 && !(owned && i == 0))
					ShowWindow(window, std::wcscmp(mode, L"minimized") == 0 ?
						SW_SHOWMINNOACTIVE : SW_SHOWNOACTIVATE);
			}
		}

		MSG message;
		while (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE))
			DispatchMessageW(&message);
		if (std::wcscmp(mode, L"closed") == 0)
		{
			for (HWND window : windows) DestroyWindow(window);
			windows.clear();
		}
		SetEvent(ready);
		if (std::wcscmp(mode, L"busy") == 0)
		{
			volatile unsigned long counter = 0;
			while (WaitForSingleObject(stop, 0) == WAIT_TIMEOUT) ++counter;
		}
		if (std::wcscmp(mode, L"delayed") == 0)
		{
			WaitForSingleObject(stop, 60000);
			ResetEvent(stop);
			HWND window = CreateWindowExW(WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW,
				windowClass.lpszClassName, L"Recovered client", WS_OVERLAPPEDWINDOW,
				-32000, -32000, 100, 100, nullptr, nullptr, instance, nullptr);
			windows.push_back(window);
			ShowWindow(window, SW_SHOWNOACTIVATE);
			SetEvent(ready);
		}
		if (std::wcscmp(mode, L"hung") == 0 || std::wcscmp(mode, L"windowless") == 0 || std::wcscmp(mode, L"closed") == 0 || std::wcscmp(mode, L"recover") == 0)
		{
			WaitForSingleObject(stop, 60000);
			if (std::wcscmp(mode, L"recover") == 0)
			{
				ResetEvent(stop);
				SetEvent(ready);
			}
		}
		if (std::wcscmp(mode, L"hung") != 0 && std::wcscmp(mode, L"windowless") != 0 && std::wcscmp(mode, L"closed") != 0 && std::wcscmp(mode, L"busy") != 0)
		{
			bool quitting = false;
			do
			{
				while (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE))
				{
					if (message.message == WM_QUIT) { quitting = true; break; }
					DispatchMessageW(&message);
				}
			} while (!quitting && MsgWaitForMultipleObjects(1, &stop, FALSE, 60000, QS_ALLINPUT) == WAIT_OBJECT_0 + 1);
		}
		for (HWND window : windows)
			DestroyWindow(window);
		if (resource != INVALID_HANDLE_VALUE) CloseHandle(resource);
		VirtualFree(memory, 0, MEM_RELEASE);
		return 0;
	}

	struct Fixture
	{
		HANDLE ready = nullptr;
		HANDLE stop = nullptr;
		PROCESS_INFORMATION process = {};

		bool Start(const wchar_t* mode, const wchar_t* lockFile = nullptr, const wchar_t* image = nullptr)
		{
			SECURITY_ATTRIBUTES security = { sizeof(security), nullptr, TRUE };
			ready = CreateEventW(&security, TRUE, FALSE, nullptr);
			stop = CreateEventW(&security, TRUE, FALSE, nullptr);
			if (!ready || !stop)
				return false;
			wchar_t filename[MAX_PATH] = {};
			GetModuleFileNameW(nullptr, filename, MAX_PATH);
			if (image) wcscpy_s(filename, image);
			std::wstring command = L"\"" + std::wstring(filename) + L"\" --fixture " + mode +
				L" " + std::to_wstring(reinterpret_cast<uintptr_t>(ready)) +
				L" " + std::to_wstring(reinterpret_cast<uintptr_t>(stop));
			if (lockFile) command += L" \"" + std::wstring(lockFile) + L"\"";
			STARTUPINFOW startup = {};
			startup.cb = sizeof(startup);
			if (!CreateProcessW(filename, &command[0], nullptr, nullptr, TRUE,
				CREATE_NO_WINDOW, nullptr, nullptr, &startup, &process))
				return false;
			const HANDLE handles[] = { ready, process.hProcess };
			return WaitForMultipleObjects(2, handles, FALSE, 5000) == WAIT_OBJECT_0;
		}

		void Stop()
		{
			if (!process.hProcess)
				return;
			SetEvent(stop);
			if (WaitForSingleObject(process.hProcess, 2000) != WAIT_OBJECT_0)
			{
				TerminateProcess(process.hProcess, 1);
				WaitForSingleObject(process.hProcess, 1000);
			}
			CloseHandle(process.hThread);
			CloseHandle(process.hProcess);
			process = {};
		}

		~Fixture()
		{
			Stop();
			if (ready) CloseHandle(ready);
			if (stop) CloseHandle(stop);
		}
	};

	struct FindWindow
	{
		DWORD pid;
		HWND window = nullptr;
		static BOOL CALLBACK Visit(HWND window, LPARAM parameter)
		{
			auto& target = *reinterpret_cast<FindWindow*>(parameter);
			DWORD pid = 0;
			GetWindowThreadProcessId(window, &pid);
			if (pid == target.pid && IsWindowVisible(window))
			{
				target.window = window;
				return FALSE;
			}
			return TRUE;
		}
	};

	bool CheckCount(const char* scenario, int expected)
	{
		const ULONGLONG start = GetTickCount64();
		const int actual = ParaEngine::CountActiveAppProcesses();
		const ULONGLONG elapsed = GetTickCount64() - start;
		std::printf("%s: expected=%d actual=%d elapsed=%llu ms\n", scenario, expected, actual, elapsed);
		return actual == expected && elapsed < 1500;
	}

	bool RunTests()
	{
		const int baseline = ParaEngine::CountActiveAppProcesses();
		if (baseline < 1)
			return false;
		Fixture windowless, hidden, owned, healthy, minimized, multiple, hung;
		if (!windowless.Start(L"windowless") || !hidden.Start(L"hidden") || !owned.Start(L"owned") ||
			!CheckCount("windowless, hidden and owned helper windows do not count", baseline))
			return false;
		if (!healthy.Start(L"healthy") || !CheckCount("visible responsive client counts", baseline + 1))
			return false;
		if (!minimized.Start(L"minimized") || !CheckCount("minimized client still counts", baseline + 2))
			return false;
		if (!multiple.Start(L"multiple") || !CheckCount("multiple windows count once; fourth client is blocked", baseline + 3))
			return false;
		multiple.Stop();
		if (!CheckCount("exited client releases its slot", baseline + 2) || !hung.Start(L"hung"))
			return false;

		FindWindow target = { hung.process.dwProcessId };
		EnumWindows(FindWindow::Visit, reinterpret_cast<LPARAM>(&target));
		if (!target.window || IsHungAppWindow(target.window) ||
			!CheckCount("short loading stall still counts", baseline + 3))
			return false;
		const ULONGLONG deadline = GetTickCount64() + 10000;
		while (!IsHungAppWindow(target.window) && GetTickCount64() < deadline)
			Sleep(100);
		if (!IsHungAppWindow(target.window))
		{
			std::fprintf(stderr, "Windows did not mark the fixture hung within 10 seconds\n");
			return false;
		}
		if (!CheckCount("persistently hung client does not count", baseline + 2))
			return false;
		hung.Stop();
		healthy.Stop();
		minimized.Stop();
		return CheckCount("only this process and ignored leftovers remain", baseline);
	}

	bool WaitUntilHung(const Fixture& fixture)
	{
		FindWindow target = { fixture.process.dwProcessId };
		EnumWindows(FindWindow::Visit, reinterpret_cast<LPARAM>(&target));
		const ULONGLONG deadline = GetTickCount64() + 10000;
		while (target.window && !IsHungAppWindow(target.window) && GetTickCount64() < deadline) Sleep(50);
		return target.window && IsHungAppWindow(target.window);
	}

	bool RunCleanupTests()
	{
		using Cleanup = ParaEngine::ClientProcessCleanup;
		Cleanup::Policy policy;
		policy.startupMs = 0;
		policy.observeMs = 250;
		policy.closeMs = 250;
		policy.maxPollGapMs = 500;
		wchar_t directory[MAX_PATH], lockFile[MAX_PATH];
		GetTempPathW(MAX_PATH, directory);
		if (!GetTempFileNameW(directory, L"acl", 0, lockFile)) return false;
		Fixture hung;
		if (!hung.Start(L"hung", lockFile) || !WaitUntilHung(hung)) return false;
		HANDLE locked = CreateFileW(lockFile, GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, 0, nullptr);
		if (locked != INVALID_HANDLE_VALUE) { CloseHandle(locked); return false; }
		Cleanup cleanup(policy);
		cleanup.Poll();
		if (cleanup.Pending() != 1 || WaitForSingleObject(hung.process.hProcess, 0) != WAIT_TIMEOUT) return false;
		const ULONGLONG deadline = GetTickCount64() + 5000;
		while (cleanup.Pending() && GetTickCount64() < deadline) { Sleep(50); cleanup.Poll(); }
		DWORD exitCode = 0;
		GetExitCodeProcess(hung.process.hProcess, &exitCode);
		if (cleanup.Pending() || cleanup.GetStatus().closed != 1 || cleanup.GetStatus().terminateRequested != 1 ||
			cleanup.GetStatus().failed || exitCode != ERROR_PROCESS_ABORTED ||
			WaitForSingleObject(hung.process.hProcess, 0) != WAIT_OBJECT_0) return false;
		HANDLE released = CreateFileW(lockFile, GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, 0, nullptr);
		if (released == INVALID_HANDLE_VALUE) return false;
		CloseHandle(released);
		DeleteFileW(lockFile);
		std::puts("confirmed hung process terminated; process signaled and exclusive file lock released");

		Fixture recovered;
		if (!recovered.Start(L"recover") || !WaitUntilHung(recovered)) return false;
		Cleanup recovery(policy);
		recovery.Poll();
		ResetEvent(recovered.ready);
		SetEvent(recovered.stop);
		if (WaitForSingleObject(recovered.ready, 1000) != WAIT_OBJECT_0) return false;
		Sleep(50);
		recovery.Poll();
		if (recovery.Pending() || recovery.GetStatus().recovered != 1 || recovery.GetStatus().terminateRequested ||
			WaitForSingleObject(recovered.process.hProcess, 0) != WAIT_TIMEOUT) return false;
		std::puts("client recovered during observation; left running");
		recovered.Stop();

		Fixture graceful;
		if (!graceful.Start(L"recover") || !WaitUntilHung(graceful)) return false;
		Cleanup closing(policy);
		closing.Poll();
		const ULONGLONG closeDeadline = GetTickCount64() + 2000;
		while (!closing.GetStatus().closeRequested && GetTickCount64() < closeDeadline) { Sleep(50); closing.Poll(); }
		if (!closing.GetStatus().closeRequested) return false;
		SetEvent(graceful.stop); // Resume the client to process the queued WM_CLOSE.
		if (WaitForSingleObject(graceful.process.hProcess, 2000) != WAIT_OBJECT_0) return false;
		closing.Poll();
		GetExitCodeProcess(graceful.process.hProcess, &exitCode);
		if (closing.Pending() || closing.GetStatus().closed != 1 || closing.GetStatus().terminateRequested || exitCode) return false;
		std::puts("client honored normal close; confirmed exit without force");

		Fixture protectedStartup;
		if (!protectedStartup.Start(L"hung") || !WaitUntilHung(protectedStartup)) return false;
		policy.startupMs = 60000;
		Cleanup startup(policy);
		startup.Poll();
		Sleep(300);
		startup.Poll();
		if (startup.Pending() != 1 || startup.GetStatus().closeRequested ||
			WaitForSingleObject(protectedStartup.process.hProcess, 0) != WAIT_TIMEOUT) return false;
		std::puts("new client retained during startup grace");
		policy.startupMs = 0;
		policy.maxPollGapMs = 100;
		Cleanup interrupted(policy);
		interrupted.Poll();
		Sleep(300);
		interrupted.Poll();
		if (interrupted.Pending() != 1 || interrupted.GetStatus().closeRequested) return false;
		std::puts("observer pause resets continuous-hang observation");

		// Deny termination only on our own disposable fixture, while preserving
		// identity queries. Existing parent handles retain their original rights.
		// Elevated runners may start the test with SeDebugPrivilege enabled,
		// bypassing the fixture's DACL. Disable it in this test process only.
		TOKEN_PRIVILEGES privileges = {};
		privileges.PrivilegeCount = 1;
		HANDLE token = nullptr;
		if (!LookupPrivilegeValueW(nullptr, L"SeDebugPrivilege", &privileges.Privileges[0].Luid) ||
			!OpenProcessToken(GetCurrentProcess(), TOKEN_ADJUST_PRIVILEGES, &token))
		{
			std::fprintf(stderr, "Could not query the test token: %lu\n", GetLastError());
			return false;
		}
		// A token without this privilege already obeys the access check.
		const BOOL adjusted = AdjustTokenPrivileges(token, FALSE, &privileges, 0, nullptr, nullptr);
		const DWORD error = GetLastError();
		CloseHandle(token);
		if (!adjusted || (error != ERROR_SUCCESS && error != ERROR_NOT_ALL_ASSIGNED))
		{
			std::fprintf(stderr, "Could not disable test debug privilege: %lu\n", error);
			return false;
		}
		DWORD savedSize = 0;
		GetKernelObjectSecurity(protectedStartup.process.hProcess, DACL_SECURITY_INFORMATION, nullptr, 0, &savedSize);
		std::vector<BYTE> savedSecurity(savedSize);
		if (!GetKernelObjectSecurity(protectedStartup.process.hProcess, DACL_SECURITY_INFORMATION,
			reinterpret_cast<PSECURITY_DESCRIPTOR>(savedSecurity.data()), savedSize, &savedSize)) return false;
		BYTE worldSid[SECURITY_MAX_SID_SIZE], aclBuffer[256];
		DWORD sidSize = sizeof(worldSid);
		auto* acl = reinterpret_cast<PACL>(aclBuffer);
		SECURITY_DESCRIPTOR security;
		if (!CreateWellKnownSid(WinWorldSid, nullptr, worldSid, &sidSize) ||
			!InitializeAcl(acl, sizeof(aclBuffer), ACL_REVISION) ||
			!AddAccessDeniedAce(acl, ACL_REVISION, PROCESS_TERMINATE, worldSid) ||
			!AddAccessAllowedAce(acl, ACL_REVISION, PROCESS_QUERY_LIMITED_INFORMATION | SYNCHRONIZE | READ_CONTROL, worldSid) ||
			!InitializeSecurityDescriptor(&security, SECURITY_DESCRIPTOR_REVISION) ||
			!SetSecurityDescriptorDacl(&security, TRUE, acl, FALSE) ||
			!SetKernelObjectSecurity(protectedStartup.process.hProcess, DACL_SECURITY_INFORMATION, &security))
		{
			std::fprintf(stderr, "Could not set fixture permissions: %lu\n", GetLastError());
			return false;
		}
		Cleanup denied(policy);
		denied.Poll();
		const bool permissionReported = denied.GetStatus().failed == 1 && denied.GetStatus().closed == 0 &&
			denied.GetStatus().lastError == ERROR_ACCESS_DENIED &&
			WaitForSingleObject(protectedStartup.process.hProcess, 0) == WAIT_TIMEOUT;
		if (!SetKernelObjectSecurity(protectedStartup.process.hProcess, DACL_SECURITY_INFORMATION,
			reinterpret_cast<PSECURITY_DESCRIPTOR>(savedSecurity.data())))
		{
			std::fprintf(stderr, "Could not restore fixture permissions: %lu\n", GetLastError());
			return false;
		}
		if (!permissionReported)
		{
			const auto status = denied.GetStatus();
			std::fprintf(stderr, "Expected access denied, failed=%lu closed=%lu error=%lu pending=%zu\n",
				static_cast<DWORD>(status.failed), static_cast<DWORD>(status.closed), status.lastError,
				static_cast<size_t>(denied.Pending()));
			return false;
		}
		std::puts("termination permission denied: failure reported, no false confirmed exit");
		return true;
	}
    bool RunWindowlessTests()
    {
        using Cleaner = ParaEngine::WindowlessClientCleanup;
        using Gate = ParaEngine::ClientUpdateGate;
        Cleaner::Policy policy;
        policy.startupMs = 0;
        policy.observeMs = 250;
        policy.maxPollGapMs = 500;
        policy.exitMs = 1000;
        wchar_t image[MAX_PATH], directory[MAX_PATH], lockFile[MAX_PATH];
        GetModuleFileNameW(nullptr, image, MAX_PATH);
        GetTempPathW(MAX_PATH, directory);
        if (!GetTempFileNameW(directory, L"wlc", 0, lockFile)) return false;
        for (const wchar_t* mode : {L"windowless", L"closed"}) {
            Fixture leftover;
            if (!leftover.Start(mode, lockFile)) return false;
            Gate gate(image, policy, 3000);
            Gate::Result result = Gate::Result::Pending;
            const ULONGLONG until = GetTickCount64() + 4000;
            while (result == Gate::Result::Pending && GetTickCount64() < until) { result = gate.Poll(); Sleep(50); }
            if (result != Gate::Result::Ready || gate.GetStatus().closed != 1 ||
                WaitForSingleObject(leftover.process.hProcess, 0) != WAIT_OBJECT_0) return false;
            HANDLE released = CreateFileW(lockFile, GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, 0, nullptr);
            if (released == INVALID_HANDLE_VALUE) return false;
            CloseHandle(released);
            std::printf("windowless/closed-window leftover exited; file lock released: %ls\n", mode);
        }
        DeleteFileW(lockFile);
        for (const wchar_t* mode : {L"healthy", L"minimized", L"hidden", L"owned", L"hung"}) {
            Fixture healthy;
            if (!healthy.Start(mode)) return false;
            Gate gate(image, policy, 3000);
            if (gate.Poll() != Gate::Result::Blocked || !gate.GetStatus().protectedClients ||
                WaitForSingleObject(healthy.process.hProcess, 0) != WAIT_TIMEOUT) return false;
            std::printf("update blocked without terminating a client with a window: %ls\n", mode);
        }
        {
            Fixture starting;
            if (!starting.Start(L"windowless")) return false;
            auto startupPolicy = policy;
            startupPolicy.startupMs = 60000;
            Cleaner cleaner(image, startupPolicy);
            for (int i = 0; i < 8; ++i) { cleaner.Poll(); Sleep(50); }
            if (cleaner.GetStatus().closed || WaitForSingleObject(starting.process.hProcess, 0) != WAIT_TIMEOUT) return false;
            std::puts("new windowless client retained during startup grace");
        }
        {
            Fixture busy;
            if (!busy.Start(L"busy")) return false;
            Gate gate(image, policy, 800);
            Gate::Result result = Gate::Result::Pending;
            const ULONGLONG until = GetTickCount64() + 2000;
            while (result == Gate::Result::Pending && GetTickCount64() < until) { result = gate.Poll(); Sleep(50); }
            if (result != Gate::Result::Blocked || gate.LastError() != WAIT_TIMEOUT ||
                WaitForSingleObject(busy.process.hProcess, 0) != WAIT_TIMEOUT) return false;
            std::puts("busy windowless client retained; update timed out safely");
        }
        {
            Fixture recovering;
            if (!recovering.Start(L"delayed")) return false;
            Gate gate(image, policy, 3000);
            if (gate.Poll() != Gate::Result::Pending) return false;
            ResetEvent(recovering.ready);
            SetEvent(recovering.stop);
            if (WaitForSingleObject(recovering.ready, 1000) != WAIT_OBJECT_0 ||
                gate.Poll() != Gate::Result::Blocked ||
                WaitForSingleObject(recovering.process.hProcess, 0) != WAIT_TIMEOUT) return false;
            std::puts("client created its window during observation; termination cancelled");
        }
        {
            std::wstring other = std::wstring(directory) + L"client-cleanup-other-" + std::to_wstring(GetCurrentProcessId());
            CreateDirectoryW(other.c_str(), nullptr);
            other += std::wcsrchr(image, L'\\');
            if (!CopyFileW(image, other.c_str(), FALSE)) return false;
            Fixture foreign;
            if (!foreign.Start(L"windowless", nullptr, other.c_str())) return false;
            Gate gate(image, policy, 3000);
            if (gate.Poll() != Gate::Result::Ready || WaitForSingleObject(foreign.process.hProcess, 0) != WAIT_TIMEOUT) return false;
            foreign.Stop();
            DeleteFileW(other.c_str());
            other.resize(other.find_last_of(L'\\'));
            RemoveDirectoryW(other.c_str());
            std::puts("another installation's windowless client left running");
        }
        {
            Cleaner cleaner(image, policy);
            Fixture leftover;
            if (!leftover.Start(L"windowless")) return false;
            cleaner.Poll();
            Sleep(600); // A paused observer cannot prove continuous absence/activity.
            cleaner.Poll();
            if (cleaner.GetStatus().closed || WaitForSingleObject(leftover.process.hProcess, 0) != WAIT_TIMEOUT) return false;
            std::puts("observer interruption restarts windowless observation");
        }
        return true;
    }

}

int wmain(int argc, wchar_t** argv)
{
	if ((argc == 5 || argc == 6) && std::wcscmp(argv[1], L"--fixture") == 0)
		return RunFixture(argv[2], reinterpret_cast<HANDLE>(static_cast<uintptr_t>(_wcstoui64(argv[3], nullptr, 10))),
			reinterpret_cast<HANDLE>(static_cast<uintptr_t>(_wcstoui64(argv[4], nullptr, 10))), argc == 6 ? argv[5] : nullptr);
	return RunTests() && RunCleanupTests() && RunWindowlessTests() ? 0 : 1;
}
