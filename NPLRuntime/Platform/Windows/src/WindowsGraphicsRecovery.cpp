#include "WindowsGraphicsRecovery.h"
#include <setupapi.h>
#include <cfgmgr32.h>
#include <initguid.h>
#include <devguid.h>
#include <devpkey.h>
#include <dbghelp.h>
#include <algorithm>
#include <atomic>
#include <charconv>
#include <csignal>
#include <cstdint>
#include <cstdlib>
#include <cstdio>
#include <cstring>
#include <cwchar>
#include <cwctype>
#include <utility>
#include <vector>

#ifdef _MSC_VER
#pragma comment(lib, "Dbghelp.lib")
#endif

namespace ParaEngine
{
	namespace
	{
		SRWLOCK filterLock = SRWLOCK_INIT;
		WindowsGraphicsRecovery* watchedClient = nullptr;
		std::atomic<LPTOP_LEVEL_EXCEPTION_FILTER> previousFilter{nullptr};
		std::atomic<bool> crashDumpWritten{false};

		using AbortHandler = void (__cdecl*)(int);
		std::atomic<AbortHandler> previousAbort{nullptr};
		std::atomic<_invalid_parameter_handler> previousInvalid{nullptr};
		std::atomic<_purecall_handler> previousPureCall{nullptr};
		std::atomic_flag reportingCrtFailure = ATOMIC_FLAG_INIT;
		std::atomic_flag invalidParameterReported = ATOMIC_FLAG_INIT;

		template<LPTOP_LEVEL_EXCEPTION_FILTER Filter>
		struct CrtHandlers
		{
			static void Report(DWORD code)
			{
				// A fault in diagnostic code must not recursively start another dump.
				if (reportingCrtFailure.test_and_set())
					return;
				CONTEXT context = {};
				RtlCaptureContext(&context);
				EXCEPTION_RECORD record = {};
				record.ExceptionCode = code;
#if defined(_M_IX86)
				record.ExceptionAddress = reinterpret_cast<void*>(context.Eip);
#elif defined(_M_X64)
				record.ExceptionAddress = reinterpret_cast<void*>(context.Rip);
#else
				record.ExceptionAddress = reinterpret_cast<void*>(context.Pc);
#endif
				EXCEPTION_POINTERS info = { &record, &context };
				Filter(&info);
				reportingCrtFailure.clear();
			}

			static void __cdecl Abort(int signal)
			{
				const auto next = previousAbort.load();
				Report(STATUS_FATAL_APP_EXIT);
				if (next && next != SIG_IGN && next != SIG_ERR && next != Abort)
					next(signal);
			}

			static void __cdecl InvalidParameter(const wchar_t* expression, const wchar_t* function,
				const wchar_t* file, unsigned line, uintptr_t reserved)
			{
				const auto next = previousInvalid.load();
				// Recoverable errors can recur every frame. Keep fatal reports independent.
				if (!invalidParameterReported.test_and_set())
					Report(STATUS_INVALID_CRUNTIME_PARAMETER);
				if (next && next != InvalidParameter)
					next(expression, function, file, line, reserved);
			}

			static void __cdecl PureCall()
			{
				const auto next = previousPureCall.load();
				Report(STATUS_ASSERTION_FAILURE);
				if (next && next != PureCall)
					next();
			}
		};

		// Good launches on a fallback renderer before the default one is tried again. Doubles after each failed retry.
		const unsigned retryAfterLaunches = 5;
		const unsigned maxRetryAfterLaunches = 40;
		const size_t keptDumps = 5;

		constexpr wchar_t recoveryKey[] = L"Software\\ParaEngine\\GraphicsRecovery";

		// A fixed-length registry subkey lets independent launches atomically claim one trial or warning.
		std::wstring DriverClaimId(std::wstring identity, const std::wstring& drivers)
		{
			CharUpperBuffW(identity.data(), static_cast<DWORD>(identity.size()));
			identity.push_back(L'\0');
			identity += drivers;
			uint64_t hash = 14695981039346656037ULL;
			for (wchar_t ch : identity)
				hash = (hash ^ static_cast<uint16_t>(ch)) * 1099511628211ULL;
			return std::to_wstring(hash);
		}

		std::wstring DisplayDriverIdentity()
		{
			HDEVINFO devices = SetupDiGetClassDevsW(&GUID_DEVCLASS_DISPLAY, nullptr, nullptr, DIGCF_PRESENT);
			if (devices == INVALID_HANDLE_VALUE)
				return {};
			std::vector<std::wstring> adapters;
			SP_DEVINFO_DATA device = { sizeof(device) };
			for (DWORD i = 0; SetupDiEnumDeviceInfo(devices, i, &device); ++i)
			{
				wchar_t id[MAX_DEVICE_ID_LEN] = {};
				if (!SetupDiGetDeviceInstanceIdW(devices, &device, id, _countof(id), nullptr))
					continue;
				wchar_t version[128] = {};
				DEVPROPTYPE type;
				if (SetupDiGetDevicePropertyW(devices, &device, &DEVPKEY_Device_DriverVersion, &type,
					reinterpret_cast<BYTE*>(version), sizeof(version), nullptr, 0) && type == DEVPROP_TYPE_STRING)
					adapters.push_back(std::wstring(id) + L":" + version);
			}
			SetupDiDestroyDeviceInfoList(devices);
			std::sort(adapters.begin(), adapters.end());
			std::wstring identity;
			for (const auto& adapter : adapters)
				identity += adapter + L"\n";
			return identity;
		}

