#include "WindowsGraphicsRecovery.h"
#include <setupapi.h>
#include <cfgmgr32.h>
#include <initguid.h>
#include <devguid.h>
#include <devpkey.h>
#include <algorithm>
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <vector>

namespace ParaEngine
{
	namespace
	{
		SRWLOCK filterLock = SRWLOCK_INIT;
		WindowsGraphicsRecovery* watchedClient = nullptr;
		std::atomic<LPTOP_LEVEL_EXCEPTION_FILTER> previousFilter{nullptr};

		std::wstring TrialClaimKey(std::wstring executable, const std::wstring& drivers)
		{
			// A fixed-length registry subkey lets independent launches atomically claim one trial.
			CharUpperBuffW(executable.data(), static_cast<DWORD>(executable.size()));
			executable.push_back(L'\0');
			executable += drivers;
			uint64_t hash = 14695981039346656037ULL;
			for (wchar_t ch : executable)
				hash = (hash ^ static_cast<uint16_t>(ch)) * 1099511628211ULL;
			return L"Tried\\" + std::to_wstring(hash);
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
	}

	LONG WINAPI WindowsGraphicsRecovery::CrashFilter(EXCEPTION_POINTERS* info)
	{
		// Keep the original dump / WER handling. Do not take the engine logger's lock here.
		if (info && info->ExceptionRecord && TryAcquireSRWLockShared(&filterLock))
		{
			auto* client = watchedClient;
			const DWORD code = info->ExceptionRecord->ExceptionCode;
			if (client && (client->m_isTrial || code == EXCEPTION_ACCESS_VIOLATION))
			{
				if (!client->m_isTrial)
					client->SaveDriver(client->m_executable);
				char note[180];
				std::snprintf(note, sizeof(note), "Unhandled Windows exception 0x%08lX, address %p, thread %lu, D3D11 trial=%d",
					code, info->ExceptionRecord->ExceptionAddress, GetCurrentThreadId(), client->m_isTrial ? 1 : 0);
				client->ArchiveLog(note);
			}
			ReleaseSRWLockShared(&filterLock);
		}
		const auto next = previousFilter.load();
		return next ? next(info) : EXCEPTION_CONTINUE_SEARCH;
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
		m_deviceLossValue = L"device-lost|" + executable;
		m_trialClaim = TrialClaimKey(executable, m_drivers);
		RegCreateKeyExW(HKEY_CURRENT_USER, L"Software\\ParaEngine\\GraphicsRecovery", 0, nullptr, 0,
			KEY_QUERY_VALUE | KEY_SET_VALUE | KEY_CREATE_SUB_KEY, nullptr, &m_key, nullptr);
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

	WindowsGraphicsRecovery::Startup WindowsGraphicsRecovery::TakeAutomaticStartup()
	{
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

	void WindowsGraphicsRecovery::ArchiveLog(const char* diagnostic) const
	{
		if (m_crashLog.empty())
			return;
		const BOOL copied = CopyFileW(m_logFile.c_str(), m_crashLog.c_str(), TRUE);
		// Even if the logger has not opened its file yet, preserve a diagnostic for this crash.
		HANDLE file = CreateFileW(m_crashLog.c_str(), FILE_APPEND_DATA, FILE_SHARE_READ, nullptr,
			copied ? OPEN_EXISTING : CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
		if (file != INVALID_HANDLE_VALUE)
		{
			DWORD written;
			WriteFile(file, "\r\n", 2, &written, nullptr);
			WriteFile(file, diagnostic, static_cast<DWORD>(std::strlen(diagnostic)), &written, nullptr);
			WriteFile(file, "\r\n", 2, &written, nullptr);
			CloseHandle(file);
		}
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
		AcquireSRWLockExclusive(&filterLock);
		m_logFile = logFile;
		m_crashLog = std::move(archive);
		m_isTrial = trial;
		if (!watchedClient)
		{
			watchedClient = this;
			const auto previous = SetUnhandledExceptionFilter(CrashFilter);
			if (previous != CrashFilter)
				previousFilter.store(previous);
		}
		ReleaseSRWLockExclusive(&filterLock);
	}

	void WindowsGraphicsRecovery::StopWatching()
	{
		AcquireSRWLockExclusive(&filterLock);
		if (watchedClient == this)
		{
			watchedClient = nullptr;
			const auto current = SetUnhandledExceptionFilter(previousFilter.load());
			if (current != CrashFilter)
				SetUnhandledExceptionFilter(current);
		}
		ReleaseSRWLockExclusive(&filterLock);
	}
}
