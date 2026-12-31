#include "WindowsGraphicsRecovery.h"
#include <chrono>
#include <csignal>
#include <cstdlib>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <future>
#include <iterator>

using ParaEngine::WindowsGraphicsRecovery;

namespace
{
	int forwarded = 0;

	bool CheckScreenReset()
	{
		using Reset = WindowsGraphicsRecovery::ScreenReset;
		using Action = Reset::Action;
		using namespace std::chrono_literals;
		Reset reset;
		const auto now = Reset::Clock::time_point{};
		if (reset.Failed(false, now) != Action::Retry || reset.Failed(false, now) != Action::Retry ||
			reset.Failed(false, now) != Action::RestoreWindow)
			return false;
		// A switch to windowed mode gets a fresh retry budget.
		reset = {};
		if (reset.Failed(true, now) != Action::Retry || reset.Failed(true, now) != Action::Retry ||
			reset.Failed(true, now) != Action::Suspend || reset.RetryDue(now + 999ms) ||
			!reset.RetryDue(now + 1s) || reset.Failed(true, now + 1s) != Action::Suspend ||
			reset.RetryDue(now + 1999ms) || !reset.RetryDue(now + 2s))
			return false;
		reset = {};
		return !reset.Suspended() && !reset.RetryDue(now + 10s) && reset.Failed(false, now) == Action::Retry;
	}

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
		if (!crashed || earlyExit.TakeAutomaticStartup(L"OpenGL") != Startup::Default ||
			earlyExit.IsRunningTrial() || earlyExit.TakeAutomaticStartup() != Startup::Trial ||
			retry.TakeAutomaticStartup() != Startup::Default || retry.FinishCleanTrial(true) ||
			!earlyExit.FinishCleanTrial(false) || retry.TakeAutomaticStartup() != Startup::Trial ||
			!retry.FinishCleanTrial(true))
			return false;