		unsigned long long ProcessCreationTime(HANDLE process)
		{
			FILETIME created, exited, kernel, user;
			if (!GetProcessTimes(process, &created, &exited, &kernel, &user))
				return 0;
			return (static_cast<unsigned long long>(created.dwHighDateTime) << 32) | created.dwLowDateTime;
		}

		bool IsProcessRunning(unsigned long pid, unsigned long long created)
		{
			HANDLE process = OpenProcess(SYNCHRONIZE | PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
			if (!process)
				return false;
			const bool running = ProcessCreationTime(process) == created && WaitForSingleObject(process, 0) == WAIT_TIMEOUT;
			CloseHandle(process);
			return running;
		}

		// "<backend>:<a>:<b>" as stored before the driver identity.
		struct Record
		{
			std::wstring backend;
			unsigned a = 0;
			unsigned b = 0;
		};

		Record ParseRecord(const std::wstring& payload)
		{
			Record record;
			const size_t first = payload.find(L':');
			record.backend = payload.substr(0, first);
			if (first != std::wstring::npos)
			{
				record.a = static_cast<unsigned>(wcstoul(payload.c_str() + first + 1, nullptr, 10));
				const size_t second = payload.find(L':', first + 1);
				if (second != std::wstring::npos)
					record.b = static_cast<unsigned>(wcstoul(payload.c_str() + second + 1, nullptr, 10));
			}
			return record;
		}

		std::wstring StepDown(const std::wstring& backend)
		{
			if (backend == L"D3D11")
				return L"OpenGL";
			if (backend == L"OpenGL")
				return {};
			return L"D3D11";
		}

		std::string Narrow(const std::wstring& text)
		{
			std::string result;
			for (wchar_t ch : text)
				result.push_back(ch == L'\n' ? ';' : (ch < 0x80 ? static_cast<char>(ch) : '?'));
			return result;
		}

		// Display drivers and the system graphics runtimes they are loaded through.
		bool IsGraphicsModule(const wchar_t* name)
		{
			static const wchar_t* const prefixes[] = {
				L"nvwgf2um", L"nvd3dum", L"nvoglv", L"nvldumd", L"nvgpucomp", L"nvlddmkm",
				L"atidxx", L"atiumd", L"aticfx", L"atioglxx", L"atio6axx", L"amdxx", L"amdvlk", L"amdihk",
				L"igd10", L"igd11", L"igd12", L"igdumd", L"igdusc", L"igdgmm", L"igc32", L"igc64", L"ig4icd", L"ig7icd",
				L"ig75icd", L"ig8icd", L"ig9icd", L"ig11icd", L"igxelpicd", L"igvk",
				L"d3d11.dll", L"d3d12", L"d3d10warp", L"dxgi.dll", L"d3d9.dll", L"opengl32.dll", L"vulkan-1.dll",
			};
			for (const wchar_t* prefix : prefixes)
			{
				size_t i = 0;
				while (prefix[i] && name[i] && std::towlower(name[i]) == prefix[i])
					++i;
				if (!prefix[i])
					return true;
			}
			return false;
		}

		struct DumpJob
		{
			HANDLE file;
			MINIDUMP_EXCEPTION_INFORMATION exception;
			bool hasException;
			BOOL result;
		};

		DWORD WINAPI DumpThread(LPVOID parameter)
		{
			auto* job = static_cast<DumpJob*>(parameter);
			const auto type = static_cast<MINIDUMP_TYPE>(MiniDumpWithThreadInfo | MiniDumpWithUnloadedModules |
				MiniDumpWithIndirectlyReferencedMemory);
			job->result = MiniDumpWriteDump(GetCurrentProcess(), GetCurrentProcessId(), job->file, type,
				job->hasException ? &job->exception : nullptr, nullptr, nullptr);
			return 0;
		}

		void KeepNewest(const std::wstring& directory, const std::wstring& pattern, size_t count)
		{
			std::vector<std::pair<ULONGLONG, std::wstring>> files;
			WIN32_FIND_DATAW data;
			HANDLE find = FindFirstFileW((directory + pattern).c_str(), &data);
			if (find == INVALID_HANDLE_VALUE)
				return;
			do
			{
				if (!(data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY))
					files.emplace_back((static_cast<ULONGLONG>(data.ftLastWriteTime.dwHighDateTime) << 32) | data.ftLastWriteTime.dwLowDateTime,
						data.cFileName);
			} while (FindNextFileW(find, &data));
			FindClose(find);
			if (files.size() <= count)
				return;
			std::sort(files.begin(), files.end(), [](const auto& a, const auto& b) { return a.first > b.first; });
			for (size_t i = count; i < files.size(); ++i)
				DeleteFileW((directory + files[i].second).c_str());
		}

		// The uploader needs the timestamp, PID and backend in the name. Keep one
		// snapshot by write time without allocating on the exception filter path.
		void KeepLatestGraphicsLog(const std::wstring& logFile, const wchar_t* written = nullptr)
		{
			wchar_t path[MAX_PATH * 2];
			if (logFile.empty() || logFile.find_first_of(L"*?") != std::wstring::npos ||
				_snwprintf_s(path, _TRUNCATE, L"%ls.graphics-*.log", logFile.c_str()) < 0)
				return;
			const size_t base = logFile.find_last_of(L"\\/") + 1;
			const size_t stamp = logFile.size() - base + wcslen(L".graphics-");
			WIN32_FIND_DATAW file, latest = {};
			HANDLE find = FindFirstFileW(path, &file);
			if (find == INVALID_HANDLE_VALUE)
				return;
			do
			{
				if ((file.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) || wcslen(file.cFileName) <= stamp)
					continue;
				const wchar_t* time = file.cFileName + stamp;
				const wchar_t* dash = time + wcsspn(time, L"0123456789");
				if (dash == time || *dash != L'-')
					continue;
				const wchar_t* pid = dash + 1;
				const size_t digits = wcsspn(pid, L"0123456789");
				if (!digits || pid[digits] != L'-')
					continue;

				// A writer knows which file to keep even when timestamps coincide.
				// At startup the most recently modified archive wins.
				if (written && _wcsicmp(file.cFileName, written + base) == 0)
					continue;
				if (!written && (!latest.cFileName[0] || CompareFileTime(&file.ftLastWriteTime, &latest.ftLastWriteTime) > 0))
					std::swap(latest, file);
				if (file.cFileName[0] && wcsncpy_s(path + base, _countof(path) - base, file.cFileName, _TRUNCATE) == 0)
					DeleteFileW(path);
			} while (FindNextFileW(find, &file));
			FindClose(find);
		}
	}

