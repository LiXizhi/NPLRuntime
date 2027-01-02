#include "ParaEngine.h"
#include "3dengine/RenderTarget.h"
#include "rhi_core/StartupRenderProbe.h"
#include "d3d11/RenderContextD3D11.h"
#include "d3d11/RenderDeviceD3D11.h"
#include "rhi_core/WindowsAdapterSelection.h"
#include "renderer/VertexDeclarationOpenGL.h"
#include "shader_compiler/WindowsD3DCompiler.h"
#include <vector>
#include <psapi.h>
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <memory>
#include <set>
#include <type_traits>
#include <zlib.h>

using namespace ParaEngine;
using Microsoft::WRL::ComPtr;

namespace ParaEngine
{
	struct D3D11DeviceLossTest
	{
		static bool Run(RenderDeviceD3D11& device, HRESULT error)
		{
			const auto w = device.GetBackBufferWidth(), h = device.GetBackBufferHeight();
			// A live external reference forces a real, recoverable ResizeBuffers
			// failure. No borrowed pointer may survive release of the views.
			ComPtr<ID3D11Texture2D> retained = device.m_backBufferTex;
			if (device.ResizeSwapChain(w + 1, h + 1, true) || !device.CheckDeviceError() ||
				device.GetBackBufferWidth() || device.GetBackBufferHeight() ||
				device.m_activeRTVCount || device.m_activeDSV || device.m_activeDepthTex ||
				device.m_activeColorTex0 || device.Clear(true, true, false) || device.Present())
				return false;
			for (auto* view : device.m_activeRTVs)
				if (view) return false;

			retained.Reset();
			if (!device.ResizeSwapChain(w, h, true) || !device.BeginScene() ||
				!device.Clear(true, true, false) || !device.EndScene() || !device.Present())
				return false;

			// Verify the actual D3D binding across consecutive frames after a resize.
			for (int i = 0; i < 3; ++i)
			{
				if (!device.BeginScene()) return false;
				ComPtr<ID3D11RenderTargetView> bound;
				device.m_context->OMGetRenderTargets(1, bound.GetAddressOf(), nullptr);
				if (!bound || bound.Get() != device.m_defaultRTV.Get() ||
					!device.Clear(true, true, false) || !device.EndScene() || !device.Present())
					return false;
			}

			// Inject a failing HRESULT, never reset the user's display driver.
			if (device.CheckDeviceLost(E_OUTOFMEMORY, "test allocation") ||
				!device.CheckDeviceLost(error, "test removal") ||
				!RenderContextD3D11::IsDeviceLost(&device) || device.CheckDeviceError())
				return false;
			device.Flush();
			std::unique_ptr<IRHITexture> texture(device.CreateTexture(2, 2, PixelFormat::A8R8G8B8));
			if (texture || device.ResizeSwapChain(w, h, true) || device.BeginScene() ||
				device.SetRenderTargets(0, nullptr) || device.Clear(true, true, false) ||
				device.DrawPrimitive(EPrimitiveType::TRIANGLELIST, 0, 1) ||
				device.EndScene() || device.Present() || !device.IsDeviceLost())
				return false;
			std::printf("D3D11 resize retry and device loss 0x%08X passed\n", static_cast<unsigned>(error));
			return true;
		}
	};
}

namespace
{
	constexpr unsigned Side = 64;
	class TestWindow final : public IRenderWindow
	{
	public:
		explicit TestWindow(bool standalone)
		{
			hwnd = CreateWindowW(standalone ? L"ParaWorld" : L"STATIC", L"D3D11 input test",
				WS_POPUP, 0, 0, Side, Side, nullptr, nullptr, GetModuleHandle(nullptr), nullptr);
		}
		HWND hwnd = nullptr;
		~TestWindow() { if (hwnd) DestroyWindow(hwnd); }
		unsigned GetWidth() const override { return Side; }
		unsigned GetHeight() const override { return Side; }
		float GetScaleX() const override { return 1; }
		float GetScaleY() const override { return 1; }
		intptr_t GetNativeHandle() const override { return reinterpret_cast<intptr_t>(hwnd); }
	};

