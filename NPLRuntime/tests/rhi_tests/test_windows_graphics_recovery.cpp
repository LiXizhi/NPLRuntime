#include "WindowsGraphicsRecovery.h"
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <future>
#include <iterator>

using ParaEngine::WindowsGraphicsRecovery;

namespace
{
	int forwarded = 0;

	LONG WINAPI HostFilter(EXCEPTION_POINTERS*)
	{
		++forwarded;
		return EXCEPTION_EXECUTE_HANDLER;
	}

	bool NotifyHost(DWORD code)
	{
		const auto observer = SetUnhandledExceptionFilter(HostFilter);
		SetUnhandledExceptionFilter(observer);
		EXCEPTION_RECORD record = {};
		record.ExceptionCode = code;
		EXCEPTION_POINTERS info = { &record, nullptr };
		return observer && observer != HostFilter && observer(&info) == EXCEPTION_EXECUTE_HANDLER;
	}

	bool CheckSuccessfulTrial(const std::filesystem::path& log)
	{
		using Startup = WindowsGraphicsRecovery::Startup;
		const wchar_t client[] = L"working-client";
		WindowsGraphicsRecovery original, earlyExit, retry, nextLaunch;
		original.Open(client);
		original.WatchForCrash(log.wstring(), L"D3D12");
		const bool crashed = NotifyHost(EXCEPTION_ACCESS_VIOLATION);
		original.StopWatching();
		earlyExit.Open(client);
		retry.Open(client);
		if (!crashed || earlyExit.TakeAutomaticStartup() != Startup::Trial ||
			retry.TakeAutomaticStartup() != Startup::Default || retry.FinishCleanTrial(true) ||
			!earlyExit.FinishCleanTrial(false) || retry.TakeAutomaticStartup() != Startup::Trial ||
			!retry.FinishCleanTrial(true))
			return false;

		nextLaunch.Open(client);
		if (nextLaunch.TakeAutomaticStartup() != Startup::SuccessfulTrial ||
			original.TakeAutomaticStartup() != Startup::SuccessfulTrial || nextLaunch.IsRunningTrial())
			return false;

		const wchar_t oldDriver[] = L"previous driver";
		return RegSetKeyValueW(HKEY_CURRENT_USER, L"Software\\ParaEngine\\GraphicsRecovery", client,
			REG_SZ, oldDriver, sizeof(oldDriver)) == ERROR_SUCCESS && nextLaunch.TakeAutomaticStartup() == Startup::Default;
	}

	const wchar_t recoveryKey[] = L"Software\\ParaEngine\\GraphicsRecovery";

	// The driver identity this machine stores after each backend name.
	std::wstring Drivers(const std::wstring& client)
	{
		WindowsGraphicsRecovery probe;
		probe.Open(client);
		probe.BeginStartup(L"probe");
		std::wstring drivers;
		HKEY key = nullptr;
		if (RegOpenKeyExW(HKEY_CURRENT_USER, recoveryKey, 0, KEY_QUERY_VALUE, &key) == ERROR_SUCCESS)
		{
			wchar_t name[1024], data[4096];
			const std::wstring prefix = L"startup-pending|" + client + L"|";
			for (DWORD i = 0;; ++i)
			{
				DWORD nameLength = _countof(name), dataBytes = sizeof(data), type = 0;
				if (RegEnumValueW(key, i, name, &nameLength, nullptr, &type, reinterpret_cast<BYTE*>(data), &dataBytes) != ERROR_SUCCESS)
					break;
				if (std::wstring(name).rfind(prefix, 0) == 0)
					drivers = std::wstring(data).substr(6);
			}
			RegCloseKey(key);
		}
		probe.FinishStartup(false, nullptr);
		return drivers;
	}

	// A record left by a launch that has already ended. A trailing '!' on the backend marks graphics evidence.
	void LeaveUnfinished(const std::wstring& client, const std::wstring& drivers, const std::wstring& backend)
	{
		const std::wstring data = backend + L"|" + drivers;
		RegSetKeyValueW(HKEY_CURRENT_USER, recoveryKey, (L"startup-pending|" + client + L"|1:1").c_str(), REG_SZ,
			data.c_str(), static_cast<DWORD>((data.size() + 1) * sizeof(wchar_t)));
	}

	bool CheckStartupFallback()
	{
		const std::wstring client = L"fallback-client";
		const std::wstring drivers = Drivers(client);
		WindowsGraphicsRecovery launch;
		launch.Open(client);
		std::wstring unfinished;
		auto take = [&]() { unfinished.clear(); return launch.TakeStartupFallback(unfinished); };

		// One unfinished launch keeps the renderer; the second one in a row steps down.
		LeaveUnfinished(client, drivers, L"D3D11");
		bool passed = take().empty() && unfinished == L"D3D11";
		LeaveUnfinished(client, drivers, L"D3D11");
		passed = passed && take() == L"OpenGL" && unfinished == L"D3D11";
		passed = passed && take() == L"OpenGL" && unfinished.empty();

		// Reaching the world resets the count, so isolated failures never accumulate.
		LeaveUnfinished(client, drivers, L"OpenGL");
		passed = passed && take() == L"OpenGL";
		launch.FinishStartup(true, L"OpenGL");
		LeaveUnfinished(client, drivers, L"OpenGL");
		passed = passed && take() == L"OpenGL";

		// After five good launches the default is retried once. A failed retry doubles the wait.
		for (int i = 0; i < 4; ++i)
			launch.FinishStartup(true, L"OpenGL");
		passed = passed && take().empty();
		LeaveUnfinished(client, drivers, L"D3D11");
		passed = passed && take() == L"OpenGL";
		for (int i = 0; i < 9; ++i)
			launch.FinishStartup(true, L"OpenGL");
		passed = passed && take() == L"OpenGL";
		launch.FinishStartup(true, L"OpenGL");
		passed = passed && take().empty();
		launch.FinishStartup(true, L"D3D11");
		passed = passed && take().empty();

		// Graphics evidence steps down at once.
		LeaveUnfinished(client, drivers, L"D3D12!");
		passed = passed && take() == L"D3D11" && unfinished == L"D3D12";
		launch.FinishStartup(true, L"D3D11");

		// Two device losses in the world step down on the next launch.
		launch.RecordGraphicsFault(L"D3D11", "test device loss");
		passed = passed && take() == L"D3D11";
		launch.RecordGraphicsFault(L"D3D11", "test device loss");
		passed = passed && take() == L"OpenGL";

		// A driver update starts over.
		const std::wstring stale = L"OpenGL:0:5|previous driver";
		RegSetKeyValueW(HKEY_CURRENT_USER, recoveryKey, (L"startup-fallback|" + client).c_str(), REG_SZ,
			stale.c_str(), static_cast<DWORD>((stale.size() + 1) * sizeof(wchar_t)));
		return passed && !drivers.empty() && take().empty();
	}