	void WindowsGraphicsRecovery::Restart::Read(std::string_view count, std::string_view recovery)
	{
		mode = recovery.empty() ? Mode::Normal :
			recovery == "d3d11" ? Mode::Compatibility :
			recovery == "opengl" ? Mode::OpenGL : Mode::Invalid;
		// Only 0, 1 and 2 can be emitted by this client. Never turn a corrupt
		// counter into a fresh retry budget via atoi or integer overflow.
		if (count.size() != 1 || count.front() < '0' || count.front() > '2')
			mode = Mode::Invalid;
		retries = mode == Mode::Invalid ? 0 : unsigned(count.front() - '0');
	}

	bool WindowsGraphicsRecovery::Restart::ParseParent(std::string_view value, DWORD& pid, unsigned long long& created)
	{
		if (value.empty() || value.front() == '0') return false;
		const auto end = value.data() + value.size();
		const auto id = std::from_chars(value.data(), end, pid);
		if (id.ec != std::errc{} || id.ptr == end || *id.ptr != ':' || id.ptr + 1 == end || id.ptr[1] == '0')
			return false;
		const auto time = std::from_chars(id.ptr + 1, end, created);
		return time.ec == std::errc{} && time.ptr == end;
	}

	bool WindowsGraphicsRecovery::Restart::Schedule(bool lostD3D11, bool useOpenGL)
	{
		if (mode == Mode::Invalid || mode == Mode::OpenGL)
			return false;
		if (lostD3D11)
		{
			if (retries >= 2)
				return false;
			++retries;
			if (useOpenGL)
				mode = Mode::OpenGL;
		}
		else
		{
			if (mode != Mode::Normal || retries >= 2)
				return false;
			mode = Mode::Compatibility;
		}
		return true;
	}

	std::wstring WindowsGraphicsRecovery::Restart::Command(const std::wstring& exe, std::wstring_view args,
		DWORD parent, unsigned long long creationTime) const
	{
		if (exe.empty() || !parent || !creationTime || mode == Mode::Invalid)
			return {};
		std::wstring cmd = L"\"" + exe + L"\" --renderer=";
		cmd += mode == Mode::OpenGL ? L"opengl" : L"d3d11";
		// RHI uses the first --renderer, NPL uses the last name=value. Replace
		// previous top-level options without re-quoting paths or protocol URLs.
		constexpr std::wstring_view separators = L" \t,;";
		bool first = true;
		for (size_t i = 0; i < args.size(); )
		{
			const size_t delimiter = i;
			i = args.find_first_not_of(separators, i);
			if (i == args.npos) break;
			const size_t start = i;
			bool quoted = false;
			for (; i < args.size(); ++i)
			{
				if (args[i] == L'"') quoted = !quoted;
				if (!quoted && separators.find(args[i]) != separators.npos) break;
			}
			auto token = args.substr(start, i - start);
			if (token.size() >= 2 && token.front() == L'"' && token.back() == L'"')
				token = token.substr(1, token.size() - 2);
			const auto eq = token.find(L'=');
			const auto key = token.substr(0, eq);
			if (eq != token.npos && (key == L"--renderer" || key == L"-renderer" || key == L"renderer"
				|| key == L"graphicsrestart" || key == L"graphicsrecovery" || key == L"graphicsrecoveryparent"))
				continue;
			if (token == L"--d3d12-warp" || token == L"-d3d12-warp" ||
				(mode != Mode::Normal && (token == L"--d3d11-warp" || token == L"-d3d11-warp")))
				continue;
			if (first)
				cmd += L' ';
			else
				cmd += args.substr(delimiter, start - delimiter);
			cmd += args.substr(start, i - start);
			first = false;
		}
		if (retries) cmd += L" graphicsrestart=" + std::to_wstring(retries);
		if (mode == Mode::Compatibility) cmd += L" graphicsrecovery=d3d11";
		if (mode == Mode::OpenGL) cmd += L" graphicsrecovery=opengl";
		return cmd + L" graphicsrecoveryparent=" + std::to_wstring(parent) + L":" + std::to_wstring(creationTime);
	}

