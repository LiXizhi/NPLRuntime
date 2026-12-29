#include "ParaEngine.h"
#include "RenderContextD3D11.h"
#include "RenderDeviceD3D11.h"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <d3d11.h>
#include <dxgi1_4.h>
#include <cwchar>
#include <wrl/client.h>
#include "D3D11Options.h"
#include "WindowsAdapterSelection.h"

#include <cstring>
#include <string>

using Microsoft::WRL::ComPtr;

namespace ParaEngine
{
	namespace
	{
#ifndef _WIN64
		// Only the standalone client owns all drawing to its HWND. A flip chain
		// cannot share presentation with GDI or another renderer in an embedder.
		bool TryWarpFlip(HWND window, IDXGIFactory* factory)
		{
			if ((::GetWindowLongPtrW(window, GWL_STYLE) & WS_CHILD) ||
				(::GetWindowLongPtrW(window, GWL_EXSTYLE) & (WS_EX_LAYERED | WS_EX_COMPOSITED)))
				return false;
			char option[2] = {};
			if (::GetEnvironmentVariableA("PE_D3D11_WARP_FLIP", option, sizeof(option)) == 1 && option[0] == '0')
				return false;
			WCHAR name[64] = {};
			if (!::GetClassNameW(window, name, ARRAYSIZE(name)) || std::wcscmp(name, L"ParaWorld") != 0)
				return false;

			// FLIP_DISCARD needs DXGI 1.4. Older Windows keeps the blt model.
			ComPtr<IDXGIFactory4> modern;
			return SUCCEEDED(factory->QueryInterface(IID_PPV_ARGS(&modern)));
		}
#endif

		bool HasCommandLineFlag(const char* flag)
		{
			const char* cmd = ::GetCommandLineA();
			if (!cmd || !flag)
				return false;
			return std::strstr(cmd, flag) != nullptr;
		}

		std::string WideToUtf8(const wchar_t* wstr)
		{
			if (!wstr || !wstr[0])
				return "Direct3D 11 Adapter";
			int len = ::WideCharToMultiByte(CP_UTF8, 0, wstr, -1, nullptr, 0, nullptr, nullptr);
			if (len <= 1)
				return "Direct3D 11 Adapter";
			std::string out(static_cast<size_t>(len), '\0');
			::WideCharToMultiByte(CP_UTF8, 0, wstr, -1, &out[0], len, nullptr, nullptr);
			out.pop_back();
			return out;
		}

		struct D3D11RuntimeLoader
		{
			HMODULE hD3D11 = nullptr;
			PFN_D3D11_CREATE_DEVICE pfnCreateDevice = nullptr;

			D3D11RuntimeLoader()
			{
				hD3D11 = ::LoadLibraryW(L"d3d11.dll");
				if (hD3D11)
				{
					pfnCreateDevice = reinterpret_cast<PFN_D3D11_CREATE_DEVICE>(::GetProcAddress(hD3D11, "D3D11CreateDevice"));
				}
			}
		};

		const D3D11RuntimeLoader& GetD3D11Runtime()
		{
			static D3D11RuntimeLoader s_loader;
			return s_loader;
		}
	}

	IRenderContext* CreateRenderContextD3D11()
	{
		return new RenderContextD3D11();
	}

