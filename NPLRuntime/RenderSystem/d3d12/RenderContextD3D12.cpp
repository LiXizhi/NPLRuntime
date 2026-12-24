#include "ParaEngine.h"
#include "RenderContextD3D12.h"
#include "RenderDeviceD3D12.h"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <d3d12.h>
#include <dxgi1_5.h>
#include <wrl/client.h>
#include "WindowsAdapterSelection.h"

#include <cstring>
#include <string>
#include <memory>
#include <vector>

using Microsoft::WRL::ComPtr;

namespace ParaEngine
{
	namespace
	{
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
				return "Direct3D 12 Adapter";
			int len = ::WideCharToMultiByte(CP_UTF8, 0, wstr, -1, nullptr, 0, nullptr, nullptr);
			if (len <= 1)
				return "Direct3D 12 Adapter";
			std::string out(static_cast<size_t>(len - 1), '\0');
			::WideCharToMultiByte(CP_UTF8, 0, wstr, -1, &out[0], len, nullptr, nullptr);
			return out;
		}

		using PFN_CreateDXGIFactory2 = HRESULT(WINAPI*)(UINT Flags, REFIID riid, void** ppFactory);
		using PFN_CreateDXGIFactory1 = HRESULT(WINAPI*)(REFIID riid, void** ppFactory);

		struct D3D12RuntimeLoader
		{
			HMODULE hD3D12 = nullptr;
			HMODULE hDXGI = nullptr;
			PFN_D3D12_CREATE_DEVICE pfnCreateDevice = nullptr;
			PFN_D3D12_GET_DEBUG_INTERFACE pfnGetDebugInterface = nullptr;
			PFN_CreateDXGIFactory2 pfnCreateDXGIFactory2 = nullptr;
			PFN_CreateDXGIFactory1 pfnCreateDXGIFactory1 = nullptr;

			D3D12RuntimeLoader()
			{
				hD3D12 = ::LoadLibraryW(L"d3d12.dll");
				if (hD3D12)
				{
					pfnCreateDevice = reinterpret_cast<PFN_D3D12_CREATE_DEVICE>(::GetProcAddress(hD3D12, "D3D12CreateDevice"));
					pfnGetDebugInterface = reinterpret_cast<PFN_D3D12_GET_DEBUG_INTERFACE>(::GetProcAddress(hD3D12, "D3D12GetDebugInterface"));
				}
				hDXGI = ::LoadLibraryW(L"dxgi.dll");
				if (hDXGI)
				{
					pfnCreateDXGIFactory2 = reinterpret_cast<PFN_CreateDXGIFactory2>(::GetProcAddress(hDXGI, "CreateDXGIFactory2"));
					pfnCreateDXGIFactory1 = reinterpret_cast<PFN_CreateDXGIFactory1>(::GetProcAddress(hDXGI, "CreateDXGIFactory1"));
				}
			}
		};

		const D3D12RuntimeLoader& GetD3D12Runtime()
		{
			static D3D12RuntimeLoader s_loader;
			return s_loader;
		}

		struct D3D12Adapter
		{
			ComPtr<IDXGIAdapter1> adapter;
			DXGI_ADAPTER_DESC1 desc = {};
			std::uint64_t bytes = 0;
		};