	LONG WINAPI WindowsGraphicsRecovery::CrashFilter(EXCEPTION_POINTERS* info)
	{
		// Keep the original dump / WER handling. Do not take the engine logger's lock or allocate here.
		if (info && info->ExceptionRecord && TryAcquireSRWLockShared(&filterLock))
		{
			auto* client = watchedClient;
			if (client)
			{
				const DWORD code = info->ExceptionRecord->ExceptionCode;
				void* address = info->ExceptionRecord->ExceptionAddress;
				wchar_t module[MAX_PATH] = L"?";
				unsigned long offset = 0;
				HMODULE owner = nullptr;
				if (address && GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
					static_cast<LPCWSTR>(address), &owner) && owner)
				{
					wchar_t path[MAX_PATH];
					const DWORD length = GetModuleFileNameW(owner, path, MAX_PATH);
					if (length && length < MAX_PATH)
					{
						const wchar_t* base = wcsrchr(path, L'\\');
						wcscpy_s(module, base ? base + 1 : path);
					}
					offset = static_cast<unsigned long>(static_cast<const char*>(address) - reinterpret_cast<const char*>(owner));
				}
				const bool graphics = IsGraphicsModule(module);
				if (client->m_trialOnCrash && code == EXCEPTION_ACCESS_VIOLATION)
					client->SaveDriver(client->m_executable);
				if (graphics && client->m_startupActive)
					RegSetValueExW(client->m_key, client->m_pendingValue.c_str(), 0, REG_SZ,
						reinterpret_cast<const BYTE*>(client->m_pendingStrongData.c_str()),
						static_cast<DWORD>((client->m_pendingStrongData.size() + 1) * sizeof(wchar_t)));
				else if (graphics && client->m_faultArmed)
					RegSetValueExW(client->m_key, client->m_faultValue.c_str(), 0, REG_SZ,
						reinterpret_cast<const BYTE*>(client->m_faultData.c_str()),
						static_cast<DWORD>((client->m_faultData.size() + 1) * sizeof(wchar_t)));
				wchar_t dump[MAX_PATH] = L"none";
				// A synthetic exception without a context cannot be written as a dump.
				if (info->ContextRecord && client->WriteDump(L"crash", info, GetCurrentThreadId(), 30000, dump, _countof(dump)))
					crashDumpWritten = true;
				char note[600];
				std::snprintf(note, sizeof(note),
					"Unhandled Windows exception 0x%08lX, address %p, thread %lu, D3D11 trial=%d, module=%ls+0x%lX, graphics driver=%d, dump=%ls",
					code, address, GetCurrentThreadId(), client->m_isTrial ? 1 : 0, module, offset, graphics ? 1 : 0, dump);
				client->ArchiveLog(note);
			}
			ReleaseSRWLockShared(&filterLock);
		}
		const auto next = previousFilter.load();
		return next ? next(info) : EXCEPTION_CONTINUE_SEARCH;
	}

	bool WindowsGraphicsRecovery::HasWrittenCrashDump()
	{
		return crashDumpWritten;
	}

	WindowsGraphicsRecovery::~WindowsGraphicsRecovery()
	{
		StopWatching();
		if (m_ownedTrialKey)
			RegCloseKey(m_ownedTrialKey);
		if (m_key)
			RegCloseKey(m_key);
	}

	void WindowsGraphicsRecovery::Open(const std::wstring& executable)
	{
		if (executable.empty() || m_key)
			return;
		m_executable = executable;
		m_drivers = DisplayDriverIdentity();
		m_driversLine = "ParaRHI display drivers: " + Narrow(m_drivers);
		m_deviceLossValue = L"device-lost|" + executable;
		m_pendingPrefix = L"startup-pending|" + executable + L"|";
		m_pendingValue = m_pendingPrefix + std::to_wstring(GetCurrentProcessId()) + L":" +
			std::to_wstring(ProcessCreationTime(GetCurrentProcess()));
		m_fallbackValue = L"startup-fallback|" + executable;
		m_strikesValue = L"startup-strikes|" + executable;
		m_retryValue = L"startup-retry|" + executable;
		m_faultValue = L"graphics-faults|" + executable;
		m_trialClaim = L"Tried\\" + DriverClaimId(executable, m_drivers);
		RegCreateKeyExW(HKEY_CURRENT_USER, recoveryKey, 0, nullptr, 0,
			KEY_QUERY_VALUE | KEY_SET_VALUE | KEY_CREATE_SUB_KEY, nullptr, &m_key, nullptr);
	}

	bool WindowsGraphicsRecovery::TakeSoftwareWarning(const std::wstring& adapter) const
	{
		// Interactive clients may have disabled automatic recovery and skipped Open().
		const auto path = std::wstring(recoveryKey) + L"\\SoftwareWarning\\" +
			DriverClaimId(adapter, m_key ? m_drivers : DisplayDriverIdentity());
		HKEY claim = nullptr;
		DWORD disposition = 0;
		if (RegCreateKeyExW(HKEY_CURRENT_USER, path.c_str(), 0, nullptr, 0, KEY_QUERY_VALUE,
			nullptr, &claim, &disposition) != ERROR_SUCCESS)
			return true; // Keep the warning if the user's settings are inaccessible.
		RegCloseKey(claim);
		return disposition == REG_CREATED_NEW_KEY;
	}