	bool CheckOrder()
	{
		using namespace WindowsAdapterSelection;
		constexpr std::uint64_t GiB = 1ull << 30;
		std::vector<Candidate> cards = {
			{0, 4 * GiB, false}, {1, 16 * GiB, IsSoftware(0x1414, 0x008c, false)},
			{2, 8 * GiB, false}, {3, 12 * GiB, false}, {4, 12 * GiB, false},
			{5, 32 * GiB, IsSoftware(0, 0, true)}
		};
		std::vector<unsigned> order;
		// The system device failed. Try other hardware in enumeration order,
		// skipping Basic Render Driver and stopping at the first complete device.
		if (!TryHardware(cards, false, [&](unsigned i) { order.push_back(i); return i == 2; }) ||
			order != std::vector<unsigned>({0, 2})) return false;
		order.clear();
		// Both 12 GiB candidates sort first on x86 too. Reject one (e.g. SM5.1)
		// and retain order on a tie even when the next fails during initialization.
		if (!TryHardware(cards, true, [&](unsigned i) { order.push_back(i); return i == 2; }) ||
			order != std::vector<unsigned>({3, 4, 2})) return false;
		order.clear();
		if (TryHardware(cards, true, [&](unsigned i) { order.push_back(i); return false; }) ||
			order != std::vector<unsigned>({3, 4, 2, 0})) return false;
		// Unresolvable LUIDs must preserve DXGI's value, including a UMA zero.
		const LUID invalid = {0xffffffffu, -1};
		return DedicatedBytes(invalid, 321u << 20) == (321u << 20) && DedicatedBytes(invalid, 0) == 0;
	}

	bool CheckMemory(ID3D11Device* device)
	{
		ComPtr<IDXGIDevice> dxgi;
		ComPtr<IDXGIAdapter> adapter;
		DXGI_ADAPTER_DESC desc = {};
		if (FAILED(device->QueryInterface(IID_PPV_ARGS(&dxgi))) ||
			FAILED(dxgi->GetAdapter(&adapter)) || FAILED(adapter->GetDesc(&desc))) return false;
		const auto bytes = WindowsAdapterSelection::DedicatedBytes(desc.AdapterLuid, desc.DedicatedVideoMemory);
		std::printf("D3D11 LUID=%08X:%08X DXGI=%llu dedicated=%llu\n", unsigned(desc.AdapterLuid.HighPart),
			unsigned(desc.AdapterLuid.LowPart), std::uint64_t(desc.DedicatedVideoMemory), bytes);
		return bytes >= desc.DedicatedVideoMemory &&
			(sizeof(SIZE_T) == 4 || bytes == desc.DedicatedVideoMemory);
	}

	bool CheckStaticWriteOnlyBuffers(RenderDeviceD3D11& device)
	{
		constexpr uint32_t bytes = 720000;
		auto* context = device.GetD3DContext();
		D3D11_BUFFER_DESC desc = {};
		desc.ByteWidth = bytes;
		desc.Usage = D3D11_USAGE_STAGING;
		desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
		ComPtr<ID3D11Buffer> staging;
		if (FAILED(device.GetD3DDevice()->CreateBuffer(&desc, nullptr, &staging))) return false;
		std::vector<uint8_t> expected(bytes, 0);
		auto matches = [&](IRHIBuffer& buffer) {
			context->CopyResource(staging.Get(), static_cast<ID3D11Buffer*>(buffer.GetNativeHandle()));
			D3D11_MAPPED_SUBRESOURCE mapped = {};
			if (FAILED(context->Map(staging.Get(), 0, D3D11_MAP_READ, 0, &mapped))) return false;
			const bool equal = !std::memcmp(mapped.pData, expected.data(), bytes);
			context->Unmap(staging.Get(), 0);
			return equal;
		};
		auto privateBytes = [] {
			PROCESS_MEMORY_COUNTERS_EX counters = {};
			counters.cb = sizeof(counters);
			return GetProcessMemoryInfo(GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&counters),
				sizeof(counters)) ? counters.PrivateUsage : SIZE_T(0);
		};

