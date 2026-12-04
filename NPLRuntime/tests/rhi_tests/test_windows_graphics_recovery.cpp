#include "WindowsGraphicsRecovery.h"
#include <cstdio>

using ParaEngine::WindowsGraphicsRecovery;

namespace
{
	int forwarded = 0;

	LONG WINAPI HostFilter(EXCEPTION_POINTERS*)
	{
		++forwarded;
		return EXCEPTION_EXECUTE_HANDLER;
	}

	bool CheckRecovery()
	{
		const auto original = SetUnhandledExceptionFilter(HostFilter);
		WindowsGraphicsRecovery clean;
		clean.Open(L"clean-exit");
		clean.WatchForCrash();
		clean.StopWatching();
		bool passed = !clean.PrefersD3D11() && SetUnhandledExceptionFilter(HostFilter) == HostFilter;

		WindowsGraphicsRecovery session;
		session.Open(L"test-client");
		session.WatchForCrash();
		const auto observer = SetUnhandledExceptionFilter(HostFilter);
		SetUnhandledExceptionFilter(observer);
		EXCEPTION_RECORD record = {};
		EXCEPTION_POINTERS info = { &record, nullptr };

		record.ExceptionCode = EXCEPTION_BREAKPOINT;
		passed = passed && observer && observer != HostFilter &&
			observer(&info) == EXCEPTION_EXECUTE_HANDLER && forwarded == 1 && !session.PrefersD3D11();
		record.ExceptionCode = EXCEPTION_ACCESS_VIOLATION;
		passed = passed && observer(&info) == EXCEPTION_EXECUTE_HANDLER && forwarded == 2;
		session.StopWatching();
		passed = (SetUnhandledExceptionFilter(original) == HostFilter) && passed;

		WindowsGraphicsRecovery nextLaunch, otherClient;
		nextLaunch.Open(L"test-client");
		otherClient.Open(L"other-client");
		passed = passed && nextLaunch.PrefersD3D11() && !otherClient.PrefersD3D11();

		const wchar_t oldDriver[] = L"previous driver";
		const auto changed = RegSetKeyValueW(HKEY_CURRENT_USER, L"Software\\ParaEngine\\GraphicsRecovery", L"test-client",
			REG_SZ, oldDriver, sizeof(oldDriver));
		return passed && changed == ERROR_SUCCESS && !nextLaunch.PrefersD3D11();
	}
}

int main()
{
	// Redirect HKCU for this process so the test cannot affect installed games.
	const auto path = L"Software\\ParaEngine-Recovery-Test-" + std::to_wstring(GetCurrentProcessId());
	HKEY isolated = nullptr;
	if (RegCreateKeyExW(HKEY_CURRENT_USER, path.c_str(), 0, nullptr, 0, KEY_ALL_ACCESS,
		nullptr, &isolated, nullptr) != ERROR_SUCCESS)
		return 1;
	const bool redirected = RegOverridePredefKey(HKEY_CURRENT_USER, isolated) == ERROR_SUCCESS;
	const bool passed = redirected && CheckRecovery();
	RegOverridePredefKey(HKEY_CURRENT_USER, nullptr);
	RegCloseKey(isolated);
	RegDeleteTreeW(HKEY_CURRENT_USER, path.c_str());
	std::puts(passed ? "Windows graphics recovery passed" : "Windows graphics recovery failed");
	return passed ? 0 : 1;
}