	bool WindowsGraphicsRecovery::MatchesDriver(const std::wstring& value) const
	{
		if (!m_key)
			return false;
		std::wstring stored(m_drivers.size() + 1, L'\0');
		DWORD bytes = static_cast<DWORD>(stored.size() * sizeof(wchar_t));
		return RegGetValueW(m_key, nullptr, value.c_str(), RRF_RT_REG_SZ, nullptr, stored.data(), &bytes) == ERROR_SUCCESS &&
			m_drivers == stored.c_str();
	}

	void WindowsGraphicsRecovery::SaveDriver(const std::wstring& value) const
	{
		if (m_key)
			RegSetValueExW(m_key, value.c_str(), 0, REG_SZ, reinterpret_cast<const BYTE*>(m_drivers.c_str()),
				static_cast<DWORD>((m_drivers.size() + 1) * sizeof(wchar_t)));
	}

	std::wstring WindowsGraphicsRecovery::ReadBackendForDriver(const std::wstring& value) const
	{
		if (!m_key)
			return {};
		DWORD bytes = 0;
		if (RegGetValueW(m_key, nullptr, value.c_str(), RRF_RT_REG_SZ, nullptr, nullptr, &bytes) != ERROR_SUCCESS || bytes == 0)
			return {};
		std::wstring stored(bytes / sizeof(wchar_t) + 1, L'\0');
		bytes = static_cast<DWORD>(stored.size() * sizeof(wchar_t));
		if (RegGetValueW(m_key, nullptr, value.c_str(), RRF_RT_REG_SZ, nullptr, stored.data(), &bytes) != ERROR_SUCCESS)
			return {};
		stored.resize(wcslen(stored.c_str()));
		const size_t split = stored.find(L'|');
		if (split == std::wstring::npos || stored.compare(split + 1, std::wstring::npos, m_drivers) != 0)
			return {};
		return stored.substr(0, split);
	}

	void WindowsGraphicsRecovery::SaveBackendForDriver(const std::wstring& value, const std::wstring& backend) const
	{
		if (!m_key)
			return;
		const std::wstring stored = backend + L"|" + m_drivers;
		RegSetValueExW(m_key, value.c_str(), 0, REG_SZ, reinterpret_cast<const BYTE*>(stored.c_str()),
			static_cast<DWORD>((stored.size() + 1) * sizeof(wchar_t)));
	}

	void WindowsGraphicsRecovery::SetStartupNote(const std::wstring& note)
	{
		m_startupNote = "ParaRHI startup recovery: " + Narrow(note);
	}

	std::wstring WindowsGraphicsRecovery::TakeStartupFallback(std::wstring& unfinished)
	{
		unfinished.clear();
		if (!m_key)
			return {};
		// Each launch owns one record, so a second open client does not count the first one's loading time.
		std::vector<std::wstring> ended;
		wchar_t name[2048];
		for (DWORD i = 0;; ++i)
		{
			DWORD length = _countof(name);
			const LONG result = RegEnumValueW(m_key, i, name, &length, nullptr, nullptr, nullptr, nullptr);
			if (result == ERROR_NO_MORE_ITEMS)
				break;
			if (result != ERROR_SUCCESS || wcsncmp(name, m_pendingPrefix.c_str(), m_pendingPrefix.size()) != 0)
				continue;
			unsigned long pid = 0;
			unsigned long long created = 0;
			if (swscanf_s(name + m_pendingPrefix.size(), L"%lu:%llu", &pid, &created) == 2 && IsProcessRunning(pid, created))
				continue;
			ended.push_back(name);
		}
		// A trailing '!' marks graphics evidence: a driver crash or a hang the player confirmed.
		bool evidence = false;
		for (const auto& value : ended)
		{
			std::wstring backend = ReadBackendForDriver(value);
			RegDeleteValueW(m_key, value.c_str());
			const bool strong = !backend.empty() && backend.back() == L'!';
			if (strong)
			{
				backend.pop_back();
			}
			// Several terminated clients can leave records. A normal exit
			// during startup must not inherit another backend's crash evidence.
			if (!backend.empty() && (strong || !evidence))
			{
				unfinished = backend;
				evidence = strong;
			}
		}

		const Record fallback = ParseRecord(ReadBackendForDriver(m_fallbackValue));
		std::wstring reason = L"two unfinished launches";
		if (evidence)
			reason = L"graphics driver crash or confirmed hang";
		// A failed D3D12 launch can leave a pending record before a child
		// process loses D3D11 twice. Do not choose the failed D3D11 again.
		const Record faults = ParseRecord(ReadBackendForDriver(m_faultValue));
		if (faults.a >= 2 && !faults.backend.empty() &&
			(unfinished.empty() || (!evidence && unfinished == faults.backend) ||
				(faults.backend == L"D3D11" && unfinished == L"D3D12")))
		{
			unfinished = faults.backend;
			evidence = true;
			reason = L"repeated device loss or driver crashes in the world";
		}
		if (unfinished.empty())
			return fallback.backend;

		const Record retry = ParseRecord(ReadBackendForDriver(m_retryValue));
		if (!retry.backend.empty() && retry.backend != unfinished)
		{
			RegDeleteValueW(m_key, m_retryValue.c_str());
			RegDeleteValueW(m_key, m_strikesValue.c_str());
			RegDeleteValueW(m_key, m_faultValue.c_str());
			const unsigned required = (std::min)((retry.a ? retry.a : retryAfterLaunches) * 2, maxRetryAfterLaunches);
			SaveBackendForDriver(m_fallbackValue, retry.backend + L":0:" + std::to_wstring(required));
			SetStartupNote(L"retrying " + unfinished + L" failed; back to " + retry.backend + L" for " + std::to_wstring(required) + L" launches");
			return retry.backend;
		}

		if (!evidence)
		{
			const Record strikes = ParseRecord(ReadBackendForDriver(m_strikesValue));
			const unsigned count = strikes.backend == unfinished ? strikes.a + 1 : 1;
			if (count < 2)
			{
				SaveBackendForDriver(m_strikesValue, unfinished + L":" + std::to_wstring(count));
				SetStartupNote(L"the previous " + unfinished + L" launch did not reach the world; keeping it for one more try");
				return fallback.backend;
			}
		}
		RegDeleteValueW(m_key, m_strikesValue.c_str());
		RegDeleteValueW(m_key, m_faultValue.c_str());
		RegDeleteValueW(m_key, m_retryValue.c_str());

		const std::wstring next = StepDown(unfinished);
		// OpenGL is the last step. Failing there returns to the default order.
		if (next.empty())
		{
			RegDeleteValueW(m_key, m_fallbackValue.c_str());
			SetStartupNote(unfinished + L" failed (" + reason + L"); returning to the default renderer");
			return {};
		}
		const unsigned required = fallback.b ? fallback.b : retryAfterLaunches;
		SaveBackendForDriver(m_fallbackValue, next + L":0:" + std::to_wstring(required));
		SetStartupNote(unfinished + L" -> " + next + L" (" + reason + L")");
		return next;
	}

