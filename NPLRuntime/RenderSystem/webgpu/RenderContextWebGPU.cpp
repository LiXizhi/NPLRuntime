#include "ParaEngine.h"
#include "RenderContextWebGPU.h"
#include "RenderDeviceWebGPU.h"
#include "WebGPURequest.h"
#include "Framework/Interface/Render/IRenderWindow.h"

#if defined(_WIN32)
#include <windows.h>
#endif

#include <cstring>
#include <algorithm>
#include <cctype>
#include <string>
#include <vector>

namespace ParaEngine
{
	namespace
	{
		struct AdapterReqState
		{
			bool done = false;
			WGPURequestAdapterStatus status = WGPURequestAdapterStatus_Error;
			WGPUAdapter adapter = nullptr;
			std::string message;
		};

		struct DeviceReqState
		{
			bool done = false;
			WGPURequestDeviceStatus status = WGPURequestDeviceStatus_Error;
			WGPUDevice device = nullptr;
			std::string message;
		};

#if defined(__EMSCRIPTEN__) && defined(EM_JS_DEPS)
		// The browser bindings call getContext directly. A missing canvas or a browser
		// exception must leave the registry free to try WebGL on this page.
		EM_JS_DEPS(paraWgpuSurface, "wgpuInstanceCreateSurface");
		EM_JS(WGPUSurface, TryCreateCanvasSurface, (WGPUInstance instance, const WGPUSurfaceDescriptor* desc), {
			try {
				return _wgpuInstanceCreateSurface(instance, desc);
			} catch (error) {
				console.warn("[ParaRHI-WebGPU] Canvas context unavailable", error);
				return 0;
			}
		});

#endif

#if defined(WGPUINTERNAL_HAVE_EMDAWNWEBGPU_HEADER)
		// Older browsers expose WebGPU but reject the D3DCOLOR vertex format.
		// It has no adapter feature flag, so test it before WebGPU claims the canvas.
		EM_ASYNC_JS(int, CanRenderPackedVertexColors, (WGPUDevice device), {
			let timer;
			try {
				const gpu = WebGPU.getJsObject(device);
				const module = gpu.createShaderModule({
					code: "@vertex fn vs(@location(0) color: vec4<f32>) -> @builtin(position) vec4<f32> { return color; }"
				});
				const pipeline = gpu.createRenderPipelineAsync({
					layout: "auto",
					vertex: {
						module: module, entryPoint: "vs",
						buffers: [{arrayStride: 4, attributes: [{shaderLocation: 0, offset: 0, format: "unorm8x4-bgra"}]}]
					},
					depthStencil: {format: "depth24plus", depthWriteEnabled: true, depthCompare: "always"}
				});
				await Promise.race([
					gpu.lost.then(info => { throw new Error("Device lost: " + info.reason); }),
					pipeline,
					new Promise((_, reject) => {
						timer = setTimeout(() => reject(new Error("Pipeline timeout")), 5000);
					})
				]);
				return 1;
			} catch (error) {
				console.warn("[ParaRHI-WebGPU] Packed vertex color pipeline unavailable", error);
				return 0;
			} finally {
				clearTimeout(timer);
			}
		});

#endif

#if defined(__EMSCRIPTEN__)
		EM_JS(int, BeginCanvasValidation, (WGPUDevice device), {
			try {
				const gpu = WebGPU.getJsObject ? WebGPU.getJsObject(device) : WebGPU.mgrDevice.get(device);
				gpu.pushErrorScope('validation');
				return 1;
			} catch (error) {
				console.warn("[ParaRHI-WebGPU] Canvas validation unavailable", error);
				return 0;
			}
		});