		// Allocate and touch GPU storage before sampling, including WARP's host memory.
		// Synchronous readback keeps transient driver uploads out of the retained total.
		std::unique_ptr<IRHIBuffer> buffers[64];
		for (auto& buffer : buffers)
		{
			buffer.reset(device.CreateBuffer(bytes, false, ERHIBufferUsage::Static | ERHIBufferUsage::WriteOnly));
			if (!buffer) return false;
			context->UpdateSubresource(static_cast<ID3D11Buffer*>(buffer->GetNativeHandle()), 0, nullptr, expected.data(), 0, 0);
			if (!matches(*buffer)) return false;
		}
		const auto before = privateBytes();
		uint8_t pattern = 0;
		for (auto& buffer : buffers)
		{
			std::fill(expected.begin(), expected.end(), ++pattern);
			if (!buffer->UpdateData(0, bytes, expected.data())) return false;
			std::fill_n(expected.data() + 128, 64, 0xa5);
			if (!buffer->UpdateData(128, 64, expected.data() + 128) || !matches(*buffer)) return false;
		}
		const auto after = privateBytes();
		const auto growth = after > before ? after - before : 0;
		std::printf("D3D11 64 static write-only buffers: private growth=%zu bytes\n", growth);
		return before && after && growth < 4u * 1024 * 1024;
	}

	bool CheckSelfPaint(RenderDeviceD3D11& device)
	{
		// Use the real render target lifecycle without the scene or texture asset manager.
		struct WindowTarget : CRenderTarget
		{
			IRHIRenderTarget* Display() const { return m_rhiRenderTarget; }
			IRHIRenderTarget* Resize(IRenderDevice& device, int w, int h)
			{
				SetRenderTargetSize(w, h);
				m_rhiRenderTarget = device.CreateRenderTarget(w, h);
				m_bInitialized = m_rhiRenderTarget != nullptr;
				return m_rhiRenderTarget;
			}
		};
		struct DeviceScope
		{
			IRenderDevice* previous = CGlobals::GetRenderDevice();
			~DeviceScope() { CGlobals::SetRenderDevice(previous); }
		} scope;
		CGlobals::SetRenderDevice(&device);
		WindowTarget window;
		const auto viewport = device.GetViewport();
		for (int width : {256, 128})
		{
			auto* display = window.Resize(device, width, 64);
			if (!display || !window.Begin()) return false;
			device.SetClearColor(Color4f(1, 1, 1, 1));
			device.Clear(true, false, false);
			window.End();

			std::vector<uint32_t> pixels(width * 64);
			auto matches = [&](IRHIRenderTarget* target, uint32_t expected) {
				return target->GetWidth() == static_cast<uint32_t>(width) && target->GetHeight() == 64 &&
					device.ReadTexturePixels(target->GetColorTexture(), pixels.data()) &&
					std::all_of(pixels.begin(), pixels.end(), [expected](uint32_t v) { return v == expected; });
			};
			if (!window.BeginSelfPaint()) return false;
			const auto binding = device.GetCurrentRenderTargetBinding();
			auto* scratch = binding.targets[0];
			if (!scratch || scratch == display || window.Display() != display ||
				!!scratch->GetDepthTexture() != !!display->GetDepthTexture() ||
				!matches(scratch, 0xffffffff)) return false;
			device.SetClearColor(Color4f(0, 0, 0, 0));
			device.Clear(true, false, false);
			if (!matches(display, 0xffffffff)) return false;
			device.SetClearColor(Color4f(0, 0, 0, 1));
			device.Clear(true, false, false);
			window.End();
			if (window.Display() != scratch || !matches(scratch, 0xff000000) ||
				!matches(display, 0xffffffff) || device.GetViewport() != viewport) return false;

			// No automatic clear: an incremental pass starts from the last completed pixels.
			if (!window.BeginSelfPaint() || device.GetCurrentRenderTargetBinding().targets[0] != display ||
				!matches(display, 0xff000000)) return false;
			window.End();
			if (window.Display() != display) return false;
		}
		if (!window.Begin() || device.GetCurrentRenderTargetBinding().targets[0] != window.Display()) return false;
		window.End();
		std::printf("D3D11 SelfPaint isolation, publication, reuse and resize passed\n");
		return true;
	}

	bool CheckPixelReadback(IRenderDevice& device)
	{
		using Result = IRHIPixelReadback::Result;
		// Exercise padded rows and more than one CPU copy slice.
		constexpr int w = 1023, h = 513;
		std::unique_ptr<IRHIRenderTarget> rt(device.CreateRenderTarget(w, h, PixelFormat::A8R8G8B8, PixelFormat::Unknown));
		if (!rt || !device.SetRenderTarget(0, rt.get())) return false;
		std::unique_ptr<uint32_t[]> pixels;
		auto matches = [&](uint32_t rgba) {
			return pixels && std::all_of(pixels.get(), pixels.get() + w * h, [rgba](uint32_t p) { return p == rgba; });
		};

		// Poll without presenting. The request must retain the original red frame.
		device.SetClearColor(Color4f(1, 0, 0, 1));
		if (!device.Clear(true, false, false)) return false;
		auto request = device.BeginReadPixels(w, h);
		device.SetClearColor(Color4f(0, 0, 1, 1));
		if (!request || !device.Clear(true, false, false)) return false;
		const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
		for (;;)
		{
			const auto result = request->Poll(false, pixels);
			if (result == Result::Ready) break;
			if (result != Result::Pending || pixels || std::chrono::steady_clock::now() >= deadline) return false;
			::SwitchToThread();
		}
		if (!matches(0xff0000ffu)) return false;
		pixels.reset();

		// A synchronous read of the new frame also drains the preceding GPU copy.
		// Drop the partially copied request, then drain a fresh one on exit.
		request = device.BeginReadPixels(w, h);
		uint32_t blue = 0;
		if (!request || !device.ReadPixels(w - 1, h - 1, 1, 1, &blue) || blue != 0xffff0000u ||
			request->Poll(false, pixels) != Result::Pending || pixels) return false;
		request.reset();
		request = device.BeginReadPixels(w, h);
		if (!request || !device.SetRenderTarget(0, nullptr)) return false;
		rt.reset();
		return request->Poll(true, pixels) == Result::Ready && matches(blue);
	}

	bool CheckDraws(RenderDeviceD3D11& device, bool dedup)
	{
		const char shader[] =
			"float4 VS(float3 p : POSITION) : SV_Position { return float4(p,1); }"
			"float4 PS() : SV_Target { return float4(1,1,1,1); }";
		ComPtr<ID3DBlob> vs, ps;
		if (FAILED(D3DCompile(shader, sizeof(shader)-1, nullptr, nullptr, nullptr, "VS", "vs_4_0", 0, 0, &vs, nullptr)) ||
			FAILED(D3DCompile(shader, sizeof(shader)-1, nullptr, nullptr, nullptr, "PS", "ps_4_0", 0, 0, &ps, nullptr)))
			return false;
		RHIShaderProgramDesc desc = {};
		desc.vsBytecode = vs->GetBufferPointer();
		desc.vsBytecodeSize = static_cast<uint32_t>(vs->GetBufferSize());
		desc.psBytecode = ps->GetBufferPointer();
		desc.psBytecodeSize = static_cast<uint32_t>(ps->GetBufferSize());
		std::unique_ptr<IRHIShaderProgram> program(device.CompileShaderProgram(desc));
		std::unique_ptr<IRHIRenderTarget> rt(device.CreateRenderTarget(Side, Side, PixelFormat::A8R8G8B8, PixelFormat::Unknown));
		std::unique_ptr<IRHIRenderTarget> halfSizeTarget(device.CreateRenderTarget(Side / 2, Side / 2, PixelFormat::A8R8G8B8, PixelFormat::Unknown));
		const float vertices[] = {-.8f,-.6f,.5f, -.5f,.6f,.5f, -.2f,-.6f,.5f,
			.2f,-.6f,.5f, .5f,.6f,.5f, .8f,-.6f,.5f};
		std::unique_ptr<IRHIBuffer> vb(device.CreateBuffer(sizeof(vertices), false, ERHIBufferUsage::Static, vertices));
		if (!program || !rt || !halfSizeTarget || !vb) return false;
		device.SetRenderTarget(0, rt.get());
		device.SetRenderState(ERenderState::CULLMODE, D3DCULL_NONE);
		device.SetRenderState(ERenderState::ZENABLE, 0);
		device.SetClearColor(Color4f(0, 0, 0, 1));
		device.Clear(true, false, false);
		device.BindShaderProgram(program.get());
		device.SetFVF(D3DFVF_XYZ);
		device.SetStreamSource(0, vb.get(), 0, 12);
		device.SetStreamSource(1, vb.get(), 36, 12);
		auto draw = [&] { return device.DrawPrimitive(EPrimitiveType::TRIANGLELIST, 0, 1); };
		auto pixels = [&](bool left, bool right) {
			uint32_t data[Side * Side] = {};
			if (!device.ReadTexturePixels(rt->GetColorTexture(), data)) return false;
			const auto* row = data + (Side / 2) * Side;
			std::printf("pixels=%08x,%08x,%08x\n", row[16], row[32], row[48]);
			return row[16] == (left ? 0xffffffff : 0xff000000) && row[32] == 0xff000000 &&
				row[48] == (right ? 0xffffffff : 0xff000000);
		};
		if (!draw() || !pixels(true, false)) return false;
		const auto before = device.GetInputBindingStats();
		const auto start = std::chrono::steady_clock::now();
		for (unsigned i = 0; i < 800; ++i)
			if (!draw()) return false;
		const auto elapsed = std::chrono::steady_clock::now() - start;
		const auto after = device.GetInputBindingStats();
		const auto requested = after.requested - before.requested;
		const auto skipped = after.skipped - before.skipped;
		std::printf("draws=800 requested=%llu skipped=%llu submitUs=%lld\n", requested, skipped,
			static_cast<long long>(std::chrono::duration_cast<std::chrono::microseconds>(elapsed).count()));
		if (requested != 2400 || skipped != (dedup ? requested : 0)) return false;
		VertexElement elements[] = {
			{1, 0, D3DDECLTYPE_FLOAT3, D3DDECLMETHOD_DEFAULT, D3DDECLUSAGE_POSITION, 0}, D3DDECL_END()
		};
		CVertexDeclaration streamOne(elements);
		device.SetVertexDeclaration(&streamOne);
		if (!device.DrawPrimitive(EPrimitiveType::POINTLIST, 0, 1) || !draw() || !pixels(true, true))
			return false;
		device.SetFVF(D3DFVF_XYZ);
		if (!draw() || !device.BlitRenderTarget(rt.get(), halfSizeTarget.get())) return false;
		device.Clear(true, false, false);
		if (!draw() || !pixels(true, false)) return false;
		// A native client can retain the context and modify input bindings at any time.
		auto* native = device.GetD3DContext();
		for (int i = 0; i < 2; ++i)
		{
			native->IASetInputLayout(nullptr);
			native->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_POINTLIST);
			device.Clear(true, false, false);
			if (!draw() || !pixels(true, false)) return false;
		}
		device.SetVertexDeclaration(nullptr);
		device.SetRenderTarget(0, nullptr);
		return device.Present();
	}

	struct EffectPack
	{
		const char* path;
		std::set<std::string> expected;
	};

	BOOL CALLBACK CollectEffects(HMODULE, LPCSTR, LPSTR name, LONG_PTR context)
	{
		if (!IS_INTRESOURCE(name) && !std::strncmp(name, "PFX_", 4))
			reinterpret_cast<std::vector<std::string>*>(context)->emplace_back(name);
		return TRUE;
	}

	// Read the client's actual resources. Compiling from source here could hide a
	// stale or incomplete package by silently recompiling missing effects.
	bool ReadEffect(HMODULE module, const char* key, std::vector<uint8_t>& bytes)
	{
		const auto resource = FindResourceA(module, key, MAKEINTRESOURCEA(10));
		if (!resource) return false;
		const DWORD size = SizeofResource(module, resource);
		const auto data = static_cast<const Bytef*>(LockResource(LoadResource(module, resource)));
		if (!data || size <= sizeof(uint32_t)) return false;
		uint32_t rawSize;
		std::memcpy(&rawSize, data, sizeof(rawSize));
		if (!rawSize || rawSize > 64u * 1024 * 1024) return false;
		bytes.resize(rawSize);
		uLongf length = rawSize;
		return uncompress(bytes.data(), &length, data + sizeof(rawSize), size - sizeof(rawSize)) == Z_OK &&
			length == rawSize;
	}

	bool CheckFL93(RenderDeviceD3D11& device, EffectPack& pack)
	{
		if (device.GetFeatureLevel() != D3D_FEATURE_LEVEL_9_3 ||
			device.GetD3DDevice()->GetFeatureLevel() != D3D_FEATURE_LEVEL_9_3 ||
			ProbeStartupDraw(device) != StartupProbeResult::Passed) return false;

		// Load as data only, so running the test never starts the client.
		std::unique_ptr<std::remove_pointer_t<HMODULE>, decltype(&FreeLibrary)> module(
			LoadLibraryExA(pack.path, nullptr, LOAD_LIBRARY_AS_DATAFILE | LOAD_LIBRARY_AS_IMAGE_RESOURCE), FreeLibrary);
		std::vector<std::string> keys;
		if (!module || !EnumResourceNamesA(module.get(), MAKEINTRESOURCEA(10), CollectEffects,
			reinterpret_cast<LONG_PTR>(&keys)) || keys.empty()) return false;

		unsigned techniques = 0, programs = 0;
		for (const auto& key : keys)
		{
			std::vector<uint8_t> bytes;
			FxCompiledEffect reference, effect;
			if (!ReadEffect(module.get(), key.c_str(), bytes) ||
				!CFxCompiler::ExtractTargetFromPFX(bytes.data(), bytes.size(), EShaderTarget::DXBC_SM40, reference) ||
				!pack.expected.erase(reference.sourceName) ||
				!CFxCompiler::ExtractTargetFromPFX(bytes.data(), bytes.size(), EShaderTarget::DXBC_SM40_93, effect) ||
				effect.sourceName != reference.sourceName || effect.techniques.size() != reference.techniques.size())
			{
				std::fprintf(stderr, "Incomplete FL 9_3 effect %s (%s)\n", reference.sourceName.c_str(), key.c_str());
				return false;
			}
			for (size_t t = 0; t < reference.techniques.size(); ++t)
			{
				const auto& expected = reference.techniques[t];
				const auto& tech = effect.techniques[t];
				if (tech.name != expected.name || tech.passes.empty() || tech.passes.size() != expected.passes.size())
					return false;
				++techniques;
				for (size_t i = 0; i < tech.passes.size(); ++i)
				{
					const auto& pass = tech.passes[i];
					if (pass.name != expected.passes[i].name || pass.stateOnly != expected.passes[i].stateOnly ||
						!pass.vs.valid || !pass.ps.valid) return false;
					RHIShaderProgramDesc desc = {};
					desc.vsBytecode = pass.vs.bytecode.data();
					desc.vsBytecodeSize = static_cast<uint32_t>(pass.vs.bytecode.size());
					desc.psBytecode = pass.ps.bytecode.data();
					desc.psBytecodeSize = static_cast<uint32_t>(pass.ps.bytecode.size());
					std::unique_ptr<IRHIShaderProgram> program(device.CompileShaderProgram(desc));
					if (!program)
					{
						std::fprintf(stderr, "FL 9_3 creation failed for %s %s/%s\n",
							effect.sourceName.c_str(), tech.name.c_str(), pass.name.c_str());
						return false;
					}
					++programs;
				}
			}
		}
		if (!pack.expected.empty())
		{
			std::fprintf(stderr, "Missing effect %s\n", pack.expected.begin()->c_str());
			return false;
		}
		std::printf("D3D11 FL 9_3 adapter=%s startup pixels passed, effects=%zu techniques=%u VS=%u PS=%u\n",
			device.GetCaps().adapterName, keys.size(), techniques, programs, programs);
		return programs && device.CheckDeviceError();
	}

	int Run(bool warp, bool prefer, unsigned latency, EffectPack* pack = nullptr)
	{
		// Both the standalone client and an embedded renderer must use DISCARD.
		TestWindow window(latency != 1);
		if (!window.hwnd) return 77;
		::SetEnvironmentVariableA("PE_D3D11_TRACE", "1");
		::SetEnvironmentVariableA("PE_D3D11_PREFER_VRAM", prefer || warp ? "1" : nullptr);
		::SetEnvironmentVariableA("PE_D3D11_FRAME_LATENCY", latency == 1 ? "1" : latency == 2 ? "2" : nullptr);
		::SetEnvironmentVariableA("PE_D3D11_DEDUP", latency ? "1" : nullptr);
		RenderConfiguration cfg;
		cfg.renderWindow = &window;
		cfg.screenWidth = cfg.screenHeight = Side;
		cfg.allowSoftwareFallback = warp;
		cfg.adapterPolicy = warp ? ERHIAdapterPolicy::SoftwareOnly : ERHIAdapterPolicy::HardwareOnly;
		RenderContextD3D11 context;
		std::unique_ptr<IRenderDevice> device(context.CreateDevice(cfg));
		if (!device) return latency ? 1 : 77;
		auto& d3d = static_cast<RenderDeviceD3D11&>(*device);
		if (d3d.GetCaps().isSoftwareAdapter != warp || !CheckMemory(d3d.GetD3DDevice())) return 1;
		DXGI_SWAP_CHAIN_DESC swap = {};
		if (FAILED(d3d.GetSwapChain()->GetDesc(&swap)) || swap.SwapEffect != DXGI_SWAP_EFFECT_DISCARD)
		{
			std::fprintf(stderr, "D3D11 expected a DISCARD swap chain (warp=%d, latency=%u)\n", warp, latency);
			return 1;
		}
		std::printf("D3D11 swap effect=DISCARD\n");
		if (!CheckSelfPaint(d3d) || !CheckPixelReadback(d3d)) return 1;
		if (pack) return CheckFL93(d3d, *pack) ? 0 : 1;
		if (d3d.GetFeatureLevel() < D3D_FEATURE_LEVEL_10_0) return 77;
		if (!latency && !CheckStaticWriteOnlyBuffers(d3d)) return 1;
		std::printf("adapter=%s software=%d prefer=%d dedup=%d\n", d3d.GetCaps().adapterName, warp, prefer, latency != 0);
		const auto viewport = d3d.GetViewport();
		const ParaViewport large(0, 0, 1280, 720);
		if (!d3d.SetViewport(large) || ProbeStartupDraw(d3d, false) != StartupProbeResult::PixelMismatch ||
			ProbeStartupDraw(d3d) != StartupProbeResult::Passed || d3d.GetViewport() != large) return 1;
		d3d.SetViewport(viewport);
		if (!CheckDraws(d3d, latency != 0)) return 1;
		ComPtr<IDXGIDevice1> queue;
		UINT actual = 0;
		if (FAILED(d3d.GetD3DDevice()->QueryInterface(IID_PPV_ARGS(&queue))) ||
			FAILED(queue->GetMaximumFrameLatency(&actual))) return 1;
		std::printf("latency requested=%u actual=%u\n", latency, actual);
		if (latency && actual != latency) return 1;
		const HRESULT errors[] = {DXGI_ERROR_DEVICE_REMOVED, DXGI_ERROR_DEVICE_RESET,
			prefer ? DXGI_ERROR_DRIVER_INTERNAL_ERROR : DXGI_ERROR_DEVICE_HUNG};
		return D3D11DeviceLossTest::Run(d3d, errors[latency]) ? 0 : 1;
	}
}