	void WindowsGraphicsRecovery::BeginStartup(const wchar_t* backend)
	{
		if (!m_key || !backend)
			return;
		SaveBackendForDriver(m_pendingValue, backend);
		AcquireSRWLockExclusive(&filterLock);
		m_pendingStrongData = std::wstring(backend) + L"!|" + m_drivers;
		m_startupActive = true;
		ReleaseSRWLockExclusive(&filterLock);
	}

	void WindowsGraphicsRecovery::FinishStartup(bool reachedWorld, const wchar_t* backend)
	{
		if (!m_key)
			return;
		AcquireSRWLockExclusive(&filterLock);
		m_startupActive = false;
		ReleaseSRWLockExclusive(&filterLock);
		RegDeleteValueW(m_key, m_pendingValue.c_str());
		if (!reachedWorld || !backend)
			return;
		RegDeleteValueW(m_key, m_strikesValue.c_str());
		RegDeleteValueW(m_key, m_retryValue.c_str());
		const Record fallback = ParseRecord(ReadBackendForDriver(m_fallbackValue));
		if (fallback.backend == backend)
		{
			const unsigned launches = fallback.a + 1;
			const unsigned required = fallback.b ? fallback.b : retryAfterLaunches;
			if (launches >= required)
			{
				// The next launch tries the default renderer. One failure there restores this fallback.
				RegDeleteValueW(m_key, m_fallbackValue.c_str());
				SaveBackendForDriver(m_retryValue, fallback.backend + L":" + std::to_wstring(required));
			}
			else
				SaveBackendForDriver(m_fallbackValue, fallback.backend + L":" + std::to_wstring(launches) + L":" + std::to_wstring(required));
		}
		const Record faults = ParseRecord(ReadBackendForDriver(m_faultValue));
		const unsigned count = faults.backend == backend ? faults.a + 1 : 1;
		const std::wstring data = std::wstring(backend) + L":" + std::to_wstring(count) + L"|" + m_drivers;
		AcquireSRWLockExclusive(&filterLock);
		m_faultData = data;
		m_faultArmed = true;
		ReleaseSRWLockExclusive(&filterLock);
	}

	bool WindowsGraphicsRecovery::RecordGraphicsFault(const wchar_t* backend, const char* diagnostic)
	{
		if (!m_key || !backend)
			return false;
		const Record faults = ParseRecord(ReadBackendForDriver(m_faultValue));
		const unsigned count = faults.backend == backend ? faults.a + 1 : 1;
		SaveBackendForDriver(m_faultValue, std::wstring(backend) + L":" + std::to_wstring(count));
		ArchiveEvent(std::wstring(backend) + L"-devicelost", diagnostic);
		return count >= 2;
	}

	WindowsGraphicsRecovery::Startup WindowsGraphicsRecovery::TakeAutomaticStartup(const std::wstring& availableFallback)
	{
		// Check this before opening a trial claim. Once the OpenGL fallback
		// expires, the D3D11 preference or one-time trial is still available.
		if (availableFallback == L"OpenGL")
			return Startup::Default;
		if (MatchesDriver(m_deviceLossValue))
			return Startup::ConfirmedDeviceLoss;
		// The old unqualified record may have come from an access violation. Treat it as a trial.
		if (!MatchesDriver(m_executable))
			return Startup::Default;
		HKEY claim = nullptr;
		DWORD disposition = 0;
		if (RegCreateKeyExW(m_key, m_trialClaim.c_str(), 0, nullptr, 0, KEY_QUERY_VALUE | KEY_SET_VALUE,
			nullptr, &claim, &disposition) != ERROR_SUCCESS)
			return Startup::Default;
		if (disposition == REG_CREATED_NEW_KEY)
		{
			m_ownedTrialKey = claim;
			return Startup::Trial;
		}
		// An empty claim also covers a crashed trial or one made by an older client.
		DWORD succeeded = 0, bytes = sizeof(succeeded);
		const auto result = RegGetValueW(claim, nullptr, L"Succeeded", RRF_RT_REG_DWORD, nullptr, &succeeded, &bytes);
		RegCloseKey(claim);
		return result == ERROR_SUCCESS && succeeded == 1 ? Startup::SuccessfulTrial : Startup::Default;
	}