		nextLaunch.Open(client);
		if (nextLaunch.TakeAutomaticStartup(L"OpenGL") != Startup::Default ||
			nextLaunch.TakeAutomaticStartup() != Startup::SuccessfulTrial ||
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

	bool CheckSoftwareWarning()
	{
		WindowsGraphicsRecovery first, second, next;
		first.Open(L"first-client");
		second.Open(L"second-client");
		auto concurrent = std::async(std::launch::async, [&] { return second.TakeSoftwareWarning(L"Adapter A"); });
		const bool warned = first.TakeSoftwareWarning(L"Adapter A");
		if (warned == concurrent.get())
			return false;

		// A launch without automatic recovery still shares the user's warning history.
		if (next.TakeSoftwareWarning(L"adapter a") || !next.TakeSoftwareWarning(L"Adapter B"))
			return false;
		next.Open(L"first-client");
		return !next.TakeSoftwareWarning(L"Adapter B") && !next.TakeSoftwareWarning(L"Adapter A") &&
			next.TakeAutomaticStartup() == WindowsGraphicsRecovery::Startup::Default;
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

	bool CheckChainedLoss()
	{
		using Startup = WindowsGraphicsRecovery::Startup;
		const std::wstring client = L"chained-loss";
		const auto drivers = Drivers(client);
		WindowsGraphicsRecovery launch;
		launch.Open(client);
		launch.RememberDeviceLoss();
		std::wstring unfinished;
		auto take = [&]() { return launch.TakeStartupFallback(unfinished); };
		if (launch.TakeAutomaticStartup(take()) != Startup::ConfirmedDeviceLoss ||
			launch.RecordGraphicsFault(L"D3D11", "first D3D11 loss") ||
			launch.TakeAutomaticStartup(take()) != Startup::ConfirmedDeviceLoss)
			return false;

		// The original D3D12 process may have died before it reached the world.
		// A second failed D3D11 process must still advance to OpenGL.
		LeaveUnfinished(client, drivers, L"D3D12");
		if (!launch.RecordGraphicsFault(L"D3D11", "second D3D11 loss") ||
			take() != L"OpenGL" || unfinished != L"D3D11")
			return false;
		for (int i = 0; i < 5; ++i)
		{
			const auto fallback = take();
			if (fallback != L"OpenGL" || !unfinished.empty() ||
				launch.TakeAutomaticStartup(fallback) != Startup::Default || launch.IsRunningTrial())
				return false;
			launch.BeginStartup(L"OpenGL");
			launch.FinishStartup(true, L"OpenGL");
		}
		// Driver identity is unchanged, so retry D3D11 rather than D3D12.
		if (!take().empty() || launch.TakeAutomaticStartup() != Startup::ConfirmedDeviceLoss)
			return false;
		LeaveUnfinished(client, drivers, L"D3D11");
		if (take() != L"OpenGL" || launch.TakeAutomaticStartup(take()) != Startup::Default)
			return false;

		// Repeated failed starts of the strict D3D11 mode also take precedence
		// over the persistent D3D12 removal record.
		const std::wstring failedClient = L"failed-compat-startup";
		WindowsGraphicsRecovery failed;
		failed.Open(failedClient);
		failed.RememberDeviceLoss();
		LeaveUnfinished(failedClient, drivers, L"D3D11");
		if (failed.TakeAutomaticStartup(failed.TakeStartupFallback(unfinished)) != Startup::ConfirmedDeviceLoss)
			return false;
		LeaveUnfinished(failedClient, drivers, L"D3D11");
		const auto fallback = failed.TakeStartupFallback(unfinished);
		return fallback == L"OpenGL" && failed.TakeAutomaticStartup(fallback) == Startup::Default;
	}

	bool CheckRestart()
	{
		using Restart = WindowsGraphicsRecovery::Restart;
		DWORD pid;
		unsigned long long created;
		if (!Restart::ParseParent("321:134115060123456789", pid, created) ||
			pid != 321 || created != 134115060123456789ULL)
			return false;
		for (const char* invalid : {"", "1", "1:", "0:1", "1:0", "01:1", "1:01", "-1:2", "1:+2",
			"1:2x", "1:2:3", "4294967296:1", "1:18446744073709551616"})
		{
			if (Restart::ParseParent(invalid, pid, created))
				return false;
		}
		const std::wstring exe = L"C:\\My Game\\ParaEngineClient.exe";
		const std::wstring prefix = L"\"" + exe + L"\" --renderer=";
		const std::wstring world = L"mc=\"true\" world=\"\u4e16\u754c 1; graphicsrestart=0, --renderer=vulkan\""
			L" login=\"a,b c\" paracraft://cmd/loadworld/530";
		const std::wstring parent = L" graphicsrecoveryparent=321:134115060123456789";
		Restart restart;
		auto command = [&](const std::wstring& args) {
			return restart.Command(exe, args, 321, 134115060123456789ULL);
		};
		restart.Read("0", "");
		if (!restart.Schedule(false, false) ||
			command(L"--renderer=d3d12 --d3d12-warp\t" + world + L" renderer=auto;-renderer=vulkan"
				L" graphicsrestart=0,graphicsrecoveryparent=1:2 --d3d11-warp") !=
				prefix + L"d3d11 " + world + L" graphicsrecovery=d3d11" + parent ||
			!restart.Command(exe, world, 0, 1).empty() || !restart.Command(exe, world, 1, 0).empty())
			return false;
		restart.Read("0", "d3d11");
		if (restart.Schedule(false, false) || !restart.Schedule(true, false) ||
			command(L"\"--renderer=d3d11\" graphicsrecovery=d3d11 " + world) !=
				prefix + L"d3d11 " + world + L" graphicsrestart=1 graphicsrecovery=d3d11" + parent)
			return false;
		restart.Read("1", "d3d11");
		if (!restart.Schedule(true, true) ||
			command(world + L" graphicsrestart=1 graphicsrecovery=d3d11 graphicsrecoveryparent=123:456") !=
				prefix + L"opengl " + world + L" graphicsrestart=2 graphicsrecovery=opengl" + parent)
			return false;
		restart.Read("1", "");
		if (!restart.Schedule(true, false) || command(L"--d3d11-warp") !=
			prefix + L"d3d11 --d3d11-warp graphicsrestart=2" + parent)
			return false;
		restart.Read("2", "");
		if (restart.Schedule(true, true) || restart.Schedule(false, false))
			return false;
		restart.Read("1", "opengl");
		if (restart.Schedule(true, false) || restart.Schedule(false, false))
			return false;
		for (const char* invalid : {"", "01", "-1", "2more", "3", "4294967296"})
		{
			restart.Read(invalid, "");
			if (restart.Schedule(true, false) || restart.Schedule(false, false) || !command(world).empty())
				return false;
		}
		restart.Read("0", "unknown");
		return !restart.Schedule(true, false) && !restart.Schedule(false, false);
	}

	std::string OnlyGraphicsLog(const std::filesystem::path& directory)
	{
		std::filesystem::path archive;
		for (const auto& entry : std::filesystem::directory_iterator(directory))
		{
			if (entry.path().filename().wstring().rfind(L"log.txt.graphics-", 0) != 0 || entry.path().extension() != L".log")
				continue;
			if (!archive.empty())
				return {};
			archive = entry.path();
		}
		std::ifstream file(archive);
		return {std::istreambuf_iterator<char>(file), {}};
	}

	void HostAbort(int) {}
	int invalidCalls = 0;
	void HostInvalidParameter(const wchar_t*, const wchar_t*, const wchar_t*, unsigned int, uintptr_t) { ++invalidCalls; }
	void HostPureCall() {}
	DWORD crtException = 0;

	LONG WINAPI CaptureCrtException(EXCEPTION_POINTERS* info)
	{
		if (info && info->ContextRecord && info->ContextRecord->ContextFlags &&
			info->ExceptionRecord && info->ExceptionRecord->ExceptionAddress)
			crtException = info->ExceptionRecord->ExceptionCode;
		return EXCEPTION_EXECUTE_HANDLER;
	}

	bool CheckCrtRecovery(const std::filesystem::path& directory)
	{
		const auto log = directory / L"log.txt";
		const auto oldAbort = std::signal(SIGABRT, HostAbort);
		if (oldAbort == SIG_ERR)
			return false;
		const auto oldInvalid = _set_invalid_parameter_handler(HostInvalidParameter);
		const auto oldPure = _set_purecall_handler(HostPureCall);
		const auto oldFilter = SetUnhandledExceptionFilter(CaptureCrtException);
		WindowsGraphicsRecovery session;
		session.Open(L"crt-client");
		session.WatchForCrash(log.wstring(), L"D3D12");
		session.WatchForCrash(log.wstring(), L"Vulkan");

		// Call the installed callbacks directly. Never abort or invoke undefined behavior.
		const auto onAbort = std::signal(SIGABRT, HostAbort);
		if (onAbort != SIG_ERR)
			std::signal(SIGABRT, onAbort);
		const auto onInvalid = _get_invalid_parameter_handler();
		const auto onPure = _get_purecall_handler();
		bool passed = onAbort != SIG_ERR && onAbort != SIG_IGN && onAbort != SIG_DFL && onAbort != HostAbort &&
			onInvalid && onInvalid != HostInvalidParameter && onPure && onPure != HostPureCall;
		if (!passed)
			std::puts("Missing SIGABRT, invalid parameter or pure call observer");
		auto recorded = [&](const char* marker, auto invoke) {
			std::ofstream(log) << marker;
			crtException = 0;
			invoke();
			const auto archive = OnlyGraphicsLog(directory);
			char code[16];
			std::snprintf(code, sizeof(code), "0x%08lX", crtException);
			return crtException && crtException != EXCEPTION_ACCESS_VIOLATION &&
				archive.find(marker) != std::string::npos && archive.find(code) != std::string::npos;
		};
		passed = passed && recorded("abort callback", [&] { onAbort(SIGABRT); }) &&
			recorded("invalid parameter callback", [&] { onInvalid(nullptr, nullptr, nullptr, 0, 0); }) &&
			recorded("pure call callback", [&] { onPure(); });
		if (passed)
		{
			crtException = 0;
			onInvalid(nullptr, nullptr, nullptr, 0, 0);
			passed = invalidCalls == 2 && !crtException;
			if (!passed) std::puts("Repeated invalid parameter must reach host without another dump");
		}
		session.StopWatching();
		const auto restoredAbort = std::signal(SIGABRT, oldAbort);
		const auto restoredInvalid = _set_invalid_parameter_handler(oldInvalid);
		const auto restoredPure = _set_purecall_handler(oldPure);
		const auto restoredFilter = SetUnhandledExceptionFilter(oldFilter);
		WindowsGraphicsRecovery nextLaunch;
		nextLaunch.Open(L"crt-client");
		return passed && restoredAbort == HostAbort && restoredInvalid == HostInvalidParameter &&
			restoredPure == HostPureCall && restoredFilter == CaptureCrtException &&
			nextLaunch.TakeAutomaticStartup() == WindowsGraphicsRecovery::Startup::Default;
	}

	bool CheckRecovery(const std::filesystem::path& directory)
	{
		using Startup = WindowsGraphicsRecovery::Startup;
		const auto log = directory / L"log.txt";
		// Crash names are reserved at startup, so filename order can differ from write order.
		const auto older = directory / L"log.txt.graphics-200-1-D3D11-hang.log";
		const auto other = directory / L"other.txt.graphics-100-1-D3D11.log";
		std::ofstream(older) << "old";
		std::filesystem::last_write_time(older, std::filesystem::file_time_type::clock::now() - std::chrono::hours(1));
		std::ofstream(directory / L"log.txt.graphics-100-1-D3D11.log") << "latest";
		std::ofstream(other) << "unrelated";
		const auto original = SetUnhandledExceptionFilter(HostFilter);
		WindowsGraphicsRecovery clean;
		clean.Open(L"clean-exit");
		clean.WatchForCrash(log.wstring(), L"D3D12");
		clean.StopWatching();
		bool passed = clean.TakeAutomaticStartup() == Startup::Default && SetUnhandledExceptionFilter(HostFilter) == HostFilter
			&& OnlyGraphicsLog(directory) == "latest";
		clean.ArchiveLog("before logger initialization");
		passed = passed && OnlyGraphicsLog(directory).find("before logger initialization") != std::string::npos;

		WindowsGraphicsRecovery session;
		session.Open(L"test-client");
		std::ofstream(log) << "original: entering world\n";
		session.WatchForCrash(log.wstring(), L"D3D12");
		passed = passed && NotifyHost(EXCEPTION_BREAKPOINT) && forwarded == 1 && session.TakeAutomaticStartup() == Startup::Default;
		passed = passed && OnlyGraphicsLog(directory).find("0x80000003") != std::string::npos;
		passed = passed && NotifyHost(EXCEPTION_ACCESS_VIOLATION) && forwarded == 2;
		const auto crash = OnlyGraphicsLog(directory);
		passed = passed && crash.find("original: entering world") != std::string::npos &&
			crash.find("0xC0000005") != std::string::npos && crash.find("0x80000003") == std::string::npos;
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
		const auto trialCrash = OnlyGraphicsLog(directory);
		passed = passed && trialCrash.find("0xC0000005") != std::string::npos &&
			trialCrash.find("trial: entering world") != std::string::npos && trialCrash.find("trial=1") != std::string::npos;
		session.WatchForCrash(log.wstring(), L"Vulkan");
		session.ReportHang(35, false, true);
		passed = passed && OnlyGraphicsLog(directory).find("Main thread stalled for 35 s") != std::string::npos;
		passed = passed && NotifyHost(EXCEPTION_ACCESS_VIOLATION) && session.TakeAutomaticStartup() == Startup::Default;
		passed = passed && OnlyGraphicsLog(directory).find("0xC0000005") != std::string::npos;
		session.StopWatching();

		session.RememberDeviceLoss();
		passed = passed && OnlyGraphicsLog(directory).find("Confirmed D3D12 device loss") != std::string::npos &&
			std::filesystem::exists(other) && std::filesystem::exists(log);
		passed = passed && nextLaunch.TakeAutomaticStartup() == Startup::ConfirmedDeviceLoss &&
			simultaneous.TakeAutomaticStartup() == Startup::ConfirmedDeviceLoss;
		const wchar_t oldDriver[] = L"previous driver";
		const auto changed = RegSetKeyValueW(HKEY_CURRENT_USER, L"Software\\ParaEngine\\GraphicsRecovery", L"device-lost|test-client",
			REG_SZ, oldDriver, sizeof(oldDriver));
		const auto unrelated = directory / L"log.txt.graphics-notes.log";
		std::ofstream(unrelated) << "not an engine archive";
		passed = passed && CheckSuccessfulTrial(log) && std::filesystem::exists(unrelated);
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
	const bool passed = redirected && created && CheckScreenReset() && CheckRecovery(directory) &&
		std::filesystem::create_directory(directory / L"crt") && CheckCrtRecovery(directory / L"crt") &&
		CheckSoftwareWarning() && CheckStartupFallback() && CheckChainedLoss() && CheckRestart();
	if (created)
		std::filesystem::remove_all(directory);
	RegOverridePredefKey(HKEY_CURRENT_USER, nullptr);
	RegCloseKey(isolated);
	RegDeleteTreeW(HKEY_CURRENT_USER, path.c_str());
	std::puts(passed ? "Windows graphics recovery passed" : "Windows graphics recovery failed");
	return passed ? 0 : 1;
}
