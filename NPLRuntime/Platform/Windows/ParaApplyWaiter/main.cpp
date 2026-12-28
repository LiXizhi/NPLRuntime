//-----------------------------------------------------------------------------
// Class:	ParaApplyWaiter
// Authors:	hyz, Kimi
// Emails:	LiXizhi@yeah.net
// Company: ParaEngine Co.
// Date:	2026.11.2
// Desc:	Tiny native launcher helper for 430/431 channel force update.
//-----------------------------------------------------------------------------
#include <windows.h>
#include <shellapi.h>
#include <tlhelp32.h>
#include <string>
#include <vector>
#include <cstdio>
#include <cstdlib>
#include <cerrno>

namespace ParaApplyWaiter
{
	using std::wstring;

	static void Log(const char* fmt, ...)
	{
		char msg[1024];
		va_list args;
		va_start(args, fmt);
		vsnprintf(msg, sizeof(msg), fmt, args);
		va_end(args);
		SYSTEMTIME st;
		GetLocalTime(&st);
		char line[1200];
		snprintf(line, sizeof(line), "[%04d-%02d-%02d %02d:%02d:%02d] [ParaApplyWaiter] %s\n",
			st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond, msg);
		OutputDebugStringA(line);
		if (FILE* fp = _wfopen(L"auto_update_log.txt", L"ab"))
		{
			fputs(line, fp);
			fclose(fp);
		}
	}

	// Parse complete keys only. Quoted installation paths can contain spaces
	// and text such as "waitPid=" that is not a separate argument.
	struct Parameters
	{
		explicit Parameters(const wchar_t* command)
		{
			int count = 0;
			if (auto argv = CommandLineToArgvW(command, &count))
			{
				for (int i = 1; i < count; ++i)
					values.emplace_back(argv[i]);
				LocalFree(argv);
			}
		}

		wstring Get(const wchar_t* key, const wchar_t* fallback = L"") const
		{
			const size_t length = wcslen(key);
			for (const auto& arg : values)
				if (arg.size() > length && arg[length] == L'=' && !_wcsnicmp(arg.c_str(), key, length))
					return arg.substr(length + 1);
			return fallback;
		}

		bool Number(const wchar_t* key, const wchar_t* fallback, DWORD& result) const
		{
			const auto value = Get(key, fallback);
			if (value.empty() || value.find_first_not_of(L"0123456789") != wstring::npos)
				return false;
			errno = 0;
			result = wcstoul(value.c_str(), nullptr, 10);
			return errno != ERANGE;
		}

		std::vector<wstring> values;
	};

	static wstring FullPath(const wstring& name)
	{
		if (name.empty()) return {};
		std::vector<wchar_t> path(32768);
		const DWORD n = GetFullPathNameW(name.c_str(), (DWORD)path.size(), path.data(), nullptr);
		return n && n < path.size() ? wstring(path.data(), n) : wstring();
	}

	// A launch via an 8.3 path and a running client can name the same tree
	// differently. Compare long names whenever the filesystem exposes them.
	static wstring LongPath(const wstring& path)
	{
		std::vector<wchar_t> buffer(32768);
		const DWORD n = GetLongPathNameW(path.c_str(), buffer.data(), (DWORD)buffer.size());
		return n && n < buffer.size() ? wstring(buffer.data(), n) : path;
	}

	static bool WaitForProcessExit(DWORD pid, DWORD timeoutSec)
	{
		if (!pid) return true;
		HANDLE process = OpenProcess(SYNCHRONIZE, FALSE, pid);
		if (!process)
		{
			const DWORD error = GetLastError();
			// An inaccessible process may still be saving a world.
			Log("OpenProcess(%lu) failed err=%lu", pid, error);
			return error == ERROR_INVALID_PARAMETER;
		}
		Log("waiting for game process %lu to exit (timeout %lus)...", pid, timeoutSec);
		const DWORD result = WaitForSingleObject(process, timeoutSec ? timeoutSec * 1000 : INFINITE);
		CloseHandle(process);
		if (result != WAIT_OBJECT_0)
			Log("wait failed or timed out, leaving update pending (result=%lu)", result);
		return result == WAIT_OBJECT_0;
	}

