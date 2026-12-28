#include "WindowsSingleInstance.h"
#include <cstdio>
#include <cstring>
#include <string>

using namespace ParaEngine::WindowsSingleInstance;

static constexpr char course[] = R"(mc="true" "palakaedu://cmd%2Floadworld%20530%20single=%22true%22/")";

// Use a private window class so a running game cannot affect the test.
static bool CheckProtocolWindows()
{
	const std::wstring name = L"ProtocolTest-" + std::to_wstring(GetCurrentProcessId());
	WNDCLASSW wc = {};
	wc.hInstance = GetModuleHandleW(nullptr);
	wc.lpfnWndProc = DefWindowProcW;
	wc.lpszClassName = name.c_str();
	if (!RegisterClassW(&wc))
		return false;
	auto create = [&](const char* mc, const char* channel) {
		HWND window = CreateWindowW(name.c_str(), L"", WS_POPUP, 0, 0, 1, 1, nullptr, nullptr, wc.hInstance, nullptr);
		MarkWindow(window, mc, channel);
		return window;
	};
	auto target = [&](const char* args) {
		return FindWindowForClient(ProtocolTarget(args), name.c_str());
	};
	const char* haqi = R"(single="true" haqi://nid=1234)";
	HWND game = create("false", nullptr);
	bool ok = game && target(course) == nullptr && target(haqi) == game;
	HWND edu = create("true", "431");
	HWND community = create("true", nullptr);
	HWND ai = create("true", "shenzhen_ai5");
	ok = ok && edu && community && ai && target(course) == edu && target(haqi) == game &&
		target("paraenginearies://nid=1234") == game && target("paracraft://cmd/loadworld/530") == community &&
		target(R"(mc="true" "palakaai://cmd%2Floadworld%20530%20single=%22true%22")") == ai;
	DestroyWindow(game);
	DestroyWindow(edu);
	ok = ok && !target(haqi) && !target(course);
	DestroyWindow(community);
	DestroyWindow(ai);
	UnregisterClassW(name.c_str(), wc.hInstance);
	return ok;
}

static LRESULT CALLBACK ReceiveCourse(HWND window, UINT message, WPARAM wParam, LPARAM lParam)
{
	if (message == WM_COPYDATA)
	{
		const auto data = reinterpret_cast<const COPYDATASTRUCT*>(lParam);
		if (data->dwData != 40061 || data->cbData != sizeof(course) || std::memcmp(data->lpData, course, sizeof(course)))
			return 0;
		SetPropW(window, L"ReceivedCourse", reinterpret_cast<HANDLE>(1));
		return GetCurrentProcessId();
	}
	if (message == WM_TIMER)
	{
		DestroyWindow(window);
		return 0;
	}
	if (message == WM_DESTROY)
	{
		PostQuitMessage(0);
		return 0;
	}
	return DefWindowProcW(window, message, wParam, lParam);
}

static int RunEducationWindow(const wchar_t* name, const wchar_t* title)
{
	WNDCLASSW wc = {};
	wc.hInstance = GetModuleHandleW(nullptr);
	wc.lpfnWndProc = ReceiveCourse;
	wc.lpszClassName = name;
	if (!RegisterClassW(&wc))
		return 1;
	// Both windows are hidden. Put the other installation in the topmost band
	// at creation so window enumeration encounters it before the local one.
	const DWORD style = std::wstring_view(title) == L"older" ? WS_EX_TOPMOST : 0;
	HWND window = CreateWindowExW(style, name, title, WS_POPUP, 0, 0, 1, 1, nullptr, nullptr, wc.hInstance, nullptr);
	if (!window || !SetTimer(window, 1, 30000, nullptr)) // Bound the lifetime if the test runner exits early.
		return 1;
	MarkWindow(window, "true", "431");
	MSG msg;
	while (GetMessageW(&msg, nullptr, 0, 0) > 0)
		DispatchMessageW(&msg);
	return 0;
}

struct EducationWindow
{
	HANDLE process = nullptr;
	DWORD pid = 0;
	HWND window = nullptr;

	bool Start(const std::wstring& image, const std::wstring& name, const wchar_t* title)
	{
		auto command = L"\"" + image + L"\" --education-window " + name + L" " + title;
		STARTUPINFOW startup = {sizeof(startup)};
		PROCESS_INFORMATION child = {};
		if (!CreateProcessW(image.c_str(), command.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW,
			nullptr, nullptr, &startup, &child))
			return false;
		CloseHandle(child.hThread);
		process = child.hProcess;
		pid = child.dwProcessId;
		const auto deadline = GetTickCount64() + 10000;
		while (GetTickCount64() < deadline && WaitForSingleObject(process, 10) == WAIT_TIMEOUT)
		{
			HWND found = FindWindowW(name.c_str(), title);
			DWORD owner = 0;
			if (found && GetWindowThreadProcessId(found, &owner) && owner == pid && GetPropW(found, ProtocolProperty))
			{
				window = found;
				return true;
			}
		}
		return false;
	}

	~EducationWindow()
	{
		if (process)
		{
			if (window)
				PostMessageW(window, WM_CLOSE, 0, 0);
			WaitForSingleObject(process, 3000);
			CloseHandle(process);
		}
	}
};

static bool SendCourseToInstallation(const std::wstring& image, const std::wstring& copy)
{
	const auto name = L"EducationProtocolTest-" + std::to_wstring(GetCurrentProcessId());
	EducationWindow other, local;
	const auto client = ProtocolTarget(course);
	if (client != Client::PalakaEdu || !HasSingleInstanceFlag(course))
		return false;
	if (!other.Start(copy, name, L"older"))
	{
		std::fprintf(stderr, "Could not create the other installation's window (%lu)\n", GetLastError());
		return false;
	}
	if (FindWindowForClient(client, name.c_str()))
	{
		std::fprintf(stderr, "The other installation intercepted the cold start\n");
		return false;
	}
	if (!local.Start(image, name, L"current"))
	{
		std::fprintf(stderr, "Could not create the local installation's window (%lu)\n", GetLastError());
		return false;
	}
	if (FindWindowForClient(Client::Any, name.c_str()) != other.window)
	{
		std::fprintf(stderr, "Could not put the other installation first in the test\n");
		return false;
	}
	const auto target = FindWindowForClient(client, name.c_str());
	COPYDATASTRUCT data = {40061, sizeof(course), const_cast<char*>(course)};
	DWORD_PTR receipt = 0;
	return target == local.window && SendMessageTimeoutW(target, WM_COPYDATA, 0, reinterpret_cast<LPARAM>(&data),
		SMTO_ABORTIFHUNG, 3000, &receipt) && receipt == local.pid &&
		GetPropW(local.window, L"ReceivedCourse") && !GetPropW(other.window, L"ReceivedCourse");
}

static bool CheckEducationInstallations()
{
	wchar_t path[32768];
	const auto length = GetModuleFileNameW(nullptr, path, _countof(path));
	if (!length || length == _countof(path))
		return false;
	const std::wstring image(path, length);
	const auto slash = image.rfind(L'\\');
	if (slash == std::wstring::npos)
		return false;
	const auto dir = image.substr(0, slash + 1) + L"Old \u6559\u80b2 " + std::to_wstring(GetCurrentProcessId());
	const auto copy = dir + image.substr(slash);
	if (!CreateDirectoryW(dir.c_str(), nullptr))
		return false;
	const bool copied = CopyFileW(image.c_str(), copy.c_str(), TRUE);
	if (!copied)
		std::fprintf(stderr, "Could not copy the test executable (%lu)\n", GetLastError());
	const bool ok = copied && SendCourseToInstallation(image, copy);
	if (copied && !DeleteFileW(copy.c_str()))
	{
		std::fprintf(stderr, "Could not remove the test executable (%lu)\n", GetLastError());
		return false;
	}
	return RemoveDirectoryW(dir.c_str()) && ok;
}

int wmain(int argc, wchar_t** argv)
{
	if (argc == 4 && std::wstring_view(argv[1]) == L"--education-window")
		return RunEducationWindow(argv[2], argv[3]);
	const struct { const char* args; bool forward; } cases[] = {
		{R"(mc="true" palakaedu://protocol%3D%22palakaedu%22%20cmd%2Floadworld%20530%20single=%22true%22)", true},
		{R"(mc="true" "palakaedu://cmd%2Floadworld%20530%20single=%22true%22")", true},
		{course, true},
		{"palakaedu://cmd%2Floadworld%20530%20single=%22true%22/", true},
		{R"("palakaedu://cmd/loadworld/530%20single=true/")", true},
		{"palakaedu://single=true/", true},
		{R"(palakaai://cmd%2Fedu_do_works%20e30%3D%20single="true")", true},
		{"paracraft://cmd/loadworld/530%20single=true", true},
		{R"(single="true" mc="true")", true},
		{u8"world=\"D:/My Worlds/\u6211\u7684\u4e16\u754c.p3d\" single=\"true\"", true},
		{u8"single=\"true\" world=\"D:/\u5b66\u751f \u4f5c\u54c1.p3d\"", true},
		{u8"world=\"D:/My Worlds/\u6211\u7684\u4e16\u754c.p3d\"", false},
		{"mc=true single=true", true},
		{"mc=true single=%22true%22", true},
		{R"(mc="true" debug="main" paracraft://cmd/loadworld/530)", false},
		{"palakaedu://cmd%2Floadworld%20530%20single=%22false%22", false},
		{R"("palakaedu://cmd/loadworld/530%20single=%22false%22/")", false},
		{R"("palakaedu://cmd/loadworld/530%20single=%22true%22//")", false},
		{R"("palakaedu://cmd/loadworld/530%20single=true/path")", false},
		{"palakaedu://cmd/loadworld/530%20single=true/%20path", false},
		{R"("palakaedu://cmd/loadworld/530%20single=true/" single=false)", false},
		{"mc=true single=true/", false},
		{"palakaedu://cmd%2Floadworld%20530%20single=true single=false", false},
		{"asksingle=true", false},
		{"mc=true single=trueX", false},
		{"paracraft://cmd/loadworld/530?single=true", false},
	};
	for (const auto& test : cases)
	{
		if (HasSingleInstanceFlag(test.args) != test.forward)
		{
			std::fprintf(stderr, "Unexpected single-instance decision for %s\n", test.args);
			return 1;
		}
	}
	if (!CheckProtocolWindows())
	{
		std::fprintf(stderr, "Haqi and Paracraft protocol windows were not isolated\n");
		return 1;
	}
	if (!CheckEducationInstallations())
	{
		std::fprintf(stderr, "Education protocol did not reach the matching installation\n");
		return 1;
	}
	return 0;
}
