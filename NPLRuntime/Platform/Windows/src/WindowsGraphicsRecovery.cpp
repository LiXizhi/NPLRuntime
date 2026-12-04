#include "WindowsGraphicsRecovery.h"
#include <setupapi.h>
#include <cfgmgr32.h>
#include <initguid.h>
#include <devguid.h>
#include <devpkey.h>
#include <algorithm>
#include <atomic>
#include <vector>

namespace ParaEngine
{
	namespace
	{
		SRWLOCK filterLock = SRWLOCK_INIT;
		WindowsGraphicsRecovery* watchedClient = nullptr;
		std::atomic<LPTOP_LEVEL_EXCEPTION_FILTER> previousFilter{nullptr};

		LONG WINAPI GraphicsExceptionFilter(EXCEPTION_POINTERS* info)
		{
			// This is a last-chance observer. Preserve the host's minidump / WER path.
			// Never wait on a lock held by a faulting thread or run engine cleanup here.
			if (info && info->ExceptionRecord && info->ExceptionRecord->ExceptionCode == EXCEPTION_ACCESS_VIOLATION &&
				TryAcquireSRWLockShared(&filterLock))
			{
				if (watchedClient)
					watchedClient->RememberFailure();
				ReleaseSRWLockShared(&filterLock);
			}
			const auto next = previousFilter.load();
			return next ? next(info) : EXCEPTION_CONTINUE_SEARCH;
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

	WindowsGraphicsRecovery::~WindowsGraphicsRecovery()
	{
		StopWatching();
		if (m_key)
			RegCloseKey(m_key);
	}

	void WindowsGraphicsRecovery::Open(const std::wstring& executable)
	{
		if (executable.empty() || m_key)
			return;
		m_executable = executable;
		m_drivers = DisplayDriverIdentity();
		RegCreateKeyExW(HKEY_CURRENT_USER, L"Software\\ParaEngine\\GraphicsRecovery", 0, nullptr, 0,
			KEY_QUERY_VALUE | KEY_SET_VALUE, nullptr, &m_key, nullptr);
	}

	bool WindowsGraphicsRecovery::PrefersD3D11() const
	{
		if (!m_key)
			return false;
		std::wstring stored(m_drivers.size() + 1, L'\0');
		DWORD bytes = static_cast<DWORD>(stored.size() * sizeof(wchar_t));
		return RegGetValueW(m_key, nullptr, m_executable.c_str(), RRF_RT_REG_SZ, nullptr, stored.data(), &bytes) == ERROR_SUCCESS &&
			m_drivers == stored.c_str();
	}

	void WindowsGraphicsRecovery::RememberFailure() const
	{
		if (m_key)
			RegSetValueExW(m_key, m_executable.c_str(), 0, REG_SZ, reinterpret_cast<const BYTE*>(m_drivers.c_str()),
				static_cast<DWORD>((m_drivers.size() + 1) * sizeof(wchar_t)));
	}

	void WindowsGraphicsRecovery::WatchForCrash()
	{
		if (!m_key)
			return;
		AcquireSRWLockExclusive(&filterLock);
		if (!watchedClient)
		{
			watchedClient = this;
			const auto previous = SetUnhandledExceptionFilter(GraphicsExceptionFilter);
			if (previous != GraphicsExceptionFilter)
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
			if (current != GraphicsExceptionFilter)
				SetUnhandledExceptionFilter(current);
		}
		ReleaseSRWLockExclusive(&filterLock);
	}
}
