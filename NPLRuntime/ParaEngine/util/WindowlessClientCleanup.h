#pragma once

// Shared with the standalone launchers. Keep the vendored copies identical.
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <Windows.h>
#include <TlHelp32.h>
#include <cwchar>
#include <cstring>
#include <memory>
#include <string>
#include <unordered_map>
#include <unordered_set>

namespace ParaEngine
{
    // A missing window alone is not evidence of a dead client. Require an exact
    // image path, the same logon session, startup grace and continuous CPU/I/O
    // inactivity. Retain handles and creation times instead of trusting a PID.
    class WindowlessClientCleanup
    {
    public:
        struct Policy
        {
            ULONGLONG observeMs = 30000;
            ULONGLONG startupMs = 60000;
            ULONGLONG maxPollGapMs = 3000;
            ULONGLONG exitMs = 5000;
        };
        struct Status
        {
            int live = 0;
            int protectedClients = 0;
            int unverified = 0;
            int closed = 0;
            int failed = 0;
            DWORD lastError = ERROR_SUCCESS;
        };

        WindowlessClientCleanup() : WindowlessClientCleanup(Image(GetCurrentProcess()), Policy()) {}
        explicit WindowlessClientCleanup(const Policy& policy) : WindowlessClientCleanup(Image(GetCurrentProcess()), policy) {}
        explicit WindowlessClientCleanup(const std::wstring& image) : WindowlessClientCleanup(image, Policy()) {}
        WindowlessClientCleanup(const std::wstring& image, const Policy& policy)
            : m_image(Canonical(image)), m_policy(policy)
        {
            if (!ProcessIdToSessionId(GetCurrentProcessId(), &m_session)) m_image.clear();
            const auto slash = m_image.find_last_of(L"\\/");
            m_name = m_image.substr(slash == std::wstring::npos ? 0 : slash + 1);
        }
        const Status& GetStatus() const { return m_status; }
        int Pending() const { return static_cast<int>(m_targets.size()); }

        void Poll()
        {
            m_status.live = m_status.protectedClients = m_status.unverified = 0;
            if (m_image.empty()) { ++m_status.unverified; Fail(ERROR_INVALID_NAME); return; }
            const ULONGLONG now = GetTickCount64();
            for (auto it = m_targets.begin(); it != m_targets.end();)
            {
                const DWORD result = WaitForSingleObject(it->second->process.value, 0);
                if (result == WAIT_OBJECT_0)
                {
                    ++m_status.closed;
                    it = m_targets.erase(it);
                }
                else if (result == WAIT_FAILED || (it->second->terminating && now - it->second->since >= m_policy.exitMs))
                {
                    Fail(result == WAIT_FAILED ? GetLastError() : WAIT_TIMEOUT);
                    m_rejected[it->first] = it->second->created;
                    it = m_targets.erase(it);
                }
                else ++it;
            }

            Handle snapshot(CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0));
            if (!snapshot.Valid()) { ++m_status.unverified; Fail(GetLastError()); return; }
            std::unordered_map<DWORD, std::unique_ptr<Target>> clients;
            PROCESSENTRY32W entry = {};
            entry.dwSize = sizeof(entry);
            if (!Process32FirstW(snapshot.value, &entry)) { ++m_status.unverified; Fail(GetLastError()); return; }
            do
            {
                const DWORD pid = entry.th32ProcessID;
                if (pid == GetCurrentProcessId() || _wcsicmp(entry.szExeFile, m_name.c_str()) != 0) continue;
                DWORD session = 0;
                if (!ProcessIdToSessionId(pid, &session)) { ++m_status.unverified; continue; }
                if (session != m_session) continue;
                std::unique_ptr<Target> client(new Target());
                client->process.value = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION | SYNCHRONIZE, FALSE, pid);
                if (!client->process.Valid())
                {
                    if (GetLastError() != ERROR_INVALID_PARAMETER) ++m_status.unverified;
                    continue;
                }
                const std::wstring path = Image(client->process.value);
                if (path.empty()) { ++m_status.unverified; continue; }
                if (_wcsicmp(Canonical(path).c_str(), m_image.c_str()) != 0) continue;
                if (WaitForSingleObject(client->process.value, 0) == WAIT_OBJECT_0) continue;
                ++m_status.live;
                if (!Sample(client->process.value, *client)) { ++m_status.unverified; continue; }
                clients.emplace(pid, std::move(client));
            } while (Process32NextW(snapshot.value, &entry));