	static IRenderDevice* CreateOnAdapter(const RenderConfiguration& cfg, IDXGIAdapter* selected, LUID* actual = nullptr)
	{
		const auto& rt = GetD3D11Runtime();
		if (!rt.pfnCreateDevice)
		{
			OUTPUT_LOG("ParaRHI: d3d11.dll not available on this system; skipping D3D11 backend\n");
			return nullptr;
		}

		if (!cfg.renderWindow)
		{
			OUTPUT_LOG("ERROR: RenderContextD3D11::CreateDevice called with null renderWindow\n");
			return nullptr;
		}

		HWND hWnd = reinterpret_cast<HWND>(cfg.renderWindow->GetNativeHandle());
		if (!hWnd)
		{
			OUTPUT_LOG("ERROR: RenderContextD3D11::CreateDevice got null HWND\n");
			return nullptr;
		}

		const bool forceWarp = cfg.adapterPolicy == ERHIAdapterPolicy::SoftwareOnly ||
			(cfg.adapterPolicy == ERHIAdapterPolicy::Default &&
				(HasCommandLineFlag("--d3d11-warp") || HasCommandLineFlag("-d3d11-warp")));
		const bool forceFL93 = HasCommandLineFlag("--d3d11-fl93") || HasCommandLineFlag("-d3d11-fl93");

		UINT createFlags = D3D11_CREATE_DEVICE_BGRA_SUPPORT;
		if (cfg.debugValidation || HasCommandLineFlag("--rhi-validation"))
		{
			createFlags |= D3D11_CREATE_DEVICE_DEBUG;
		}

		const D3D_FEATURE_LEVEL allLevels[] = {
			D3D_FEATURE_LEVEL_11_1,
			D3D_FEATURE_LEVEL_11_0,
			D3D_FEATURE_LEVEL_10_1,
			D3D_FEATURE_LEVEL_10_0,
			D3D_FEATURE_LEVEL_9_3
		};
		const D3D_FEATURE_LEVEL fl93Only[] = {
			D3D_FEATURE_LEVEL_9_3
		};

		const D3D_FEATURE_LEVEL* pLevels = forceFL93 ? fl93Only : allLevels;
		UINT numLevels = forceFL93 ? 1u : static_cast<UINT>(sizeof(allLevels) / sizeof(allLevels[0]));

		ComPtr<ID3D11Device> device;
		ComPtr<ID3D11DeviceContext> context;
		D3D_FEATURE_LEVEL achievedFL = D3D_FEATURE_LEVEL_11_0;
		bool usingWarp = false;

		auto tryCreate = [&](D3D_DRIVER_TYPE driverType, UINT flags) -> HRESULT {
			HRESULT hr = rt.pfnCreateDevice(
				selected,
				driverType,
				nullptr,
				flags,
				pLevels,
				numLevels,
				D3D11_SDK_VERSION,
				device.ReleaseAndGetAddressOf(),
				&achievedFL,
				context.ReleaseAndGetAddressOf());

			// Older Windows 7 systems without KB2670838 reject D3D_FEATURE_LEVEL_11_1 with E_INVALIDARG
			if (hr == E_INVALIDARG && !forceFL93 && numLevels > 1)
			{
				hr = rt.pfnCreateDevice(
					selected,
					driverType,
					nullptr,
					flags,
					allLevels + 1,
					numLevels - 1,
					D3D11_SDK_VERSION,
					device.ReleaseAndGetAddressOf(),
					&achievedFL,
					context.ReleaseAndGetAddressOf());
			}
			return hr;
		};

		HRESULT hr = E_FAIL;
		if (!forceWarp)
		{
			const auto driverType = selected ? D3D_DRIVER_TYPE_UNKNOWN : D3D_DRIVER_TYPE_HARDWARE;
			hr = tryCreate(driverType, createFlags);
			if (FAILED(hr) && (createFlags & D3D11_CREATE_DEVICE_DEBUG) != 0)
			{
				createFlags &= ~D3D11_CREATE_DEVICE_DEBUG;
				hr = tryCreate(driverType, createFlags);
			}
		}

		if (!selected && FAILED(hr) && (forceWarp || (cfg.adapterPolicy == ERHIAdapterPolicy::Default && cfg.allowSoftwareFallback)))
		{
			hr = tryCreate(D3D_DRIVER_TYPE_WARP, createFlags);
			if (FAILED(hr) && (createFlags & D3D11_CREATE_DEVICE_DEBUG) != 0)
			{
				createFlags &= ~D3D11_CREATE_DEVICE_DEBUG;
				hr = tryCreate(D3D_DRIVER_TYPE_WARP, createFlags);
			}
			if (SUCCEEDED(hr))
			{
				usingWarp = true;
			}
		}

		if (FAILED(hr) || !device || !context)
		{
			OUTPUT_LOG("ERROR: D3D11CreateDevice failed (hr=0x%08X)\n", static_cast<unsigned int>(hr));
			return nullptr;
		}

		ComPtr<IDXGIDevice> dxgiDevice;
		hr = device.As(&dxgiDevice);
		if (FAILED(hr))
			return nullptr;

		ComPtr<IDXGIAdapter> dxgiAdapter;
		hr = dxgiDevice->GetAdapter(dxgiAdapter.GetAddressOf());
		if (FAILED(hr))
			return nullptr;

		std::string adapterName = usingWarp ? "Microsoft Basic Render Driver (WARP)" : "Direct3D 11 Adapter";
		DXGI_ADAPTER_DESC adapterDesc = {};
		if (SUCCEEDED(dxgiAdapter->GetDesc(&adapterDesc)))
		{
			if (actual)
				*actual = adapterDesc.AdapterLuid;
			adapterName = WideToUtf8(adapterDesc.Description);
			// Some drivers expose the Microsoft Basic Render Driver through the
			// hardware creation path. Reject it before allocating a swap chain.
			ComPtr<IDXGIAdapter1> adapter1;
			DXGI_ADAPTER_DESC1 desc1 = {};
			const bool softwareFlag = SUCCEEDED(dxgiAdapter.As(&adapter1)) &&
				SUCCEEDED(adapter1->GetDesc1(&desc1)) && (desc1.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) != 0;
			if (WindowsAdapterSelection::IsSoftware(adapterDesc.VendorId, adapterDesc.DeviceId, softwareFlag))
				usingWarp = true;
			if (usingWarp && cfg.adapterPolicy == ERHIAdapterPolicy::HardwareOnly)
			{
				OUTPUT_LOG("ParaRHI: D3D11 software adapter rejected in hardware pass\n");
				return nullptr;
			}
			if (usingWarp && adapterName.find("WARP") == std::string::npos)
				adapterName += " (WARP)";
		}
		else if (cfg.adapterPolicy == ERHIAdapterPolicy::HardwareOnly)
		{
			if (selected)
				return nullptr;
			adapterName = "Unknown"; // The dispatcher can defer this until after known hardware.
		}

		ComPtr<IDXGIFactory> dxgiFactory;
		hr = dxgiAdapter->GetParent(__uuidof(IDXGIFactory), reinterpret_cast<void**>(dxgiFactory.GetAddressOf()));
		if (FAILED(hr) || !dxgiFactory)
			return nullptr;

		uint32_t width = cfg.screenWidth > 0 ? cfg.screenWidth : cfg.renderWindow->GetWidth();
		uint32_t height = cfg.screenHeight > 0 ? cfg.screenHeight : cfg.renderWindow->GetHeight();
		if (width == 0) width = 1024;
		if (height == 0) height = 768;

		UINT sampleCount = 1;
		UINT sampleQuality = 0;
		if (cfg.msaaSamples > 1)
		{
			UINT qualityLevels = 0;
			if (SUCCEEDED(device->CheckMultisampleQualityLevels(DXGI_FORMAT_R8G8B8A8_UNORM, cfg.msaaSamples, &qualityLevels)) && qualityLevels > 0)
			{
				sampleCount = cfg.msaaSamples;
				sampleQuality = qualityLevels - 1;
			}
		}

		DXGI_SWAP_CHAIN_DESC scDesc = {};
		scDesc.BufferCount = 2;
		scDesc.BufferDesc.Width = width;
		scDesc.BufferDesc.Height = height;
		scDesc.BufferDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
		scDesc.BufferDesc.RefreshRate.Numerator = 60;
		scDesc.BufferDesc.RefreshRate.Denominator = 1;
		scDesc.OutputWindow = hWnd;
		scDesc.SampleDesc.Count = sampleCount;
		scDesc.SampleDesc.Quality = sampleQuality;
		scDesc.Windowed = cfg.isWindowed ? TRUE : FALSE;
		scDesc.Flags = DXGI_SWAP_CHAIN_FLAG_ALLOW_MODE_SWITCH;

		// Legacy DISCARD copies the back buffer on presentation. With WARP
		// those copies compete with CPU rasterization. BeginScene rebinds the
		// default RTV every frame, including after a flip has unbound it.
		auto createChain = [&](DXGI_SWAP_EFFECT effect) -> RenderDeviceD3D11* {
			scDesc.SwapEffect = effect;
			scDesc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT | DXGI_USAGE_SHADER_INPUT;
			ComPtr<IDXGISwapChain> swapChain;
			hr = dxgiFactory->CreateSwapChain(device.Get(), &scDesc, swapChain.GetAddressOf());
			if (FAILED(hr) && effect == DXGI_SWAP_EFFECT_DISCARD)
			{
				// Retry without SHADER_INPUT on strict drivers / FL 9_3.
				scDesc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
				hr = dxgiFactory->CreateSwapChain(device.Get(), &scDesc, swapChain.ReleaseAndGetAddressOf());
			}
			if (FAILED(hr) || !swapChain)
				return nullptr;

			dxgiFactory->MakeWindowAssociation(hWnd, DXGI_MWA_NO_ALT_ENTER);
			auto* result = new RenderDeviceD3D11(device.Get(), context.Get(), swapChain.Get(), achievedFL, usingWarp, adapterName);
			if (result->ResizeSwapChain(width, height, cfg.isWindowed))
				return result;
			delete result;
			return nullptr;
		};

		RenderDeviceD3D11* rhiDevice = nullptr;
#ifndef _WIN64
		if (usingWarp && cfg.isWindowed && sampleCount == 1 && TryWarpFlip(hWnd, dxgiFactory.Get()))
		{
			rhiDevice = createChain(DXGI_SWAP_EFFECT_FLIP_DISCARD);
			if (!rhiDevice)
			{
				// D3D11 defers destruction. Retire any partially created flip
				// chain before reusing the same HWND for the compatibility path.
				context->ClearState();
				context->Flush();
				OUTPUT_LOG("ParaRHI D3D11 WARP: flip initialization failed, retrying DISCARD\n");
			}
		}
#endif
		if (!rhiDevice)
			rhiDevice = createChain(DXGI_SWAP_EFFECT_DISCARD);
		if (!rhiDevice)
		{
			if (FAILED(hr))
				OUTPUT_LOG("ERROR: IDXGIFactory::CreateSwapChain failed (hr=0x%08X)\n", static_cast<unsigned int>(hr));
			return nullptr;
		}

		const unsigned requested = D3D11Options::Option("PE_D3D11_FRAME_LATENCY");
		if (requested || D3D11Options::Option("PE_D3D11_TRACE") == 1)
		{
			OUTPUT_LOG("ParaRHI D3D11 swap effect: %s\n", scDesc.SwapEffect == DXGI_SWAP_EFFECT_FLIP_DISCARD ? "FLIP_DISCARD" : "DISCARD");
			ComPtr<IDXGIDevice1> queue;
			UINT before = 0, after = 0;
			HRESULT result = device.As(&queue);
			if (SUCCEEDED(result))
			{
				result = queue->GetMaximumFrameLatency(&before);
				if (SUCCEEDED(result) && requested)
					result = queue->SetMaximumFrameLatency(requested);
				if (SUCCEEDED(result))
					result = queue->GetMaximumFrameLatency(&after);
			}
			OUTPUT_LOG("ParaRHI D3D11 frame latency: requested=%u before=%u after=%u hr=0x%08X\n",
				requested, before, after, unsigned(result));
		}
		SYSTEM_POWER_STATUS power = {};
		const int ac = ::GetSystemPowerStatus(&power) ? int(power.ACLineStatus) : 255;
		OUTPUT_LOG("ParaRHI D3D11 selected: mode=%s luid=%08X:%08X id=%04X:%04X dedicatedMiB=%llu ac=%d\n",
			usingWarp ? "software" : !selected ? "system" :
				(D3D11Options::Option("PE_D3D11_PREFER_VRAM") == 1 ? "prefer-vram" : "alternate"),
			unsigned(adapterDesc.AdapterLuid.HighPart), unsigned(adapterDesc.AdapterLuid.LowPart),
			adapterDesc.VendorId, adapterDesc.DeviceId,
			WindowsAdapterSelection::DedicatedBytes(adapterDesc.AdapterLuid, adapterDesc.DedicatedVideoMemory) >> 20, ac);
		OUTPUT_LOG("ParaRHI: Initialized D3D11 backend (FeatureLevel=0x%04X, Adapter='%s', %ux%u)\n",
			static_cast<unsigned int>(achievedFL), adapterName.c_str(), width, height);

		return rhiDevice;
	}