	bool CheckRecovery(const std::filesystem::path& directory)
	{
		using Startup = WindowsGraphicsRecovery::Startup;
		const auto log = directory / L"log.txt";
		const auto original = SetUnhandledExceptionFilter(HostFilter);
		WindowsGraphicsRecovery clean;
		clean.Open(L"clean-exit");
		clean.WatchForCrash(log.wstring(), L"D3D12");
		clean.StopWatching();
		bool passed = clean.TakeAutomaticStartup() == Startup::Default && SetUnhandledExceptionFilter(HostFilter) == HostFilter;

		WindowsGraphicsRecovery session;
		session.Open(L"test-client");
		std::ofstream(log) << "original: entering world\n";
		session.WatchForCrash(log.wstring(), L"D3D12");
		passed = passed && NotifyHost(EXCEPTION_BREAKPOINT) && forwarded == 1 && session.TakeAutomaticStartup() == Startup::Default;
		passed = passed && NotifyHost(EXCEPTION_ACCESS_VIOLATION) && forwarded == 2;
		session.StopWatching();

		WindowsGraphicsRecovery nextLaunch, simultaneous, otherClient;
		nextLaunch.Open(L"test-client");
		simultaneous.Open(L"test-client");
		otherClient.Open(L"other-client");
		auto second = std::async(std::launch::async, [&] { return simultaneous.TakeAutomaticStartup(); });
		const auto firstAction = nextLaunch.TakeAutomaticStartup();
		const auto secondAction = second.get();
		passed = passed && ((firstAction == Startup::Trial && secondAction == Startup::Default) ||
			(firstAction == Startup::Default && secondAction == Startup::Trial));
		passed = passed && otherClient.TakeAutomaticStartup() == Startup::Default;

		std::ofstream(log) << "trial: entering world\n";
		auto& trial = firstAction == Startup::Trial ? nextLaunch : simultaneous;
		trial.WatchForCrash(log.wstring(), L"D3D11", true);
		passed = passed && NotifyHost(EXCEPTION_ACCESS_VIOLATION) && forwarded == 3;
		trial.StopWatching();
		passed = passed && session.TakeAutomaticStartup() == Startup::Default;
		bool originalSaved = false, trialSaved = false;
		for (const auto& entry : std::filesystem::directory_iterator(directory))
		{
			if (entry.path() == log)
				continue;
			std::ifstream file(entry.path());
			std::string contents{std::istreambuf_iterator<char>(file), {}};
			if (contents.find("0xC0000005") == std::string::npos)
				continue;
			originalSaved |= contents.find("original: entering world") != std::string::npos;
			trialSaved |= contents.find("trial: entering world") != std::string::npos && contents.find("trial=1") != std::string::npos;
		}
		passed = passed && originalSaved && trialSaved;
		session.WatchForCrash(log.wstring(), L"Vulkan");
		passed = passed && NotifyHost(EXCEPTION_ACCESS_VIOLATION) && session.TakeAutomaticStartup() == Startup::Default;
		session.StopWatching();

		session.RememberDeviceLoss();
		passed = passed && nextLaunch.TakeAutomaticStartup() == Startup::ConfirmedDeviceLoss &&
			simultaneous.TakeAutomaticStartup() == Startup::ConfirmedDeviceLoss;
		const wchar_t oldDriver[] = L"previous driver";
		const auto changed = RegSetKeyValueW(HKEY_CURRENT_USER, L"Software\\ParaEngine\\GraphicsRecovery", L"device-lost|test-client",
			REG_SZ, oldDriver, sizeof(oldDriver));
		passed = passed && CheckSuccessfulTrial(log);
		passed = (SetUnhandledExceptionFilter(original) == HostFilter) && passed;
		return passed && changed == ERROR_SUCCESS && nextLaunch.TakeAutomaticStartup() == Startup::Default;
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
	const auto directory = std::filesystem::temp_directory_path() /
		(L"ParaEngine-recovery-" + std::to_wstring(GetCurrentProcessId()) + L"-" + std::to_wstring(GetTickCount64()));
	const bool created = std::filesystem::create_directory(directory);
	const bool passed = redirected && created && CheckRecovery(directory) && CheckStartupFallback();
	if (created)
		std::filesystem::remove_all(directory);
	RegOverridePredefKey(HKEY_CURRENT_USER, nullptr);
	RegCloseKey(isolated);
	RegDeleteTreeW(HKEY_CURRENT_USER, path.c_str());
	std::puts(passed ? "Windows graphics recovery passed" : "Windows graphics recovery failed");
	return passed ? 0 : 1;
}
