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
	const bool passed = redirected && created && CheckRecovery(directory);
	if (created)
		std::filesystem::remove_all(directory);
	RegOverridePredefKey(HKEY_CURRENT_USER, nullptr);
	RegCloseKey(isolated);
	RegDeleteTreeW(HKEY_CURRENT_USER, path.c_str());
	std::puts(passed ? "Windows graphics recovery passed" : "Windows graphics recovery failed");
	return passed ? 0 : 1;
}