		// Validation is asynchronous. Only yield after the first canvas command
		// buffer has been submitted and its presentation texture released.
		EM_ASYNC_JS(int, CheckCanvasSubmission, (WGPUDevice device), {
			let timer;
			try {
				const gpu = WebGPU.getJsObject ? WebGPU.getJsObject(device) : WebGPU.mgrDevice.get(device);
				const [error] = await Promise.race([
					gpu.lost.then(info => { throw new Error("Device lost: " + info.reason); }),
					Promise.all([gpu.popErrorScope(), gpu.queue.onSubmittedWorkDone()]),
					new Promise((_, reject) => {
						timer = setTimeout(() => reject(new Error("Canvas submission timeout")), 5000);
					})
				]);
				if (error) throw error;
				return 1;
			} catch (error) {
				console.warn("[ParaRHI-WebGPU] Canvas submission failed", error);
				return 0;
			} finally {
				clearTimeout(timer);
			}
		});

#endif

#if defined(WGPUINTERNAL_HAVE_EMDAWNWEBGPU_HEADER)
		void OnAdapterRequested(WGPURequestAdapterStatus status, WGPUAdapter adapter, WGPUStringView message, void* userdata, void* /*userdata2*/)
#else
		void WGPU_CALL OnAdapterRequested(WGPURequestAdapterStatus status, WGPUAdapter adapter, const char* message, void* userdata)
#endif
		{
			auto* st = WebGPURequest<AdapterReqState>::Resolve(userdata);
			if (!st)
			{
#if defined(__EMSCRIPTEN__)
				if (adapter)
					::wgpuAdapterRelease(adapter);
#endif
				return;
			}
			st->status = status;
			st->adapter = adapter;
			st->message = ParaWgpuStringViewToStd(message);
			st->done = true;
		}

#if defined(WGPUINTERNAL_HAVE_EMDAWNWEBGPU_HEADER)
		void OnDeviceRequested(WGPURequestDeviceStatus status, WGPUDevice device, WGPUStringView message, void* userdata, void* /*userdata2*/)
#else
		void WGPU_CALL OnDeviceRequested(WGPURequestDeviceStatus status, WGPUDevice device, const char* message, void* userdata)
#endif
		{
			auto* st = WebGPURequest<DeviceReqState>::Resolve(userdata);
			if (!st)
			{
#if defined(__EMSCRIPTEN__)
				if (device)
				{
					::wgpuDeviceDestroy(device);
					::wgpuDeviceRelease(device);
				}
#endif
				return;
			}
			st->status = status;
			st->device = device;
			st->message = ParaWgpuStringViewToStd(message);
			st->done = true;
		}

#if defined(WGPUINTERNAL_HAVE_EMDAWNWEBGPU_HEADER)
		void OnUncapturedWebGPUError(WGPUDevice const* /*device*/, WGPUErrorType type, WGPUStringView message, void* /*userdata1*/, void* /*userdata2*/)
		{
			const std::string msg = ParaWgpuStringViewToStd(message);
			OUTPUT_LOG("[ParaRHI-WebGPU] Uncaptured error (type=%u): %s\n",
				static_cast<unsigned>(type),
				msg.empty() ? "(no message)" : msg.c_str());
		}
#else
		void WGPU_CALL OnUncapturedWebGPUError(WGPUErrorType type, const char* message, void* userdata)
		{
#if !defined(__EMSCRIPTEN__)
			if (userdata)
				static_cast<std::atomic<bool>*>(userdata)->store(true);
#endif
			OUTPUT_LOG("[ParaRHI-WebGPU] Uncaptured error (type=%u): %s\n",
				static_cast<unsigned>(type),
				message ? message : "(no message)");
		}
#endif
	}

	IRenderContext* CreateRenderContextWebGPU()
	{
		return new RenderContextWebGPU();
	}

