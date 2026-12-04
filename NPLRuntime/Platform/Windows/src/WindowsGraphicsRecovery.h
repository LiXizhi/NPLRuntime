#pragma once

#include <windows.h>
#include <string>

namespace ParaEngine
{
	// Per-user, per-client preference. Compare the display driver set so an upgrade
	// can retry the normal backend order without asking the player to edit settings.
	class WindowsGraphicsRecovery
	{
	public:
		enum class Startup { Default, Trial, SuccessfulTrial, ConfirmedDeviceLoss };
		WindowsGraphicsRecovery() = default;
		WindowsGraphicsRecovery(const WindowsGraphicsRecovery&) = delete;
		WindowsGraphicsRecovery& operator=(const WindowsGraphicsRecovery&) = delete;
		~WindowsGraphicsRecovery();

		void Open(const std::wstring& executable);
		Startup TakeAutomaticStartup();
		bool IsRunningTrial() const { return m_ownedTrialKey != nullptr; }
		bool FinishCleanTrial(bool renderedWorld);
		void RememberDeviceLoss() const;
		void ArchiveLog(const char* diagnostic) const;
		void WatchForCrash(const std::wstring& logFile, const wchar_t* backend, bool trial = false);
		void StopWatching();

	private:
		static LONG WINAPI CrashFilter(EXCEPTION_POINTERS* info);
		bool MatchesDriver(const std::wstring& value) const;
		void SaveDriver(const std::wstring& value) const;
		HKEY m_key = nullptr;
		HKEY m_ownedTrialKey = nullptr;
		std::wstring m_executable;
		std::wstring m_drivers;
		std::wstring m_deviceLossValue;
		std::wstring m_trialClaim;
		std::wstring m_logFile;
		std::wstring m_crashLog;
		bool m_isTrial = false;
	};
}