	bool WindowsGraphicsRecovery::FinishCleanTrial(bool renderedWorld)
	{
		if (!m_ownedTrialKey)
			return false;
		// A crash leaves the claim empty. Closing before world entry gives the next launch the trial.
		const DWORD succeeded = 1;
		const auto result = renderedWorld ?
			RegSetValueExW(m_ownedTrialKey, L"Succeeded", 0, REG_DWORD, reinterpret_cast<const BYTE*>(&succeeded), sizeof(succeeded)) :
			RegDeleteKeyW(m_key, m_trialClaim.c_str());
		RegCloseKey(m_ownedTrialKey);
		m_ownedTrialKey = nullptr;
		return result == ERROR_SUCCESS;
	}

	void WindowsGraphicsRecovery::RememberDeviceLoss() const
	{
		SaveDriver(m_deviceLossValue);
		ArchiveLog("Confirmed D3D12 device loss");
	}

	void WindowsGraphicsRecovery::ArchiveTo(const std::wstring& archive, const char* diagnostic) const
	{
		const BOOL copied = CopyFileW(m_logFile.c_str(), archive.c_str(), FALSE);
		// Even if the logger has not opened its file yet, preserve a diagnostic for this event.
		HANDLE file = CreateFileW(archive.c_str(), FILE_APPEND_DATA, FILE_SHARE_READ, nullptr,
			copied ? OPEN_EXISTING : CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
		if (file != INVALID_HANDLE_VALUE)
		{
			DWORD written;
			WriteFile(file, "\r\n", 2, &written, nullptr);
			const DWORD length = static_cast<DWORD>(std::strlen(diagnostic));
			const bool saved = WriteFile(file, diagnostic, length, &written, nullptr) && written == length;
			WriteFile(file, "\r\n", 2, &written, nullptr);
			WriteFile(file, m_driversLine.c_str(), static_cast<DWORD>(m_driversLine.size()), &written, nullptr);
			WriteFile(file, "\r\n", 2, &written, nullptr);
			// Keep the new snapshot protected from deletion by concurrent clients.
			if (saved)
				KeepLatestGraphicsLog(m_logFile, archive.c_str());
			CloseHandle(file);
		}
	}

	void WindowsGraphicsRecovery::ArchiveLog(const char* diagnostic) const
	{
		if (!m_crashLog.empty())
			ArchiveTo(m_crashLog, diagnostic);
	}

	void WindowsGraphicsRecovery::ArchiveEvent(const std::wstring& tag, const char* diagnostic) const
	{
		if (m_logFile.empty())
			return;
		FILETIME now;
		GetSystemTimeAsFileTime(&now);
		const uint64_t stamp = (static_cast<uint64_t>(now.dwHighDateTime) << 32) | now.dwLowDateTime;
		ArchiveTo(m_logFile + L".graphics-" + std::to_wstring(stamp) + L"-" + std::to_wstring(GetCurrentProcessId()) +
			L"-" + tag + L".log", diagnostic);
	}

	bool WindowsGraphicsRecovery::WriteDump(const wchar_t* kind, EXCEPTION_POINTERS* info, DWORD threadId, DWORD timeoutMs,
		wchar_t* name, size_t nameSize) const
	{
		if (m_dumpPrefix.empty())
			return false;
		SYSTEMTIME time;
		GetLocalTime(&time);
		wchar_t path[MAX_PATH * 2];
		if (swprintf_s(path, L"%ls%04u%02u%02u-%02u%02u%02u-%lu-%ls.dmp", m_dumpPrefix.c_str(), time.wYear, time.wMonth, time.wDay,
			time.wHour, time.wMinute, time.wSecond, GetCurrentProcessId(), kind) < 0)
			return false;
		HANDLE file = CreateFileW(path, GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
		if (file == INVALID_HANDLE_VALUE)
			return false;
		// Not on the heap: the crashing heap may be corrupt, and a timed-out writer keeps using the job.
		auto* job = static_cast<DumpJob*>(VirtualAlloc(nullptr, sizeof(DumpJob), MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE));
		if (!job)
		{
			CloseHandle(file);
			return false;
		}
		job->file = file;
		job->hasException = info != nullptr;
		job->exception.ThreadId = threadId;
		job->exception.ExceptionPointers = info;
		job->exception.ClientPointers = FALSE;
		job->result = FALSE;
		// A separate thread has a fresh stack, which a stack overflow does not leave for MiniDumpWriteDump.
		HANDLE thread = CreateThread(nullptr, 0, DumpThread, job, 0, nullptr);
		if (!thread)
			DumpThread(job);
		else
		{
			const DWORD wait = WaitForSingleObject(thread, timeoutMs);
			CloseHandle(thread);
			if (wait != WAIT_OBJECT_0)
				return false;
		}
		const bool written = job->result != FALSE;
		CloseHandle(file);
		VirtualFree(job, 0, MEM_RELEASE);
		if (!written)
		{
			DeleteFileW(path);
			return false;
		}
		const wchar_t* base = wcsrchr(path, L'\\');
		wcsncpy_s(name, nameSize, base ? base + 1 : path, _TRUNCATE);
		return true;
	}

	void WindowsGraphicsRecovery::PruneDiagnostics() const
	{
		const size_t split = m_dumpPrefix.find_last_of(L'\\');
		if (split != std::wstring::npos)
			KeepNewest(m_dumpPrefix.substr(0, split + 1), L"ParaEngine-*.dmp", keptDumps);
		KeepLatestGraphicsLog(m_logFile);
	}

	void WindowsGraphicsRecovery::ReportHang(unsigned int seconds, bool startup, bool closedByUser)
	{
		AcquireSRWLockShared(&filterLock);
		if (m_key && !m_logFile.empty())
		{
			if (closedByUser && startup && m_startupActive)
				RegSetValueExW(m_key, m_pendingValue.c_str(), 0, REG_SZ, reinterpret_cast<const BYTE*>(m_pendingStrongData.c_str()),
					static_cast<DWORD>((m_pendingStrongData.size() + 1) * sizeof(wchar_t)));
			wchar_t dump[MAX_PATH] = L"none";
			if (!closedByUser)
				WriteDump(L"hang", nullptr, 0, 15000, dump, _countof(dump));
			char note[400];
			std::snprintf(note, sizeof(note), "Main thread stalled for %u s (startup=%d, closed by player=%d), dump=%ls",
				seconds, startup ? 1 : 0, closedByUser ? 1 : 0, dump);
			ArchiveEvent((m_backend.empty() ? std::wstring(L"Auto") : m_backend) + L"-hang", note);
		}
		ReleaseSRWLockShared(&filterLock);
	}

	void WindowsGraphicsRecovery::WatchForCrash(const std::wstring& logFile, const wchar_t* backend, bool trial)
	{
		if (!m_key)
			return;
		FILETIME now;
		GetSystemTimeAsFileTime(&now);
		const uint64_t stamp = (static_cast<uint64_t>(now.dwHighDateTime) << 32) | now.dwLowDateTime;
		std::wstring archive = logFile + L".graphics-" + std::to_wstring(stamp) + L"-" +
			std::to_wstring(GetCurrentProcessId()) + L"-" + backend + (trial ? L"-trial.log" : L".log");
		std::wstring dumpPrefix;
		wchar_t full[MAX_PATH * 2];
		const DWORD length = GetFullPathNameW(logFile.c_str(), _countof(full), full, nullptr);
		if (length && length < _countof(full))
		{
			std::wstring directory(full);
			directory.resize(directory.find_last_of(L"\\/") + 1);
			CreateDirectoryW((directory + L"temp").c_str(), nullptr);
			CreateDirectoryW((directory + L"temp\\crashdumps").c_str(), nullptr);
			dumpPrefix = directory + L"temp\\crashdumps\\ParaEngine-";
		}
		const bool firstWatch = m_logFile.empty();
		AcquireSRWLockExclusive(&filterLock);
		m_logFile = logFile;
		m_crashLog = std::move(archive);
		m_dumpPrefix = std::move(dumpPrefix);
		m_backend = backend;
		m_isTrial = trial;
		m_trialOnCrash = !trial && (wcscmp(backend, L"D3D12") == 0 || wcscmp(backend, L"Vulkan") == 0);
		if (!watchedClient)
		{
			watchedClient = this;
			const auto previous = SetUnhandledExceptionFilter(CrashFilter);
			if (previous != CrashFilter)
				previousFilter.store(previous);
			using Handlers = CrtHandlers<CrashFilter>;
			previousAbort.store(std::signal(SIGABRT, Handlers::Abort));
			previousInvalid.store(_set_invalid_parameter_handler(Handlers::InvalidParameter));
			previousPureCall.store(_set_purecall_handler(Handlers::PureCall));
		}
		ReleaseSRWLockExclusive(&filterLock);
		if (firstWatch)
			PruneDiagnostics();
		if (!m_startupNote.empty())
		{
			ArchiveEvent(m_backend + L"-fallback", m_startupNote.c_str());
			m_startupNote.clear();
		}
	}

	void WindowsGraphicsRecovery::StopWatching()
	{
		AcquireSRWLockExclusive(&filterLock);
		if (watchedClient == this)
		{
			watchedClient = nullptr;
			// Keep any handlers the host installed while we were watching.
			using Handlers = CrtHandlers<CrashFilter>;
			const auto savedAbort = previousAbort.load();
			if (savedAbort != SIG_ERR)
			{
				const auto currentAbort = std::signal(SIGABRT, savedAbort);
				if (currentAbort != SIG_ERR && currentAbort != Handlers::Abort)
					std::signal(SIGABRT, currentAbort);
			}
			if (_get_invalid_parameter_handler() == Handlers::InvalidParameter)
				_set_invalid_parameter_handler(previousInvalid.load());
			if (_get_purecall_handler() == Handlers::PureCall)
				_set_purecall_handler(previousPureCall.load());
			const auto current = SetUnhandledExceptionFilter(previousFilter.load());
			if (current != CrashFilter)
				SetUnhandledExceptionFilter(current);
		}
		ReleaseSRWLockExclusive(&filterLock);
	}
}