	IRenderDevice* RenderContextWebGPU::CreateDevice(const RenderConfiguration& cfg)
	{
		if (!cfg.renderWindow)
		{
			OUTPUT_LOG("[ParaRHI-WebGPU] CreateDevice called with null renderWindow\n");
			return nullptr;
		}

		WebGPUDispatch wgpu;
		if (!wgpu.Load())
		{
			OUTPUT_LOG("[ParaRHI-WebGPU] WebGPU runtime/navigator.gpu not available; falling back to next ParaRHI backend.\n");
			return nullptr;
		}

		WGPUInstanceDescriptor instDesc = {};
		WGPUInstance instance = PARA_WGPU_CALL(wgpu, wgpuCreateInstance, &instDesc);
		if (!instance)
		{
			OUTPUT_LOG("[ParaRHI-WebGPU] wgpuCreateInstance returned null.\n");
			wgpu.Unload();
			return nullptr;
		}

		WGPUSurface surface = nullptr;
#if !defined(__EMSCRIPTEN__)
#if defined(_WIN32)
		void* hwnd = reinterpret_cast<void*>(cfg.renderWindow->GetNativeHandle());
		if (!hwnd)
		{
			OUTPUT_LOG("[ParaRHI-WebGPU] Win32 HWND is null.\n");
			PARA_WGPU_CALL(wgpu, wgpuInstanceRelease, instance);
			wgpu.Unload();
			return nullptr;
		}
		WGPUSurfaceDescriptorFromWindowsHWND hwndDesc = {};
		hwndDesc.chain.sType = WGPUSType_SurfaceDescriptorFromWindowsHWND;
		hwndDesc.hinstance = reinterpret_cast<void*>(::GetModuleHandleW(nullptr));
		hwndDesc.hwnd = hwnd;
		WGPUSurfaceDescriptor surfDesc = {};
		surfDesc.nextInChain = &hwndDesc.chain;
		surfDesc.label = ParaWgpuLabel("ParaEngineWin32Surface");
		surface = PARA_WGPU_CALL(wgpu, wgpuInstanceCreateSurface, instance, &surfDesc);
#endif

		if (!surface)
		{
			OUTPUT_LOG("[ParaRHI-WebGPU] Failed to create WGPUSurface.\n");
			PARA_WGPU_CALL(wgpu, wgpuInstanceRelease, instance);
			wgpu.Unload();
			return nullptr;
		}
#endif

		WGPURequestAdapterOptions adapterOpts = {};
		adapterOpts.compatibleSurface = surface;
		adapterOpts.powerPreference = WGPUPowerPreference_HighPerformance;

		WebGPURequest<AdapterReqState> adapterReq;
#if defined(WGPUINTERNAL_HAVE_EMDAWNWEBGPU_HEADER)
		WGPURequestAdapterCallbackInfo adapterCbInfo = {};
		adapterCbInfo.mode = WGPUCallbackMode_AllowSpontaneous;
		adapterCbInfo.callback = &OnAdapterRequested;
		adapterCbInfo.userdata1 = adapterReq.UserData();
		PARA_WGPU_CALL(wgpu, wgpuInstanceRequestAdapter, instance, &adapterOpts, adapterCbInfo);
#else
		PARA_WGPU_CALL(wgpu, wgpuInstanceRequestAdapter, instance, &adapterOpts, &OnAdapterRequested, adapterReq.UserData());
#endif
		adapterReq.Wait(wgpu, instance, nullptr, 5000);

		if (!adapterReq.done || adapterReq.status != WGPURequestAdapterStatus_Success || !adapterReq.adapter)
		{
			OUTPUT_LOG("[ParaRHI-WebGPU] wgpuInstanceRequestAdapter failed: %s\n", adapterReq.done ? adapterReq.message.c_str() : "timeout");
			if (adapterReq.adapter)
				PARA_WGPU_CALL(wgpu, wgpuAdapterRelease, adapterReq.adapter);
			if (surface)
				PARA_WGPU_CALL(wgpu, wgpuSurfaceRelease, surface);
			PARA_WGPU_CALL(wgpu, wgpuInstanceRelease, instance);
			wgpu.Unload();
			return nullptr;
		}

		WGPUAdapter adapter = adapterReq.adapter;
		bool supportsBC = false;
		bool supportsFloat32Filterable = false;
		std::vector<WGPUFeatureName> reqFeatures;
		if (PARA_WGPU_HAS(wgpu, wgpuAdapterHasFeature) &&
			PARA_WGPU_CALL(wgpu, wgpuAdapterHasFeature, adapter, WGPUFeatureName_TextureCompressionBC))
		{
			supportsBC = true;
			reqFeatures.push_back(WGPUFeatureName_TextureCompressionBC);
		}
		if (PARA_WGPU_HAS(wgpu, wgpuAdapterHasFeature) &&
			PARA_WGPU_CALL(wgpu, wgpuAdapterHasFeature, adapter, WGPUFeatureName_Float32Filterable))
		{
			supportsFloat32Filterable = true;
			reqFeatures.push_back(WGPUFeatureName_Float32Filterable);
		}

		std::string adapterName = "WebGPU Adapter";
		bool isSoftwareAdapter = false;
#if !defined(__EMSCRIPTEN__)
		// Explicitly initialize Unknown: the zero value denotes a discrete GPU.
		constexpr uint32_t discreteGPU = 0, integratedGPU = 1, cpu = 2, unknown = 3;
		uint32_t adapterType = unknown;
		{
			WGPUAdapterInfo info = {};
			info.adapterType = unknown;
			wgpu.wgpuAdapterGetInfo(adapter, &info);
			if (info.device && info.device[0] != '\0')
				adapterName = info.device;
			adapterType = info.adapterType;
			if (info.vendorID == 0x1414 && info.deviceID == 0x008C)
				adapterType = cpu;
			OUTPUT_LOG("[ParaRHI-WebGPU] Adapter %s, vendor=0x%04x device=0x%04x backend=%u type=%u\n",
				adapterName.c_str(), info.vendorID, info.deviceID, info.backendType, adapterType);
			wgpu.wgpuAdapterInfoFreeMembers(info);
		}
		std::string lowerName = adapterName;
		std::transform(lowerName.begin(), lowerName.end(), lowerName.begin(),
			[](unsigned char c) { return static_cast<char>(std::tolower(c)); });
		if (lowerName.find("swiftshader") != std::string::npos || lowerName.find("llvmpipe") != std::string::npos ||
			lowerName.find("softpipe") != std::string::npos || lowerName.find("basic render") != std::string::npos ||
			lowerName.find("warp") != std::string::npos)
			adapterType = cpu;
		isSoftwareAdapter = adapterType == cpu;
		if (cfg.adapterPolicy == ERHIAdapterPolicy::HardwareOnly && isSoftwareAdapter)
		{
			OUTPUT_LOG("ParaRHI: WebGPU software adapter rejected in hardware pass\n");
			PARA_WGPU_CALL(wgpu, wgpuAdapterRelease, adapter);
			if (surface)
				PARA_WGPU_CALL(wgpu, wgpuSurfaceRelease, surface);
			PARA_WGPU_CALL(wgpu, wgpuInstanceRelease, instance);
			wgpu.Unload();
			return nullptr;
		}
		if (cfg.adapterPolicy == ERHIAdapterPolicy::HardwareOnly &&
			adapterType != discreteGPU && adapterType != integratedGPU)
			adapterName = "Unknown"; // Defer until all identified hardware paths have failed.
#else
		adapterName = "Browser WebGPU (WGSL 1.0)";
#endif

		WGPUDeviceDescriptor devDesc = {};
		devDesc.label = ParaWgpuLabel("ParaEngineWebGPUDevice");
		devDesc.requiredFeatureCount = reqFeatures.size();
		devDesc.requiredFeatures = reqFeatures.empty() ? nullptr : reqFeatures.data();
		devDesc.defaultQueue.label = ParaWgpuLabel("ParaEngineWebGPUQueue");
#if defined(WGPUINTERNAL_HAVE_EMDAWNWEBGPU_HEADER)
		devDesc.uncapturedErrorCallbackInfo.callback = &OnUncapturedWebGPUError;
#elif !defined(__EMSCRIPTEN__)
		wgpu.deviceError = std::make_shared<std::atomic<bool>>(false);
		devDesc.uncapturedErrorCallbackInfo.callback = &OnUncapturedWebGPUError;
		devDesc.uncapturedErrorCallbackInfo.userdata = wgpu.deviceError.get();
		devDesc.deviceLostCallback = [](uint32_t, const char* message, void* userdata) {
			OnUncapturedWebGPUError(WGPUErrorType_DeviceLost, message, userdata);
		};
		devDesc.deviceLostUserdata = wgpu.deviceError.get();
#endif

		WebGPURequest<DeviceReqState> devReq;
#if defined(WGPUINTERNAL_HAVE_EMDAWNWEBGPU_HEADER)
		WGPURequestDeviceCallbackInfo devCbInfo = {};
		devCbInfo.mode = WGPUCallbackMode_AllowSpontaneous;
		devCbInfo.callback = &OnDeviceRequested;
		devCbInfo.userdata1 = devReq.UserData();
		PARA_WGPU_CALL(wgpu, wgpuAdapterRequestDevice, adapter, &devDesc, devCbInfo);
#else
		PARA_WGPU_CALL(wgpu, wgpuAdapterRequestDevice, adapter, &devDesc, &OnDeviceRequested, devReq.UserData());
#endif
		devReq.Wait(wgpu, instance, nullptr, 5000);

		if (!devReq.done || devReq.status != WGPURequestDeviceStatus_Success || !devReq.device)
		{
			OUTPUT_LOG("[ParaRHI-WebGPU] wgpuAdapterRequestDevice failed: %s\n", devReq.done ? devReq.message.c_str() : "timeout");
			if (devReq.device)
				PARA_WGPU_CALL(wgpu, wgpuDeviceRelease, devReq.device);
			PARA_WGPU_CALL(wgpu, wgpuAdapterRelease, adapter);
			if (surface)
				PARA_WGPU_CALL(wgpu, wgpuSurfaceRelease, surface);
			PARA_WGPU_CALL(wgpu, wgpuInstanceRelease, instance);
			wgpu.Unload();
			return nullptr;
		}

		WGPUDevice device = devReq.device;
#if defined(WGPUINTERNAL_HAVE_EMDAWNWEBGPU_HEADER)
		if (!CanRenderPackedVertexColors(device))
		{
			PARA_WGPU_CALL(wgpu, wgpuDeviceDestroy, device);
			PARA_WGPU_CALL(wgpu, wgpuDeviceRelease, device);
			PARA_WGPU_CALL(wgpu, wgpuAdapterRelease, adapter);
			PARA_WGPU_CALL(wgpu, wgpuInstanceRelease, instance);
			wgpu.Unload();
			return nullptr;
		}
#elif defined(__EMSCRIPTEN__)
		if (PARA_WGPU_HAS(wgpu, wgpuDeviceSetUncapturedErrorCallback))
		{
			PARA_WGPU_CALL(wgpu, wgpuDeviceSetUncapturedErrorCallback, device, &OnUncapturedWebGPUError, nullptr);
		}
#endif

		WGPUQueue queue = PARA_WGPU_CALL(wgpu, wgpuDeviceGetQueue, device);
		if (!queue)
		{
			OUTPUT_LOG("[ParaRHI-WebGPU] wgpuDeviceGetQueue returned null.\n");
			PARA_WGPU_CALL(wgpu, wgpuDeviceRelease, device);
			PARA_WGPU_CALL(wgpu, wgpuAdapterRelease, adapter);
			if (surface)
				PARA_WGPU_CALL(wgpu, wgpuSurfaceRelease, surface);
			PARA_WGPU_CALL(wgpu, wgpuInstanceRelease, instance);
			wgpu.Unload();
			return nullptr;
		}

#if defined(__EMSCRIPTEN__)
		// A WebGPU context permanently binds the canvas. Keep it available to WebGL
		// until the browser has supplied a usable adapter, device and queue.
#if defined(WGPUINTERNAL_HAVE_EMDAWNWEBGPU_HEADER)
		WGPUEmscriptenSurfaceSourceCanvasHTMLSelector canvasDesc = {};
		canvasDesc.chain.sType = WGPUSType_EmscriptenSurfaceSourceCanvasHTMLSelector;
		canvasDesc.selector = ParaWgpuLabel("#canvas");
#else
		WGPUSurfaceDescriptorFromCanvasHTMLSelector canvasDesc = {};
		canvasDesc.chain.sType = WGPUSType_SurfaceDescriptorFromCanvasHTMLSelector;
		canvasDesc.selector = "#canvas";
#endif
		WGPUSurfaceDescriptor surfDesc = {};
		surfDesc.nextInChain = &canvasDesc.chain;
		surfDesc.label = ParaWgpuLabel("ParaEngineCanvasSurface");
#if defined(EM_JS_DEPS)
		surface = TryCreateCanvasSurface(instance, &surfDesc);
#else
		surface = PARA_WGPU_CALL(wgpu, wgpuInstanceCreateSurface, instance, &surfDesc);
#endif
		if (!surface)
		{
			OUTPUT_LOG("[ParaRHI-WebGPU] Failed to create WGPUSurface.\n");
			PARA_WGPU_CALL(wgpu, wgpuQueueRelease, queue);
			PARA_WGPU_CALL(wgpu, wgpuDeviceRelease, device);
			PARA_WGPU_CALL(wgpu, wgpuAdapterRelease, adapter);
			PARA_WGPU_CALL(wgpu, wgpuInstanceRelease, instance);
			wgpu.Unload();
			return nullptr;
		}
#endif

		WGPUTextureFormat surfFmt = WGPUTextureFormat_BGRA8Unorm;
#if defined(WGPUINTERNAL_HAVE_EMDAWNWEBGPU_HEADER)
		WGPUSurfaceCapabilities surfCaps = {};
		if (PARA_WGPU_CALL(wgpu, wgpuSurfaceGetCapabilities, surface, adapter, &surfCaps) == WGPUStatus_Success &&
			surfCaps.formatCount > 0 && surfCaps.formats)
		{
			surfFmt = surfCaps.formats[0];
			for (size_t fi = 0; fi < surfCaps.formatCount; ++fi)
			{
				if (surfCaps.formats[fi] == WGPUTextureFormat_BGRA8Unorm ||
					surfCaps.formats[fi] == WGPUTextureFormat_RGBA8Unorm)
				{
					surfFmt = surfCaps.formats[fi];
					break;
				}
			}
		}
		PARA_WGPU_CALL(wgpu, wgpuSurfaceCapabilitiesFreeMembers, surfCaps);
#elif defined(__EMSCRIPTEN__)
		if (PARA_WGPU_HAS(wgpu, wgpuSurfaceGetPreferredFormat))
		{
			WGPUTextureFormat pref = PARA_WGPU_CALL(wgpu, wgpuSurfaceGetPreferredFormat, surface, adapter);
			if (pref != WGPUTextureFormat_Undefined)
				surfFmt = pref;
		}
#endif

		uint32_t initW = (cfg.screenWidth > 0) ? cfg.screenWidth : 1020u;
		uint32_t initH = (cfg.screenHeight > 0) ? cfg.screenHeight : 680u;
#if defined(__EMSCRIPTEN__)
		int canvasW = 0, canvasH = 0;
		if (emscripten_get_canvas_element_size("#canvas", &canvasW, &canvasH) == EMSCRIPTEN_RESULT_SUCCESS &&
			canvasW > 0 && canvasH > 0)
		{
			initW = static_cast<uint32_t>(canvasW);
			initH = static_cast<uint32_t>(canvasH);
		}
#endif
		const bool vsync = true;

		auto* rhiDev = new RenderDeviceWebGPU(
			wgpu,
			instance,
			surface,
			adapter,
			device,
			queue,
			surfFmt,
			supportsBC,
			supportsFloat32Filterable,
			adapterName,
			isSoftwareAdapter);
#if defined(__EMSCRIPTEN__)
		bool initialized = false;
		if (BeginCanvasValidation(device))
		{
			const bool submitted = rhiDev->Initialize(initW, initH, vsync);
			initialized = CheckCanvasSubmission(device) && submitted;
		}
#else
		const bool initialized = rhiDev->Initialize(initW, initH, vsync);
#endif
		if (!initialized)
		{
#if defined(__EMSCRIPTEN__)
			EM_ASM({ Module['paraWebGPUCanvasFailed'] = true; });
#endif
			delete rhiDev;
			return nullptr;
		}

		OUTPUT_LOG("[ParaRHI-WebGPU] Initialized WebGPU device (%s, %ux%u, BC=%d, Float32Filterable=%d)\n",
			adapterName.c_str(),
			initW,
			initH,
			supportsBC ? 1 : 0,
			supportsFloat32Filterable ? 1 : 0);
		return rhiDev;
	}

	bool RenderContextWebGPU::ResetDevice(IRenderDevice* device, const RenderConfiguration& cfg)
	{
		if (!device || device->GetBackendType() != ERHIBackend::WebGPU)
			return false;
		auto* wgpuDev = static_cast<RenderDeviceWebGPU*>(device);
		uint32_t w = (cfg.screenWidth > 0) ? cfg.screenWidth : 1u;
		uint32_t h = (cfg.screenHeight > 0) ? cfg.screenHeight : 1u;
#if defined(__EMSCRIPTEN__)
		int canvasW = 0, canvasH = 0;
		if (emscripten_get_canvas_element_size("#canvas", &canvasW, &canvasH) == EMSCRIPTEN_RESULT_SUCCESS &&
			canvasW > 0 && canvasH > 0)
		{
			w = static_cast<uint32_t>(canvasW);
			h = static_cast<uint32_t>(canvasH);
		}
#endif
		return wgpuDev->ResizeSwapChain(w, h, true);
	}
}