            Windows windows;
            for (const auto& client : clients) windows.candidates.insert(client.first);
            if (!EnumWindows(CollectWindow, reinterpret_cast<LPARAM>(&windows)))
            {
                ++m_status.unverified;
                Fail(GetLastError());
                return;
            }
            FILETIME clock;
            GetSystemTimeAsFileTime(&clock);
            const ULONGLONG wallTime = Time(clock);
            for (auto& client : clients)
            {
                const DWORD pid = client.first;
                Target& sample = *client.second;
                auto existing = m_targets.find(pid);
                if (existing != m_targets.end() && existing->second->terminating) continue;
                if (windows.protectedPids.count(pid))
                {
                    ++m_status.protectedClients;
                    m_targets.erase(pid);
                    continue;
                }
                if (m_rejected.count(pid) && m_rejected.at(pid) == sample.created) continue;
                if (existing == m_targets.end() || existing->second->created != sample.created)
                {
                    sample.since = sample.lastPoll = now;
                    m_targets[pid] = std::move(client.second);
                    continue;
                }
                Target& target = *existing->second;
                if (now - target.lastPoll > m_policy.maxPollGapMs || !SameActivity(target, sample)) target.since = now;
                target.lastPoll = now;
                target.cpu = sample.cpu;
                target.io = sample.io;
                if (wallTime < target.created || (wallTime - target.created) / 10000 < m_policy.startupMs ||
                    now - target.since < m_policy.observeMs) continue;

                // Recheck windows and activity immediately before requesting termination.
                Windows fresh;
                fresh.candidates.insert(pid);
                if (!EnumWindows(CollectWindow, reinterpret_cast<LPARAM>(&fresh)))
                {
                    ++m_status.unverified;
                    continue;
                }
                Target finalSample;
                if (fresh.protectedPids.count(pid) || !Sample(target.process.value, finalSample) ||
                    !SameActivity(target, finalSample))
                {
                    m_targets.erase(pid);
                    continue;
                }
                Handle terminate(OpenProcess(PROCESS_TERMINATE | PROCESS_QUERY_LIMITED_INFORMATION | SYNCHRONIZE, FALSE, pid));
                Target identity;
                if (!terminate.Valid() || !Sample(terminate.value, identity) || identity.created != target.created ||
                    _wcsicmp(Canonical(Image(terminate.value)).c_str(), m_image.c_str()) != 0)
                {
                    Fail(terminate.Valid() ? ERROR_INVALID_DATA : GetLastError());
                    m_rejected[pid] = target.created;
                    m_targets.erase(pid);
                    continue;
                }
                if (!TerminateProcess(terminate.value, ERROR_PROCESS_ABORTED))
                {
                    const DWORD error = GetLastError();
                    if (WaitForSingleObject(target.process.value, 0) != WAIT_OBJECT_0) Fail(error);
                    else ++m_status.closed;
                    m_rejected[pid] = target.created;
                    m_targets.erase(pid);
                    continue;
                }
                target.terminating = true;
                target.since = now;
            }
        }

    private:
        struct Handle
        {
            HANDLE value;
            explicit Handle(HANDLE handle = nullptr) : value(handle) {}
            ~Handle() { if (Valid()) CloseHandle(value); }
            bool Valid() const { return value && value != INVALID_HANDLE_VALUE; }
            Handle(const Handle&) = delete;
            Handle& operator=(const Handle&) = delete;
        };
        struct Target
        {
            Handle process;
            ULONGLONG created = 0, cpu = 0, since = 0, lastPoll = 0;
            IO_COUNTERS io = {};
            bool terminating = false;
        };
        struct Windows
        {
            std::unordered_set<DWORD> candidates, protectedPids;
        };
        static BOOL CALLBACK CollectWindow(HWND window, LPARAM parameter)
        {
            auto& windows = *reinterpret_cast<Windows*>(parameter);
            DWORD pid = 0;
            GetWindowThreadProcessId(window, &pid);
            if (!windows.candidates.count(pid) || windows.protectedPids.count(pid)) return TRUE;
            // Minimized and owned visible windows protect the whole client too.
            if (IsWindowVisible(window)) windows.protectedPids.insert(pid);
            else
            {
                DWORD_PTR result = 0;
                if (SendMessageTimeoutW(window, WM_NULL, 0, 0, SMTO_ABORTIFHUNG | SMTO_BLOCK | SMTO_ERRORONEXIT, 50, &result))
                    windows.protectedPids.insert(pid);
            }
            return TRUE;
        }
        static ULONGLONG Time(const FILETIME& value)
        {
            return (static_cast<ULONGLONG>(value.dwHighDateTime) << 32) | value.dwLowDateTime;
        }
        static bool Sample(HANDLE process, Target& target)
        {
            FILETIME created, exited, kernel, user;
            if (!GetProcessTimes(process, &created, &exited, &kernel, &user) || !GetProcessIoCounters(process, &target.io)) return false;
            target.created = Time(created);
            target.cpu = Time(kernel) + Time(user);
            return true;
        }
        static bool SameActivity(const Target& a, const Target& b)
        {
            return a.created == b.created && a.cpu == b.cpu && std::memcmp(&a.io, &b.io, sizeof(a.io)) == 0;
        }
        static std::wstring Image(HANDLE process)
        {
            wchar_t path[32768];
            DWORD size = sizeof(path) / sizeof(path[0]);
            return QueryFullProcessImageNameW(process, 0, path, &size) ? std::wstring(path, size) : std::wstring();
        }
        static std::wstring Canonical(const std::wstring& path)
        {
            if (path.empty()) return path;
            wchar_t full[32768];
            const DWORD size = GetFullPathNameW(path.c_str(), sizeof(full) / sizeof(full[0]), full, nullptr);
            if (!size || size >= sizeof(full) / sizeof(full[0])) return std::wstring();
            Handle file(CreateFileW(full, 0, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, 0, nullptr));
            wchar_t finalPath[32768];
            const DWORD length = file.Valid() ? GetFinalPathNameByHandleW(file.value, finalPath, sizeof(finalPath) / sizeof(finalPath[0]), FILE_NAME_NORMALIZED) : 0;
            std::wstring result = length && length < sizeof(finalPath) / sizeof(finalPath[0]) ? std::wstring(finalPath, length) : std::wstring(full, size);
            if (result.compare(0, 4, L"\\\\?\\") == 0) result.erase(0, 4);
            return result;
        }
        void Fail(DWORD error) { ++m_status.failed; m_status.lastError = error; }
        std::wstring m_image, m_name;
        Policy m_policy;
        DWORD m_session = 0;
        Status m_status;
        std::unordered_map<DWORD, std::unique_ptr<Target>> m_targets;
        std::unordered_map<DWORD, ULONGLONG> m_rejected;
    };

    // Poll on a launcher timer or its apply worker, before changing any file.
    // Visible or responsive hidden clients are never terminated by this gate.
    class ClientUpdateGate
    {
    public:
        enum class Result { Pending, Ready, Blocked };
        explicit ClientUpdateGate(const std::wstring& executable)
            : ClientUpdateGate(executable, WindowlessClientCleanup::Policy(), 95000) {}
        ClientUpdateGate(const std::wstring& executable, const WindowlessClientCleanup::Policy& policy, ULONGLONG timeoutMs)
            : m_cleanup(executable, policy), m_started(GetTickCount64()), m_timeout(timeoutMs)
        {
            const auto slash = executable.find_last_of(L"\\/");
            m_dll = executable.substr(0, slash == std::wstring::npos ? 0 : slash + 1) + L"ParaEngineClient.dll";
        }
        const WindowlessClientCleanup::Status& GetStatus() const { return m_cleanup.GetStatus(); }
        DWORD LastError() const { return m_error; }
        Result Poll()
        {
            m_cleanup.Poll();
            const auto& status = m_cleanup.GetStatus();
            if (status.protectedClients) { m_error = ERROR_SHARING_VIOLATION; return Result::Blocked; }
            if (status.unverified || status.failed) { m_error = status.lastError ? status.lastError : ERROR_ACCESS_DENIED; return Result::Blocked; }
            if (!status.live && !m_cleanup.Pending())
            {
                // Preserve the updater's support for read-only installation files.
                // Probe write/delete access, then restore the attribute before apply.
                const DWORD attributes = GetFileAttributesW(m_dll.c_str());
                const bool readOnly = attributes != INVALID_FILE_ATTRIBUTES && (attributes & FILE_ATTRIBUTE_READONLY) != 0;
                if (readOnly && !SetFileAttributesW(m_dll.c_str(), attributes & ~FILE_ATTRIBUTE_READONLY))
                { m_error = GetLastError(); return Result::Blocked; }
                HANDLE file = CreateFileW(m_dll.c_str(), GENERIC_READ | GENERIC_WRITE | DELETE, 0, nullptr, OPEN_EXISTING, 0, nullptr);
                m_error = file == INVALID_HANDLE_VALUE ? GetLastError() : ERROR_SUCCESS;
                if (file != INVALID_HANDLE_VALUE) CloseHandle(file);
                if (readOnly && !SetFileAttributesW(m_dll.c_str(), attributes))
                { m_error = GetLastError(); return Result::Blocked; }
                if (!m_error) return Result::Ready;
                if (m_error == ERROR_FILE_NOT_FOUND || m_error == ERROR_PATH_NOT_FOUND) { m_error = ERROR_SUCCESS; return Result::Ready; }
                return Result::Blocked;
            }
            if (GetTickCount64() - m_started >= m_timeout) { m_error = WAIT_TIMEOUT; return Result::Blocked; }
            return Result::Pending;
        }
    private:
        WindowlessClientCleanup m_cleanup;
        std::wstring m_dll;
        ULONGLONG m_started, m_timeout;
        DWORD m_error = ERROR_SUCCESS;
    };
}
