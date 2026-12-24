#include "ParaEngine.h"
#include "Framework/Interface/Render/IRenderDevice.h"
#include "Framework/Interface/Render/IRenderWindow.h"
#include "webgpu/RenderContextWebGPU.h"
#include "webgpu/RenderDeviceWebGPU.h"
#include "webgpu/WebGPULoader.h"
#include <cstdio>
#include <cstring>
#include <memory>

using namespace ParaEngine;

namespace
{
	class TestWindow final : public IRenderWindow
	{
	public:
		unsigned width = 64, height = 64;
		HWND hwnd = CreateWindowW(L"STATIC", L"WebGPU startup test", WS_POPUP, 0, 0,
			width, height, nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
		~TestWindow() override { if (hwnd) DestroyWindow(hwnd); }
		unsigned GetWidth() const override { return width; }
		unsigned GetHeight() const override { return height; }
		float GetScaleX() const override { return 1; }
		float GetScaleY() const override { return 1; }
		intptr_t GetNativeHandle() const override { return reinterpret_cast<intptr_t>(hwnd); }
	};

	bool CheckFrame(IRenderDevice& device, const TestWindow& window, bool resized)
	{
		// Distinct endpoint colors also work with sRGB surfaces. Read the
		// acquired back buffer before Present releases it to the compositor.
		const auto color = resized ? Color4f(0, 1, 0, 1) : Color4f(1, 0, 0, 1);
		unsigned char rgba[4] = {};
		if (device.GetBackBufferWidth() != window.width || device.GetBackBufferHeight() != window.height ||
			!device.BeginScene() || !device.SetClearColor(color) || !device.Clear(true, true, false) ||
			!device.EndScene() || !device.ReadPixels(window.width / 2, window.height / 2, 1, 1, rgba))
			return false;
		std::printf("WebGPU %ux%u RGBA=%u,%u,%u,%u\n", window.width, window.height,
			unsigned(rgba[0]), unsigned(rgba[1]), unsigned(rgba[2]), unsigned(rgba[3]));
		return device.Present() && device.CheckDeviceError() &&
			rgba[0] == (resized ? 0 : 255) && rgba[1] == (resized ? 255 : 0) &&
			rgba[2] == 0 && rgba[3] == 255;
	}

	bool RejectTimedOutFrame(RenderDeviceWebGPU& device, const TestWindow& window)
	{
		// Re-run initialization on the real device. Replace just this test
		// device's acquisition callback so no driver reset is required.
		auto& dispatch = const_cast<WebGPUDispatch&>(device.GetWGPU());
		auto acquire = dispatch.wgpuSurfaceGetCurrentTexture;
		static int attempts;
		attempts = 0;
		dispatch.wgpuSurfaceGetCurrentTexture = [](WGPUSurface, WGPUSurfaceTexture* frame) {
			++attempts;
			frame->texture = nullptr;
			frame->status = WGPUSurfaceGetCurrentTextureStatus_Timeout;
		};
		const bool initialized = device.Initialize(window.width, window.height, true);
		dispatch.wgpuSurfaceGetCurrentTexture = acquire;
		return !initialized && attempts == 1;
	}
}

int main(int argc, char** argv)
{
	std::setvbuf(stdout, nullptr, _IONBF, 0);
	const bool required = argc == 2 && !std::strcmp(argv[1], "--require-hardware");
	const bool unavailable = argc == 2 && !std::strcmp(argv[1], "--expect-unavailable");
	if (argc != 1 && !required && !unavailable) return 1;
	for (int run = 0; run < 2; ++run)
	{
		TestWindow window;
		if (!window.hwnd) return 1;
		RenderConfiguration cfg;
		cfg.renderWindow = &window;
		cfg.screenWidth = window.width;
		cfg.screenHeight = window.height;
		cfg.adapterPolicy = ERHIAdapterPolicy::HardwareOnly;
		cfg.allowSoftwareFallback = false;
		cfg.allowBackendFallback = false;
		std::unique_ptr<IRenderContext> context(CreateRenderContextWebGPU());
		if (!context || context->GetBackendType() != ERHIBackend::WebGPU) return 1;
		std::unique_ptr<IRenderDevice> device(context->CreateDevice(cfg));
		if (unavailable)
		{
			if (device) return 1;
			continue;
		}
		if (!device)
		{
			// Never skip an initialization failure with a loadable runtime,
			// or a failure to recreate a previously working device.
			if (!required && !run)
			{
				WebGPUDispatch runtime;
				if (!runtime.Load())
				{
					std::puts("SKIP no compatible desktop WebGPU runtime");
					return 77;
				}
				runtime.Unload();
			}
			std::fprintf(stderr, "WebGPU hardware device creation failed on run %d\n", run + 1);
			return 1;
		}
		const auto& caps = device->GetCaps();
		const auto* name = caps.adapterName;
		std::printf("WebGPU run=%d adapter=%s software=%d\n", run + 1, name ? name : "", caps.isSoftwareAdapter);
		if (device->GetBackendType() != ERHIBackend::WebGPU || caps.backend != ERHIBackend::WebGPU ||
			caps.isSoftwareAdapter || !name || !*name || !std::strcmp(name, "Unknown") ||
			!std::strcmp(name, "WebGPU Adapter") || !CheckFrame(*device, window, false))
			return 1;
		window.width = cfg.screenWidth = 96;
		window.height = cfg.screenHeight = 80;
		if (!SetWindowPos(window.hwnd, nullptr, 0, 0, window.width, window.height,
			SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE) ||
			!context->ResetDevice(device.get(), cfg) || !CheckFrame(*device, window, true))
			return 1;
		// ForceRender can flush multiple times before the next Present.
		for (int i = 0; i < 6; ++i)
		{
			unsigned char rgba[4] = {};
			if (!device->Clear(true, true, false) || !device->ReadPixels(0, 0, 1, 1, rgba))
				return 1;
			device->Flush();
		}
		if (!device->Present()) return 1;
		// Exercise the ordinary submit path without a synchronizing readback.
		if (!device->BeginScene() || !device->Clear(true, true, false) ||
			!device->EndScene() || !device->Present() || !device->CheckDeviceError())
			return 1;
		if (run == 0 && !RejectTimedOutFrame(static_cast<RenderDeviceWebGPU&>(*device), window))
			return 1;
	}
	std::puts(unavailable ? "PASS WebGPU unavailable on both attempts" :
		"PASS WebGPU hardware first frame, present, resize, timeout rejection and recreation");
	return 0;
}