	// A second client may have unsaved edits. Do not kill it or recursively
	// change attributes on the installation, user worlds or linked directories.
	static bool InstallationBusy(const wstring& root, DWORD excludePid)
	{
		HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
		if (snap == INVALID_HANDLE_VALUE) return true;
		PROCESSENTRY32W entry = {};
		entry.dwSize = sizeof(entry);
		bool busy = false;
		for (BOOL ok = Process32FirstW(snap, &entry); ok; ok = Process32NextW(snap, &entry))
		{
			if (entry.th32ProcessID == excludePid || (_wcsicmp(entry.szExeFile, L"ParaEngineClient.exe")
				&& _wcsicmp(entry.szExeFile, L"ParaCraft.mem.exe")))
				continue;
			HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, entry.th32ProcessID);
			if (!process) continue;
			std::vector<wchar_t> path(32768);
			DWORD size = (DWORD)path.size();
			busy = QueryFullProcessImageNameW(process, 0, path.data(), &size)
				&& !_wcsnicmp(LongPath(path.data()).c_str(), root.c_str(), root.size());
			CloseHandle(process);
			if (busy) break;
		}
		CloseHandle(snap);
		return busy;
	}

	static bool ReadText(const wstring& path, wstring& value)
	{
		// Windows limits the UTF-16 command line to 32767 characters.
		HANDLE file = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_DELETE,
			nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
		if (file == INVALID_HANDLE_VALUE) return false;
		LARGE_INTEGER length;
		DWORD read = 0;
		bool ok = GetFileSizeEx(file, &length) && length.QuadPart > 0 && length.QuadPart <= 32767 * 4;
		std::string bytes(ok ? (size_t)length.QuadPart : 0, 0);
		ok = ok && ReadFile(file, bytes.data(), (DWORD)bytes.size(), &read, nullptr) && read == bytes.size();
		CloseHandle(file);
		if (!ok || bytes.find('\0') != std::string::npos) return false;
		// New NPL commands use UTF-8. Older clients also emit the system code page.
		value.resize(bytes.size());
		int n = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, bytes.data(), read, value.data(), (int)value.size());
		if (!n)
			n = MultiByteToWideChar(CP_ACP, MB_ERR_INVALID_CHARS, bytes.data(), read, value.data(), (int)value.size());
		if (!n) return false;
		value.resize(n);
		value.erase(0, value.find_first_not_of(L"\ufeff \t\r\n"));
		value.erase(value.find_last_not_of(L" \t\r\n") + 1);
		return !value.empty() && value.find_first_of(L"\r\n") == wstring::npos;
	}

	struct Handoff
	{
		wstring command, version;
		BY_HANDLE_FILE_INFORMATION manifest = {};

		bool Read(const wstring& cmdFile)
		{
			if (!ReadText(cmdFile, command)) return false;
			const Parameters args((L"launcher " + command).c_str());
			const auto directory = cmdFile.substr(0, cmdFile.find_last_of(L"\\/") + 1);
			const auto list = FullPath(args.Get(L"applyManifestFile"));
			const auto ver = FullPath(args.Get(L"applyVerFile"));
			if (_wcsicmp(list.c_str(), (directory + L"430apply.manifest").c_str())
				|| _wcsicmp(ver.c_str(), (directory + L"430applyVer.txt").c_str())
				|| !ReadText(ver, version) || version.compare(0, 4, L"ver=") != 0 || version.size() <= 4)
				return false;

			// Match the installation named by NPL, not the bitness of this
			// helper. A Win32 launcher can manage an x64 installation.
			const auto arch = args.Get(L"updateArchitecture");
			const auto cache = args.Get(L"430storagePath");
			if (!arch.empty() || !cache.empty())
			{
				if ((arch != L"x86" && arch != L"x64") || cache != L"caches/" + arch + L"/"
					|| args.Get(L"updateAppId").empty()
					|| _wcsicmp(list.c_str(), FullPath(cache + L"430apply.manifest").c_str()))
					return false;
			}
			else if (!_wcsicmp(list.c_str(), FullPath(L"caches/x86/430apply.manifest").c_str())
				|| !_wcsicmp(list.c_str(), FullPath(L"caches/x64/430apply.manifest").c_str()))
				return false;

			HANDLE file = CreateFileW(list.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_DELETE,
				nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
			if (file == INVALID_HANDLE_VALUE) return false;
			bool ok = GetFileInformationByHandle(file, &manifest) && (manifest.nFileSizeLow || manifest.nFileSizeHigh);
			CloseHandle(file);
			return ok;
		}

		bool Matches(const Handoff& next) const
		{
			return command == next.command && version == next.version
				&& manifest.dwVolumeSerialNumber == next.manifest.dwVolumeSerialNumber
				&& manifest.nFileIndexHigh == next.manifest.nFileIndexHigh
				&& manifest.nFileIndexLow == next.manifest.nFileIndexLow
				&& manifest.nFileSizeHigh == next.manifest.nFileSizeHigh
				&& manifest.nFileSizeLow == next.manifest.nFileSizeLow
				&& CompareFileTime(&manifest.ftLastWriteTime, &next.manifest.ftLastWriteTime) == 0;
		}
	};
}