		// The resource compiler emits a manifest only for a complete SM6 set.
		// Look in this module (client EXE or DLL), not in the launcher.
		bool HasBuiltinShaderModel6()
		{
			HMODULE module = nullptr;
			if (!GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
				reinterpret_cast<LPCSTR>(&HasBuiltinShaderModel6), &module))
				return false;
			const auto type = MAKEINTRESOURCEA(10); // RT_RCDATA
			HRSRC manifest = FindResourceA(module, "PARA_SM6_EFFECTS", type);
			if (!manifest) return false;
			const DWORD size = SizeofResource(module, manifest);
			const auto names = static_cast<const char*>(LockResource(LoadResource(module, manifest)));
			constexpr size_t keySize = 4 + 64; // PFX_ + expanded-source SHA-256
			if (!names || !size || size % keySize) return false;
			for (size_t pos = 0; pos < size; pos += keySize)
			{
				const std::string key(names + pos, keySize);
				HRSRC effect = FindResourceA(module, key.c_str(), type);
				if (!effect || SizeofResource(module, effect) <= sizeof(uint32_t)) return false;
			}
			return true;
		}
	}

	bool RenderContextD3D12::AcceptsShaderModel6(long queryResult, unsigned highestModel)
	{
		return SUCCEEDED(queryResult) && highestModel >= D3D_SHADER_MODEL_6_0;
	}

	IRenderContext* CreateRenderContextD3D12()
	{
		return new RenderContextD3D12();
	}

	static IRenderDevice* CreateOnAdapter(const RenderConfiguration& cfg, HWND hWnd,
		const ComPtr<IDXGIFactory4>& factory, const D3D12Adapter& item, bool usingWarp);

	IRenderDevice* RenderContextD3D12::CreateDevice(const RenderConfiguration& cfg)
	{
		const auto& rt = GetD3D12Runtime();
		if (!rt.pfnCreateDevice || (!rt.pfnCreateDXGIFactory2 && !rt.pfnCreateDXGIFactory1))
		{
			OUTPUT_LOG("ParaRHI: d3d12.dll or DXGI 1.4 not available on this Windows version; skipping D3D12 backend\n");
			return nullptr;
		}

		if (!cfg.renderWindow)
		{
			OUTPUT_LOG("ERROR: RenderContextD3D12::CreateDevice called with null renderWindow\n");
			return nullptr;
		}

		HWND hWnd = reinterpret_cast<HWND>(cfg.renderWindow->GetNativeHandle());
		if (!hWnd)
		{
			OUTPUT_LOG("ERROR: RenderContextD3D12::CreateDevice got null HWND\n");
			return nullptr;
		}

		const bool forceWarp = cfg.adapterPolicy == ERHIAdapterPolicy::SoftwareOnly ||
			(cfg.adapterPolicy == ERHIAdapterPolicy::Default &&
				(HasCommandLineFlag("--d3d12-warp") || HasCommandLineFlag("-d3d12-warp")));
		if (cfg.adapterPolicy != ERHIAdapterPolicy::Default && !HasBuiltinShaderModel6())
		{
			OUTPUT_LOG("ParaRHI: D3D12 skipped, incomplete built-in SM6 resources\n");
			return nullptr;
		}
		const bool wantValidation = cfg.debugValidation || HasCommandLineFlag("--rhi-validation");

		UINT dxgiFactoryFlags = 0;
		if (wantValidation && rt.pfnGetDebugInterface)
		{
			ComPtr<ID3D12Debug> debugController;
			if (SUCCEEDED(rt.pfnGetDebugInterface(IID_PPV_ARGS(&debugController))) && debugController)
			{
				debugController->EnableDebugLayer();
				dxgiFactoryFlags |= DXGI_CREATE_FACTORY_DEBUG;
			}
		}

		ComPtr<IDXGIFactory4> factory;
		HRESULT hr = E_NOINTERFACE;
		if (rt.pfnCreateDXGIFactory2)
		{
			hr = rt.pfnCreateDXGIFactory2(dxgiFactoryFlags, IID_PPV_ARGS(&factory));
			if (FAILED(hr) && dxgiFactoryFlags != 0)
			{
				hr = rt.pfnCreateDXGIFactory2(0, IID_PPV_ARGS(&factory));
			}
		}
		else if (rt.pfnCreateDXGIFactory1)
		{
			hr = rt.pfnCreateDXGIFactory1(IID_PPV_ARGS(&factory));
		}
		if (FAILED(hr) || !factory)
		{
			OUTPUT_LOG("ERROR: CreateDXGIFactory2 failed for D3D12 (hr=0x%08X)\n", static_cast<unsigned int>(hr));
			return nullptr;
		}

		if (!forceWarp)
		{
			std::vector<WindowsAdapterSelection::Candidate> candidates;
			std::vector<D3D12Adapter> adapters;
			for (UINT idx = 0;; ++idx)
			{
				D3D12Adapter item;
				if (FAILED(factory->EnumAdapters1(idx, &item.adapter)))
					break;
				auto& desc = item.desc;
				if (!item.adapter || FAILED(item.adapter->GetDesc1(&desc)))
					continue;
				const bool software = WindowsAdapterSelection::IsSoftware(desc.VendorId, desc.DeviceId,
					(desc.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) != 0);
				item.bytes = WindowsAdapterSelection::DedicatedBytes(desc.AdapterLuid, desc.DedicatedVideoMemory);
				candidates.push_back({ unsigned(adapters.size()), item.bytes, software });
				adapters.push_back(item);
			}

			IRenderDevice* result = nullptr;
			if (WindowsAdapterSelection::TryHardware(candidates, true, [&](unsigned index) {
				result = CreateOnAdapter(cfg, hWnd, factory, adapters[index], false);
				return result != nullptr;
			}))
				return result;
		}

		if (forceWarp || (cfg.adapterPolicy == ERHIAdapterPolicy::Default && cfg.allowSoftwareFallback))
		{
			D3D12Adapter warp;
			if (SUCCEEDED(factory->EnumWarpAdapter(IID_PPV_ARGS(&warp.adapter))) && warp.adapter)
			{
				if (SUCCEEDED(warp.adapter->GetDesc1(&warp.desc)))
					warp.bytes = warp.desc.DedicatedVideoMemory;
				return CreateOnAdapter(cfg, hWnd, factory, warp, true);
			}
		}
		OUTPUT_LOG("ParaRHI: D3D12 failed on all eligible adapters\n");
		return nullptr;
	}

	// Keep each attempt local so a failed swap chain is gone before the next
	// adapter tries to present on the same HWND.
	static IRenderDevice* CreateOnAdapter(const RenderConfiguration& cfg, HWND hWnd,
		const ComPtr<IDXGIFactory4>& factory, const D3D12Adapter& item, bool usingWarp)
	{
		const auto& rt = GetD3D12Runtime();
		const D3D_FEATURE_LEVEL candidateLevels[] = {
			D3D_FEATURE_LEVEL_12_1,
			D3D_FEATURE_LEVEL_12_0,
			D3D_FEATURE_LEVEL_11_1,
			D3D_FEATURE_LEVEL_11_0
		};

		std::string adapterName = WideToUtf8(item.desc.Description);
		if (usingWarp && adapterName.find("WARP") == std::string::npos)
			adapterName = item.desc.Description[0] ? adapterName + " (WARP)" : "Microsoft Basic Render Driver (D3D12 WARP)";
		ComPtr<ID3D12Device> device;
		D3D_FEATURE_LEVEL achievedFL = D3D_FEATURE_LEVEL_11_0;
		HRESULT hr = E_FAIL;
		for (D3D_FEATURE_LEVEL fl : candidateLevels)
		{
			hr = rt.pfnCreateDevice(item.adapter.Get(), fl, IID_PPV_ARGS(&device));
			if (SUCCEEDED(hr) && device)
			{
				achievedFL = fl;
				break;
			}
		}
		if (FAILED(hr) || !device)
		{
			OUTPUT_LOG("ParaRHI: D3D12CreateDevice failed on '%s' (hr=0x%08X)\n", adapterName.c_str(), unsigned(hr));
			return nullptr;
		}

		D3D12_FEATURE_DATA_SHADER_MODEL model = { D3D_SHADER_MODEL_6_0 };
		const HRESULT query = device->CheckFeatureSupport(D3D12_FEATURE_SHADER_MODEL, &model, sizeof(model));
		if (!RenderContextD3D12::AcceptsShaderModel6(query, model.HighestShaderModel))
		{
			OUTPUT_LOG("ParaRHI: D3D12 skipped '%s', SM6 unavailable (hr=0x%08X, model=0x%X)\n",
				adapterName.c_str(), unsigned(query), unsigned(model.HighestShaderModel));
			return nullptr; // Trying a lower feature level cannot add DXIL support.
		}
		std::string driverVersion = "unknown";
		LARGE_INTEGER version = {};
		if (SUCCEEDED(item.adapter->CheckInterfaceSupport(__uuidof(IDXGIDevice), &version)))
		{
			driverVersion = std::to_string(HIWORD(version.HighPart)) + "." +
				std::to_string(LOWORD(version.HighPart)) + "." +
				std::to_string(HIWORD(version.LowPart)) + "." + std::to_string(LOWORD(version.LowPart));
		}

		D3D12_COMMAND_QUEUE_DESC queueDesc = {};
		queueDesc.Type = D3D12_COMMAND_LIST_TYPE_DIRECT;
		queueDesc.Priority = D3D12_COMMAND_QUEUE_PRIORITY_NORMAL;
		queueDesc.Flags = D3D12_COMMAND_QUEUE_FLAG_NONE;
		queueDesc.NodeMask = 0;

		ComPtr<ID3D12CommandQueue> cmdQueue;
		hr = device->CreateCommandQueue(&queueDesc, IID_PPV_ARGS(&cmdQueue));
		if (FAILED(hr) || !cmdQueue)
		{
			OUTPUT_LOG("ParaRHI: CreateCommandQueue failed for D3D12 '%s' (hr=0x%08X)\n", adapterName.c_str(), unsigned(hr));
			return nullptr;
		}

		uint32_t width = cfg.screenWidth > 0 ? cfg.screenWidth : cfg.renderWindow->GetWidth();
		uint32_t height = cfg.screenHeight > 0 ? cfg.screenHeight : cfg.renderWindow->GetHeight();
		if (width == 0) width = 1024;
		if (height == 0) height = 768;

		DXGI_SWAP_CHAIN_DESC1 scDesc = {};
		scDesc.Width = width;
		scDesc.Height = height;
		scDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
		scDesc.Stereo = FALSE;
		scDesc.SampleDesc.Count = 1; // Flip-model swapchains require SampleCount = 1
		scDesc.SampleDesc.Quality = 0;
		scDesc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
		scDesc.BufferCount = RenderDeviceD3D12::FRAME_COUNT;
		scDesc.Scaling = DXGI_SCALING_STRETCH;
		scDesc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
		scDesc.AlphaMode = DXGI_ALPHA_MODE_UNSPECIFIED;
		scDesc.Flags = DXGI_SWAP_CHAIN_FLAG_ALLOW_MODE_SWITCH;
		// DXGI requires opt-in at creation even when only the profiling path
		// requests unsynchronized windowed presentation.
		ComPtr<IDXGIFactory5> factory5;
		BOOL allowTearing = FALSE;
		if (SUCCEEDED(factory.As(&factory5)) &&
			SUCCEEDED(factory5->CheckFeatureSupport(DXGI_FEATURE_PRESENT_ALLOW_TEARING, &allowTearing, sizeof(allowTearing))) &&
			allowTearing)
			scDesc.Flags |= DXGI_SWAP_CHAIN_FLAG_ALLOW_TEARING;

		DXGI_SWAP_CHAIN_FULLSCREEN_DESC fsDesc = {};
		fsDesc.Windowed = cfg.isWindowed ? TRUE : FALSE;

		ComPtr<IDXGISwapChain1> swapChain1;
		hr = factory->CreateSwapChainForHwnd(
			cmdQueue.Get(),
			hWnd,
			&scDesc,
			&fsDesc,
			nullptr,
			&swapChain1);
		if (FAILED(hr) && (scDesc.Flags & DXGI_SWAP_CHAIN_FLAG_ALLOW_TEARING))
		{
			scDesc.Flags &= ~DXGI_SWAP_CHAIN_FLAG_ALLOW_TEARING;
			hr = factory->CreateSwapChainForHwnd(cmdQueue.Get(), hWnd, &scDesc, &fsDesc, nullptr, &swapChain1);
		}
		if (FAILED(hr) || !swapChain1)
		{
			OUTPUT_LOG("ParaRHI: CreateSwapChainForHwnd failed for D3D12 '%s' (hr=0x%08X)\n", adapterName.c_str(), unsigned(hr));
			return nullptr;
		}

		ComPtr<IDXGISwapChain3> swapChain3;
		hr = swapChain1.As(&swapChain3);
		if (FAILED(hr) || !swapChain3)
		{
			OUTPUT_LOG("ParaRHI: QueryInterface IDXGISwapChain3 failed on '%s' (hr=0x%08X)\n", adapterName.c_str(), unsigned(hr));
			if (!cfg.isWindowed) swapChain1->SetFullscreenState(FALSE, nullptr);
			return nullptr;
		}

		auto renderDevice = std::make_unique<RenderDeviceD3D12>(
			device.Get(),
			cmdQueue.Get(),
			swapChain3.Get(),
			achievedFL,
			usingWarp,
			adapterName,
			driverVersion);

		if (!renderDevice->Initialize(width, height))
		{
			OUTPUT_LOG("ParaRHI: RenderDeviceD3D12::Initialize failed on '%s'\n", adapterName.c_str());
			if (!cfg.isWindowed) swapChain3->SetFullscreenState(FALSE, nullptr);
			return nullptr;
		}

		factory->MakeWindowAssociation(hWnd, DXGI_MWA_NO_ALT_ENTER);
		const LUID luid = device->GetAdapterLuid();
		OUTPUT_LOG(
			"ParaRHI D3D12 initialized: Adapter='%s', FeatureLevel=0x%X, Size=%ux%u, WARP=%d, Driver=%s, ShaderTarget=DXIL_SM60, luid=%08X:%08X dedicatedMiB=%llu\n",
			adapterName.c_str(), unsigned(achievedFL), width, height, usingWarp ? 1 : 0, driverVersion.c_str(),
			unsigned(luid.HighPart), unsigned(luid.LowPart), item.bytes >> 20);
		return renderDevice.release();
	}

	bool RenderContextD3D12::IsDeviceLost(const IRenderDevice* device)
	{
		return device && device->GetBackendType() == ERHIBackend::D3D12 &&
			static_cast<const RenderDeviceD3D12*>(device)->IsDeviceLost();
	}

	bool RenderContextD3D12::ResetDevice(IRenderDevice* device, const RenderConfiguration& cfg)
	{
		if (!device)
			return false;
		auto* d3d12Dev = static_cast<RenderDeviceD3D12*>(device);
		uint32_t width = cfg.screenWidth > 0 ? cfg.screenWidth : (cfg.renderWindow ? cfg.renderWindow->GetWidth() : d3d12Dev->GetBackBufferWidth());
		uint32_t height = cfg.screenHeight > 0 ? cfg.screenHeight : (cfg.renderWindow ? cfg.renderWindow->GetHeight() : d3d12Dev->GetBackBufferHeight());
		return d3d12Dev->ResizeSwapChain(width, height, cfg.isWindowed);
	}
}
