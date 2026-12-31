#pragma once
#include "Framework/Interface/Render/IRenderWindow.h"

// A real, non-visible Win32 surface exercises WSI on both architectures.
class HiddenTestWindow final : public ParaEngine::IRenderWindow
{
public:
	unsigned width = 96, height = 64;
	HWND hwnd = CreateWindowW(L"STATIC", L"ParaRHI rendering test", WS_POPUP, 0, 0,
		width, height, nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
	~HiddenTestWindow() override { if (hwnd) DestroyWindow(hwnd); }
	unsigned GetWidth() const override { return width; }
	unsigned GetHeight() const override { return height; }
	float GetScaleX() const override { return 1; }
	float GetScaleY() const override { return 1; }
	intptr_t GetNativeHandle() const override { return reinterpret_cast<intptr_t>(hwnd); }
};