int WINAPI wWinMain(HINSTANCE, HINSTANCE, LPWSTR, int)
{
	using namespace ParaApplyWaiter;
	const Parameters options(GetCommandLineW());
	std::vector<wchar_t> module(32768);
	DWORD n = GetModuleFileNameW(nullptr, module.data(), (DWORD)module.size());
	if (!n || n >= module.size()) return 1;
	const wstring exe(module.data(), n);
	const auto dir = exe.substr(0, exe.find_last_of(L"\\/") + 1);
	if (!SetCurrentDirectoryW(dir.c_str())) return 1;
	auto root = FullPath(options.Get(L"rootDir", L"."));
	if (root.empty() || !SetCurrentDirectoryW(root.c_str())) return 1;
	root = LongPath(root);
	if (root.back() != L'\\') root.push_back(L'\\');

	DWORD pid, timeoutSec, exclude;
	if (!options.Number(L"waitPid", L"0", pid) || !options.Number(L"waitTimeoutSec", L"180", timeoutSec)
		|| timeoutSec >= INFINITE / 1000 || !options.Number(L"excludePid", L"0", exclude))
		return 1;
	if (!_wcsicmp(options.Get(L"cleanMode").c_str(), L"true"))
		return InstallationBusy(root, exclude) ? 1 : 0;

	const auto launcher = FullPath(options.Get(L"launcherExe", L"ParaCraft.exe"));
	const auto cmdFile = FullPath(options.Get(L"cmdFile", L"caches/430applyCmd.txt"));
	Handoff initial, current;
	if (launcher.empty() || !initial.Read(cmdFile))
	{
		Log("missing or invalid update command, manifest or version");
		return 1;
	}
	if (!WaitForProcessExit(pid, timeoutSec)) return 1;
	if (InstallationBusy(root, 0))
	{
		Log("another client is running in this installation, leaving update pending");
		// Ask the user to save work in the other window, close it and restart.
		if (!GetEnvironmentVariableW(L"PARAENGINE_NO_CRASH_DIALOG", nullptr, 0))
			MessageBoxW(nullptr, L"\u8fd8\u6709\u5176\u4ed6\u7a97\u53e3\u6b63\u5728\u4f7f\u7528\u8fd9\u4e2a\u5b89\u88c5\u76ee\u5f55\u3002"
				L"\u8bf7\u4fdd\u5b58\u4f5c\u54c1\u5e76\u5173\u95ed\u5176\u4ed6\u7a97\u53e3\uff0c\u518d\u91cd\u65b0\u542f\u52a8\u8f6f\u4ef6\u5b8c\u6210\u66f4\u65b0\u3002",
				L"\u8f6f\u4ef6\u66f4\u65b0", MB_OK | MB_ICONINFORMATION);
		return 1;
	}
	// A separate check may withdraw the package or publish a new batch while
	// this process waits. Never apply the new batch on behalf of an old one.
	if (!current.Read(cmdFile) || !initial.Matches(current))
	{
		Log("update changed or was withdrawn while waiting");
		return 1;
	}

	wstring command = L"\"" + launcher + L"\" " + current.command;
	STARTUPINFOW si = {};
	si.cb = sizeof(si);
	PROCESS_INFORMATION pi = {};
	if (!CreateProcessW(launcher.c_str(), command.data(), nullptr, nullptr, FALSE, 0, nullptr, root.c_str(), &si, &pi))
	{
		const DWORD error = GetLastError();
		Log("CreateProcess failed err=%lu", error);
		if (!GetEnvironmentVariableW(L"PARAENGINE_NO_CRASH_DIALOG", nullptr, 0))
		{
			wstring message = L"Failed to start " + launcher + L" (error " + std::to_wstring(error)
				+ L"). Please restart the application.";
			MessageBoxW(nullptr, message.c_str(), L"ParaCraft Update", MB_OK | MB_ICONERROR);
		}
		return 2;
	}
	CloseHandle(pi.hProcess);
	CloseHandle(pi.hThread);
	Log("launcher started, waiter exits");
	return 0;
}
