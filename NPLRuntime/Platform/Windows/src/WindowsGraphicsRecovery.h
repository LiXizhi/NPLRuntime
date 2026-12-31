#pragma once

#include <windows.h>
#include <chrono>
#include <string>
#include <string_view>

namespace ParaEngine
{
	// Per-user, per-client preference. Compare the display driver set so an upgrade
	// can retry the normal backend order without asking the player to edit settings.
	class WindowsGraphicsRecovery
	{
	public:
		enum class Startup { Default, Trial, SuccessfulTrial, ConfirmedDeviceLoss };
		// A failed resize does not imply device loss. Bound the burst of fast
		// retries, then poll slowly so the session can recover without input.
		struct ScreenReset
		{
			using Clock = std::chrono::steady_clock;
			enum class Action { Retry, RestoreWindow, Suspend };
			unsigned failures = 0;
			Clock::time_point nextAttempt{};
			bool Suspended() const { return nextAttempt != Clock::time_point{}; }
			bool RetryDue(Clock::time_point now) const { return Suspended() && now >= nextAttempt; }
			Action Failed(bool windowed, Clock::time_point now)
			{
				if (failures < 3) ++failures;
				if (failures < 3) return Action::Retry;
				if (!windowed) return Action::RestoreWindow;
				nextAttempt = now + std::chrono::seconds(1);
				return Action::Suspend;
			}
		};
		// Keep the process restart budget separate from the persistent driver
		// preference and from configuration appended by VerifyCommandLine.
		struct Restart
		{
			enum class Mode { Normal, Compatibility, OpenGL, Invalid };
			Mode mode = Mode::Normal;
			unsigned retries = 0;
			void Read(std::string_view count, std::string_view recovery);
			static bool ParseParent(std::string_view value, DWORD& pid, unsigned long long& created);
			bool Schedule(bool lostD3D11, bool useOpenGL);
			std::wstring Command(const std::wstring& exe, std::wstring_view args,
				DWORD parent, unsigned long long creationTime) const;
		};
		WindowsGraphicsRecovery() = default;
		WindowsGraphicsRecovery(const WindowsGraphicsRecovery&) = delete;
		WindowsGraphicsRecovery& operator=(const WindowsGraphicsRecovery&) = delete;
		~WindowsGraphicsRecovery();

		void Open(const std::wstring& executable);
		bool IsOpen() const { return m_key != nullptr; }
		// Pass only a supported fallback from TakeStartupFallback. A further
		// step down to OpenGL takes priority over older D3D11 preferences.
		Startup TakeAutomaticStartup(const std::wstring& availableFallback = {});
		bool IsRunningTrial() const { return m_ownedTrialKey != nullptr; }
		bool FinishCleanTrial(bool renderedWorld);
		void RememberDeviceLoss() const;
		// Claim the first interactive warning for this adapter and display driver set.
		bool TakeSoftwareWarning(const std::wstring& adapter) const;
		void ArchiveLog(const char* diagnostic) const;
		// Any unhandled exception writes a minidump and archives the log for upload on the next launch.
		// Only an access violation on D3D12 or Vulkan schedules a D3D11 trial.
		void WatchForCrash(const std::wstring& logFile, const wchar_t* backend, bool trial = false);
		void StopWatching();
		// True once this process has written a crash dump, so a host filter can skip a second one.
		static bool HasWrittenCrashDump();

		// A launch that never reaches the world (hang, white screen, killed or crashed) leaves a pending
		// record. Two unfinished launches in a row, or one with graphics evidence, move the next automatic
		// launch one step down: D3D12 -> D3D11 -> OpenGL. After enough good launches the default is retried.
		// @param unfinished receives the backend of the unfinished launch, if any.
		// @return the backend name to use, or empty for the default order.
		std::wstring TakeStartupFallback(std::wstring& unfinished);
		void BeginStartup(const wchar_t* backend);
		// @param reachedWorld false when the player closed the client normally before entering a world.
		void FinishStartup(bool reachedWorld, const wchar_t* backend);
		// Device loss or a graphics driver crash after the world loaded. Two on the same drivers trigger the fallback.
		// Returns true if the current backend has failed at least twice.
		bool RecordGraphicsFault(const wchar_t* backend, const char* diagnostic);
		// Called from the watchdog thread while the main thread does not respond.
		void ReportHang(unsigned int seconds, bool startup, bool closedByUser);

	private:
		static LONG WINAPI CrashFilter(EXCEPTION_POINTERS* info);
		bool MatchesDriver(const std::wstring& value) const;
		void SaveDriver(const std::wstring& value) const;
		std::wstring ReadBackendForDriver(const std::wstring& value) const;
		void SaveBackendForDriver(const std::wstring& value, const std::wstring& backend) const;
		void ArchiveTo(const std::wstring& archive, const char* diagnostic) const;
		void ArchiveEvent(const std::wstring& tag, const char* diagnostic) const;
		bool WriteDump(const wchar_t* kind, EXCEPTION_POINTERS* info, DWORD threadId, DWORD timeoutMs, wchar_t* name, size_t nameSize) const;
		void PruneDiagnostics() const;
		void SetStartupNote(const std::wstring& note);
		HKEY m_key = nullptr;
		HKEY m_ownedTrialKey = nullptr;
		std::wstring m_executable;
		std::wstring m_drivers;
		std::string m_driversLine;
		std::wstring m_deviceLossValue;
		std::wstring m_pendingPrefix;
		std::wstring m_pendingValue;
		std::wstring m_pendingStrongData;
		std::wstring m_fallbackValue;
		std::wstring m_strikesValue;
		std::wstring m_retryValue;
		std::wstring m_faultValue;
		std::wstring m_faultData;
		std::wstring m_trialClaim;
		std::wstring m_logFile;
		std::wstring m_crashLog;
		std::wstring m_dumpPrefix;
		std::wstring m_backend;
		std::string m_startupNote;
		bool m_isTrial = false;
		bool m_trialOnCrash = false;
		bool m_startupActive = false;
		bool m_faultArmed = false;
	};
}
