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
		WindowsGraphicsRecovery() = default;
		WindowsGraphicsRecovery(const WindowsGraphicsRecovery&) = delete;
		WindowsGraphicsRecovery& operator=(const WindowsGraphicsRecovery&) = delete;
		~WindowsGraphicsRecovery();

		void Open(const std::wstring& executable);
		bool PrefersD3D11() const;
		void RememberFailure() const;
		void WatchForCrash();
		void StopWatching();

	private:
		HKEY m_key = nullptr;
		std::wstring m_executable;
		std::wstring m_drivers;
	};
}
