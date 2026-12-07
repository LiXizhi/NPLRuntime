#pragma once

#include <Windows.h>
#include <memory>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include "WindowlessClientCleanup.h"

namespace ParaEngine
{
	// Poll from the main NPL timer. Never blocks waiting for another client and
	// never runs as a side effect of reading AppCount.
	class ClientProcessCleanup
	{
	public:
		struct Policy
		{
			ULONGLONG observeMs = 30000;
			ULONGLONG startupMs = 60000;
			ULONGLONG closeMs = 5000;
			ULONGLONG exitMs = 5000;
			ULONGLONG maxPollGapMs = 3000;
		};
		struct Status
		{
			int closed = 0;
			int failed = 0;
			int recovered = 0;
			int closeRequested = 0;
			int terminateRequested = 0;
			DWORD lastError = ERROR_SUCCESS;
		};

		ClientProcessCleanup() : ClientProcessCleanup(Policy()) {}
		explicit ClientProcessCleanup(const Policy& policy) : m_policy(policy), m_windowless(WindowlessPolicy(policy))
		{
			m_image = ProcessImage(GetCurrentProcess());
			if (!ProcessIdToSessionId(GetCurrentProcessId(), &m_session))
				m_image.clear();
		}
		const Status& GetStatus() const { return m_status; }
		int Pending() const { return static_cast<int>(m_targets.size()) + m_windowless.Pending(); }

