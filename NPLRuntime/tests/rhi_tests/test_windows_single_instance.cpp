#include "WindowsSingleInstance.h"
#include <cstdio>
#include <string>

using namespace ParaEngine::WindowsSingleInstance;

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
	const char* course = R"(mc="true" palakaedu://cmd%2Floadworld%20530%20single=%22true%22)";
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

int main()
{
	const struct { const char* args; bool forward; } cases[] = {
		{R"(mc="true" palakaedu://protocol%3D%22palakaedu%22%20cmd%2Floadworld%20530%20single=%22true%22)", true},
		{R"(mc="true" "palakaedu://cmd%2Floadworld%20530%20single=%22true%22")", true},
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
	return 0;
}