static bool CheckCompilerFallback()
{
	wchar_t system[MAX_PATH] = {};
	UINT length = GetSystemDirectoryW(system, MAX_PATH);
	if (!length || length >= MAX_PATH) return false;
	std::vector<std::wstring> paths;
	std::vector<std::wstring> expected;
	for (auto name : {L"d3dcompiler_47.dll", L"d3dcompiler_46.dll", L"d3dcompiler_43.dll"})
	{
		expected.emplace_back(name);
		expected.emplace_back(std::wstring(system) + L"\\" + name);
	}
	for (size_t success = 0; success <= expected.size(); ++success)
	{
		paths.clear();
		bool found = WindowsD3DCompiler::Find([&](const wchar_t* path) {
			paths.emplace_back(path);
			return paths.size() == success;
		});
		if (found != (success != 0) || paths.size() != (success ? success : expected.size()) ||
			!std::equal(paths.begin(), paths.end(), expected.begin())) return false;
	}
	return true;
}

int main(int argc, char** argv)
{
	if (!CheckCompilerFallback()) return 1;
	WNDCLASSW cls = {};
	cls.lpfnWndProc = DefWindowProcW;
	cls.hInstance = GetModuleHandle(nullptr);
	cls.lpszClassName = L"ParaWorld";
	if (!RegisterClassW(&cls)) return 1;
	if (argc >= 5 && !std::strcmp(argv[1], "--d3d11-fl93"))
	{
		const bool warp = !std::strcmp(argv[2], "--warp");
		if (!warp && std::strcmp(argv[2], "--hardware")) return 1;
		EffectPack pack{argv[3], std::set<std::string>(argv + 4, argv + argc)};
		return Run(warp, false, 0, &pack);
	}
	if (argc != 2 || !CheckOrder()) return 1;
	const bool warp = !std::strcmp(argv[1], "--warp");
	const bool prefer = !std::strcmp(argv[1], "--prefer-vram");
	if (!warp && !prefer && std::strcmp(argv[1], "--hardware")) return 1;
	for (unsigned latency : {0u, 1u, 2u})
		if (const int result = Run(warp, prefer, latency)) return result;
	return 0;
}