		void Poll()
		{
			m_windowless.Poll();
			const auto& windowless = m_windowless.GetStatus();
			m_status.closed += windowless.closed - m_windowlessClosed;
			m_status.failed += windowless.failed - m_windowlessFailed;
			if (windowless.failed != m_windowlessFailed) m_status.lastError = windowless.lastError;
			m_windowlessClosed = windowless.closed;
			m_windowlessFailed = windowless.failed;
			if (m_image.empty())
				return;
			Windows windows;
			EnumWindows(CollectWindow, reinterpret_cast<LPARAM>(&windows));
			const ULONGLONG now = GetTickCount64();
			for (auto it = m_targets.begin(); it != m_targets.end();)
			{
				Target& target = *it->second;
				const DWORD waited = WaitForSingleObject(target.process, 0);
				bool finished = waited == WAIT_OBJECT_0;
				bool recovered = false;
				if (finished)
					++m_status.closed; // Success means the process handle is signaled.
				else if (waited == WAIT_FAILED)
				{
					Fail(GetLastError());
					finished = true;
				}
				else if (target.stage == Stage::Terminating)
				{
					if (now - target.since >= m_policy.exitMs)
					{
						Fail(WAIT_TIMEOUT);
						finished = true;
					}
				}
				else if (windows.responsive.count(it->first) != 0 ||
					(target.stage == Stage::Observing && windows.hung.count(it->first) == 0))
					recovered = true;
				else if (target.stage == Stage::Observing)
				{
					// A suspended/stalled observer cannot prove continuous failure.
					if (now - target.lastPoll > m_policy.maxPollGapMs)
						target.since = now;
					target.lastPoll = now;
					if (now - target.since >= m_policy.observeMs && now >= target.startupUntil)
					{
						PostMessageW(windows.hung.at(it->first), WM_CLOSE, 0, 0);
						++m_status.closeRequested;
						target.stage = Stage::Closing;
						target.since = now;
					}
				}
				else if (now - target.since >= m_policy.closeMs)
				{
					// The retained handle pins the original process, not a reused PID.
					if (TerminateProcess(target.process, ERROR_PROCESS_ABORTED))
					{
						++m_status.terminateRequested;
						target.stage = Stage::Terminating;
						target.since = now;
					}
					else
					{
						const DWORD error = GetLastError();
						if (WaitForSingleObject(target.process, 0) == WAIT_OBJECT_0) ++m_status.closed;
						else Fail(error);
						finished = true;
					}
				}
				if (finished || recovered)
				{
					if (recovered) ++m_status.recovered;
					else m_finished[it->first] = target.created;
					it = m_targets.erase(it); // Also release our process handle.
				}
				else
					++it;
			}

			FILETIME clock;
			GetSystemTimeAsFileTime(&clock);
			const ULONGLONG wallTime = FileTime(clock);
			for (const auto& window : windows.hung)
			{
				const DWORD pid = window.first;
				if (m_targets.count(pid) || windows.responsive.count(pid))
					continue;
				DWORD session = 0;
				if (!ProcessIdToSessionId(pid, &session) || session != m_session)
					continue;
				HANDLE query = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION | SYNCHRONIZE, FALSE, pid);
				if (!query)
					continue; // Identity is unknown; do not attempt termination.
				FILETIME created, exited, kernel, user;
				const bool eligible = _wcsicmp(ProcessImage(query).c_str(), m_image.c_str()) == 0 &&
					GetProcessTimes(query, &created, &exited, &kernel, &user) &&
					WaitForSingleObject(query, 0) == WAIT_TIMEOUT;
				CloseHandle(query);
				if (!eligible)
					continue;
				const ULONGLONG identity = FileTime(created);
				if (wallTime < identity ||
					(m_finished.count(pid) && m_finished.at(pid) == identity))
					continue;
				HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION | SYNCHRONIZE | PROCESS_TERMINATE, FALSE, pid);
				if (!process)
				{
					Fail(GetLastError());
					m_finished[pid] = identity;
					continue;
				}
				FILETIME pinnedCreated;
				if (!GetProcessTimes(process, &pinnedCreated, &exited, &kernel, &user) || FileTime(pinnedCreated) != identity)
				{
					CloseHandle(process);
					continue;
				}
				const ULONGLONG age = (wallTime - identity) / 10000;
				const ULONGLONG startupUntil = now + (age < m_policy.startupMs ? m_policy.startupMs - age : 0);
				m_targets.emplace(pid, std::unique_ptr<Target>(new Target(process, identity, now, startupUntil)));
			}
		}

	private:
		static WindowlessClientCleanup::Policy WindowlessPolicy(const Policy& policy)
		{
			WindowlessClientCleanup::Policy result;
			result.observeMs = policy.observeMs;
			result.startupMs = policy.startupMs;
			result.exitMs = policy.exitMs;
			result.maxPollGapMs = policy.maxPollGapMs;
			return result;
		}
		enum class Stage { Observing, Closing, Terminating };
		struct Target
		{
			HANDLE process;
			ULONGLONG created, since, lastPoll, startupUntil;
			Stage stage = Stage::Observing;
			Target(HANDLE handle, ULONGLONG creation, ULONGLONG now, ULONGLONG startup)
				: process(handle), created(creation), since(now), lastPoll(now), startupUntil(startup) {}
			~Target() { CloseHandle(process); }
		};
		struct Windows
		{
			std::unordered_map<DWORD, HWND> hung;
			std::unordered_set<DWORD> responsive;
		};
		static BOOL CALLBACK CollectWindow(HWND window, LPARAM parameter)
		{
			if (!IsWindowVisible(window) || GetWindow(window, GW_OWNER) != nullptr)
				return TRUE;
			DWORD pid = 0;
			GetWindowThreadProcessId(window, &pid);
			if (!pid || pid == GetCurrentProcessId())
				return TRUE;
			auto& windows = *reinterpret_cast<Windows*>(parameter);
			if (IsHungAppWindow(window)) windows.hung.emplace(pid, window);
			else windows.responsive.insert(pid);
			return TRUE;
		}
		static ULONGLONG FileTime(const FILETIME& time)
		{
			return (static_cast<ULONGLONG>(time.dwHighDateTime) << 32) | time.dwLowDateTime;
		}
		static std::wstring ProcessImage(HANDLE process)
		{
			wchar_t image[32768];
			DWORD length = sizeof(image) / sizeof(image[0]);
			return QueryFullProcessImageNameW(process, 0, image, &length) ? std::wstring(image, length) : std::wstring();
		}
		void Fail(DWORD error) { ++m_status.failed; m_status.lastError = error; }
		Policy m_policy;
		WindowlessClientCleanup m_windowless;
		int m_windowlessClosed = 0, m_windowlessFailed = 0;
		Status m_status;
		std::wstring m_image;
		DWORD m_session = 0;
		std::unordered_map<DWORD, std::unique_ptr<Target>> m_targets;
		std::unordered_map<DWORD, ULONGLONG> m_finished;
	};
}