	IRenderDevice* RenderContextD3D11::CreateDevice(const RenderConfiguration& cfg)
	{
		if (cfg.adapterPolicy != ERHIAdapterPolicy::HardwareOnly)
			return CreateOnAdapter(cfg, nullptr);

		using namespace WindowsAdapterSelection;
		const bool prefer = D3D11Options::Option("PE_D3D11_PREFER_VRAM") == 1;
		const bool trace = D3D11Options::Option("PE_D3D11_TRACE") == 1;
		LUID systemLuid = {};
		IRenderDevice* device = nullptr;
		if (!prefer)
		{
			device = CreateOnAdapter(cfg, nullptr, &systemLuid);
			if (device && !trace)
				return device;
			if (!device)
				OUTPUT_LOG("ParaRHI D3D11: system hardware failed, trying other hardware adapters\n");
		}

		static HMODULE dxgi = ::LoadLibraryW(L"dxgi.dll");
		using CreateFactory = HRESULT(WINAPI*)(REFIID, void**);
		auto createFactory = dxgi ? reinterpret_cast<CreateFactory>(::GetProcAddress(dxgi, "CreateDXGIFactory1")) : nullptr;
		ComPtr<IDXGIFactory1> factory;
		if (createFactory && SUCCEEDED(createFactory(IID_PPV_ARGS(&factory))))
		{
			std::vector<Candidate> candidates;
			std::vector<ComPtr<IDXGIAdapter1>> adapters;
			for (UINT i = 0;; ++i)
			{
				ComPtr<IDXGIAdapter1> adapter;
				if (FAILED(factory->EnumAdapters1(i, &adapter)) || !adapter)
					break;
				DXGI_ADAPTER_DESC1 desc = {};
				if (FAILED(adapter->GetDesc1(&desc)))
					continue;
				const bool software = IsSoftware(desc.VendorId, desc.DeviceId,
					(desc.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) != 0);
				const auto bytes = DedicatedBytes(desc.AdapterLuid, desc.DedicatedVideoMemory);
				OUTPUT_LOG("ParaRHI D3D11 candidate: index=%u name='%s' luid=%08X:%08X dedicatedMiB=%llu software=%d\n",
					i, WideToUtf8(desc.Description).c_str(), unsigned(desc.AdapterLuid.HighPart),
					unsigned(desc.AdapterLuid.LowPart), bytes >> 20, int(software));
				// A failure before GetDesc has no reliable identity. In that case
				// allow an explicit attempt even for the first DXGI adapter.
				if ((systemLuid.LowPart || systemLuid.HighPart) && desc.AdapterLuid.LowPart == systemLuid.LowPart &&
					desc.AdapterLuid.HighPart == systemLuid.HighPart)
					continue;
				candidates.push_back({ unsigned(adapters.size()), bytes, software });
				adapters.push_back(adapter);
			}
			if (!device)
				TryHardware(candidates, prefer, [&](unsigned index) {
					device = CreateOnAdapter(cfg, adapters[index].Get());
					return device != nullptr;
				});
		}
		if (!device && prefer)
		{
			OUTPUT_LOG("ParaRHI D3D11: adapter preference unavailable, retrying system hardware\n");
			return CreateOnAdapter(cfg, nullptr);
		}
		return device;
	}

	bool RenderContextD3D11::IsDeviceLost(const IRenderDevice* device)
	{
		return device && device->GetBackendType() == ERHIBackend::D3D11 &&
			static_cast<const RenderDeviceD3D11*>(device)->IsDeviceLost();
	}

	bool RenderContextD3D11::ResetDevice(IRenderDevice* device, const RenderConfiguration& cfg)
	{
		if (!device || device->GetBackendType() != ERHIBackend::D3D11)
			return false;
		uint32_t w = cfg.screenWidth > 0 ? cfg.screenWidth : 1u;
		uint32_t h = cfg.screenHeight > 0 ? cfg.screenHeight : 1u;
		return static_cast<RenderDeviceD3D11*>(device)->ResizeSwapChain(w, h, cfg.isWindowed);
	}
}
