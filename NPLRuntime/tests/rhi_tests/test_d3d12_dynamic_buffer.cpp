#include "ParaEngine.h"
#include "rhi_core/StartupRenderProbe.h"
#include "d3d12/RenderContextD3D12.h"
#include "d3d12/RenderDeviceD3D12.h"
#include "d3d12/D3D12HdrPipeline.h"
#include "shader_compiler/FxCompiler.h"
#ifdef TEST_D3D11_FALLBACK
#include "d3d11/RenderContextD3D11.h"
#include "rhi_core/RHIBackendRegistry.h"
#endif
#include "Framework/Interface/Render/IRenderDevice.h"
#include "renderer/VertexDeclarationOpenGL.h"
#include <d3dcompiler.h>
#include <wrl/client.h>
#include <cstdio>
#include <cstring>
#include <memory>
#include <vector>

using namespace ParaEngine;
using Microsoft::WRL::ComPtr;

namespace ParaEngine
{
	// Remove only this process's D3D12 device. Each case starts a fresh
	// hardware device so its first observer cannot rely on another path
	// having already marked the device lost.
	struct D3D12DeviceLossTest
	{
		static int Run(RenderDeviceD3D12& device, const char* phase)
		{
			if (device.GetCaps().isSoftwareAdapter) return 77;
			auto* native = device.GetD3D12Device();
			ComPtr<ID3D12Device5> device5;
			HRESULT hr = native->QueryInterface(IID_PPV_ARGS(&device5));
			if (hr == E_NOINTERFACE) return 77;
			if (FAILED(hr)) return 1;
			if (!std::strcmp(phase, "resize"))
			{
				// Hold a buffer across a real, recoverable ResizeBuffers failure.
				const auto w = device.GetBackBufferWidth(), h = device.GetBackBufferHeight();
				ComPtr<ID3D12Resource> heldBuffer = device.m_backBuffers[device.m_backBufferIndex];
				if (!heldBuffer || device.ResizeSwapChain(w + 1, h + 1, true) || !device.CheckDeviceError() ||
					device.GetBackBufferWidth() || device.GetBackBufferHeight() || device.m_activeRTVCount ||
					device.m_hasActiveDSV || device.SetRenderTargets(0, nullptr, nullptr) || device.Present())
					return 1;
				heldBuffer.Reset();
				if (!device.ResizeSwapChain(w, h, true)) return 1;
				std::printf("Hardware resize retry passed\n");
			}
			if (!device.BeginScene()) return 1;
			device.Clear(true, false, false);
			device.EndScene();
			if (!device.Present() || !device.BeginScene()) return 1;

			auto prepared = device.PrepareSampledTexture(32, 32, PixelFormat::A8R8G8B8, 1);
			if (!prepared) return 1;
			prepared->Allocate();
			void* cpu = nullptr;
			D3D12_GPU_VIRTUAL_ADDRESS gpu = 0;
			ID3D12Resource* page = nullptr;
			uint64_t offset = 0;
			if (!device.AllocateUpload(256, 256, cpu, gpu, page, offset) || !page) return 1;
			device.DeferRelease(page);
			const auto slot = device.m_frameIndex;
			const auto used = device.m_uploadPages[slot].back().offset;
			const auto held = device.m_deferredReleases.size();
			if (!used || !held || !device.m_isRecording || !device.CheckDeviceError()) return 1;

			// Keep this frame open. Unlike the WARP test there is deliberately
			// no idle wait between the last real frame and device loss.
			device5->RemoveDevice();
			if (SUCCEEDED(native->GetDeviceRemovedReason())) return 1;
			if (!std::strcmp(phase, "reclaim"))
			{
				if (device.ReclaimCompletedFrameResources(slot)) return 1;
			}
			else if (!std::strcmp(phase, "texture"))
			{
				if (std::unique_ptr<IRHITexture>(prepared->Finish(device))) return 1;
			}
			else if (!std::strcmp(phase, "submit"))
			{
				if (device.Present()) return 1;
			}
			else if (!std::strcmp(phase, "resize"))
			{
				if (device.ResizeSwapChain(128, 128, true)) return 1;
			}
			else return 1;

			if (!device.IsDeviceLost() || device.m_isRecording || device.m_deferredReleases.size() != held ||
				device.m_uploadPages[slot].empty() || device.m_uploadPages[slot].back().offset != used ||
				device.EnsureRecording() || device.BeginScene() || device.EndScene() || device.Present() || device.ExecuteAndSyncGPU())
			{
				std::fprintf(stderr, "Lost device accepted work or recycled resources at %s\n", phase);
				return 1;
			}
			std::printf("Hardware removal at %s detected, work rejected and uploads retained\n", phase);
			return 0;
		}
	};

	// Simulate unavailable recording and an unmapped frame upload page without
	// removing the real device. Restore both before submitting any more work.
	struct D3D12TextureUploadTest
	{
		static bool Run(RenderDeviceD3D12& device)
		{
			constexpr auto usage = ERHITextureUsage::ShaderResource;
			constexpr auto format = PixelFormat::A8R8G8B8;
			// Source padding is deliberately absent after the final row.
			uint32_t base[19] = {1,2,3,4,0, 5,6,7,8,0, 9,10,11,12,0, 13,14,15,16};
			uint32_t middle[4] = {21,22,23,24};
			const uint32_t last = 0xff876543;
			RHIMipData chain[] = {{base, sizeof(base), 20}, {middle, sizeof(middle), 0}, {&last, 4, 4}};
			auto create = [&]() {
				return std::unique_ptr<IRHITexture>(device.CreateTexture(4, 4, format, 3, usage, chain, 3));
			};
			auto fail = [](const char* stage) {
				std::fprintf(stderr, "D3D12 texture regression failed at %s\n", stage);
				return false;
			};

			if (!device.EnsureRecording()) return fail("start");
			auto& pages = device.m_uploadPages[device.m_frameIndex];
			if (pages.empty()) return fail("missing initial upload page");
			const auto offset = pages.back().offset;
			const auto count = pages.size();
			chain[2].data = nullptr;
			if (create()) return fail("missing final mip accepted");
			chain[2].data = &last;
			chain[1].rowPitch = 4;
			if (create()) return fail("short pitch accepted");
			chain[1].rowPitch = 0;
			--chain[0].dataSize;
			if (create()) return fail("short last row accepted");
			++chain[0].dataSize;
			if (pages.size() != count || pages.back().offset != offset)
				return fail("staging space leaked on failure");
			if (std::unique_ptr<IRHITexture>(device.CreateTexture(4, 4, format, 3, usage, nullptr, 3)))
				return fail("missing source array accepted");

			// Only mip 0 fits in this page. A bad tail must also release the
			// overflow page allocated for mip 1, preserving prior commands.
			auto prior = create();
			if (!prior) return fail("prior upload");
			const auto previous = pages.back().offset;
			const auto boundary = pages.back().capacity - 1024;
			if (previous >= boundary) return fail("unexpected page layout");
			pages.back().offset = boundary;
			chain[2].data = nullptr;
			if (create() || pages.size() != count || pages.back().offset != boundary)
				return fail("overflow page rollback");
			chain[2].data = &last;
			pages.back().offset = previous;
			uint32_t earlier[16] = {};
			if (!device.ReadTexturePixels(prior.get(), earlier) || earlier[0] != 1 || earlier[15] != 16 ||
				!device.EnsureRecording()) return fail("prior upload corrupted");

			auto list = std::move(device.m_cmdList);
			auto noList = create();
			device.m_cmdList = std::move(list);
			if (noList) return fail("missing command list accepted");
			auto* mapped = pages.back().cpuBase;
			pages.back().cpuBase = nullptr;
			auto noMapping = create();
			pages.back().cpuBase = mapped;
			if (noMapping || pages.back().offset != offset) return fail("unavailable upload mapping");

			auto& srv = device.GetSrvAllocator();
			std::vector<uint32_t> held;
			for (uint32_t slot = srv.Allocate(); slot != UINT32_MAX; slot = srv.Allocate())
				held.push_back(slot);
			if (held.empty() || create() || pages.back().offset != offset) return fail("descriptor exhaustion");
			// Retry with exactly one slot. No failed upload may consume this slot.
			srv.Free(held.back());
			held.pop_back();
			auto texture = create();
			for (auto slot : held) srv.Free(slot);
			if (!texture || texture->GetMipLevels() != 3 || !device.Present()) return fail("retry");

			uint32_t pixels[16] = {};
			if (!device.ReadTexturePixels(texture.get(), pixels)) return fail("base readback");
			for (unsigned i = 0; i < 16; ++i)
				if (pixels[i] != i+1) return fail("base pixel");
			if (!device.ReadTextureMipPixels(texture.get(), 1, pixels) || std::memcmp(pixels, middle, sizeof(middle)))
				return fail("middle pixels");
			if (!device.ReadTextureMipPixels(texture.get(), 2, pixels) || pixels[0] != last)
				return fail("tail pixel");

			std::unique_ptr<IRHITexture> empty(device.CreateTexture(4,4,format,3));
			std::unique_ptr<IRHITexture> partial(device.CreateTexture(4,4,format,3,usage,chain,2));
			if (!empty || empty->GetMipLevels()!=3 || !partial || partial->GetMipLevels()!=2)
				return fail("empty or shorter explicit chain");
			// Native BC1, a mip smaller than one block, and non-aligned BC1
			// decoded in software. The second row begins at a padded offset.
			const uint8_t blocks[20] = {0x00,0xf8,0,0,0,0,0,0, 0,0,0,0, 0xe0,0x07,0,0,0,0,0,0};
			RHIMipData bc[] = {{blocks, 8, 0}, {blocks+12, 7, 0}};
			auto uploadBC = [&]() {
				return std::unique_ptr<IRHITexture>(device.CreateTexture(4, 4, PixelFormat::DXT1, 2, usage, bc, 2));
			};
			if (uploadBC()) return fail("truncated BC1 tail");
			bc[1].dataSize = 8;
			auto compressed = uploadBC();
			if (!compressed || !device.ReadTexturePixels(compressed.get(), pixels) || pixels[15] != 0xff0000ff ||
				!device.ReadTextureMipPixels(compressed.get(), 1, pixels) || pixels[3] != 0xff00ff00)
				return fail("BC1 tail readback");
			// A 2048-wide BC1 block row fits the D3D12 pitch exactly. Exercise
			// both contiguous copies and source-only padding, with no trailing pad.
			constexpr uint32_t width = 2048, height = 256, rowBytes = width / 4 * 8;
			std::vector<uint32_t> readback(width * height);
			for (uint32_t pitch : {rowBytes, rowBytes + 16u})
			{
				const uint32_t size = (height / 4 - 1) * pitch + rowBytes;
				std::vector<uint8_t> data(size, 0xcc);
				for (uint32_t y = 0; y < height / 4; ++y)
					for (uint32_t x = 0; x < width / 4; ++x)
						std::memcpy(data.data() + y * pitch + x * 8, blocks + ((x + y) % 2) * 12, 8);
				RHIMipData mip = {data.data(), size, pitch};
				std::unique_ptr<IRHITexture> large(device.CreateTexture(width, height, PixelFormat::DXT1, 1, usage, &mip, 1));
				if (!large || !device.ReadTexturePixels(large.get(), readback.data()))
					return fail("large BC1 readback");
				for (uint32_t y = 0; y < height; ++y)
					for (uint32_t x = 0; x < width; ++x)
						if (readback[y * width + x] != ((x / 4 + y / 4) % 2 ? 0xff00ff00u : 0xff0000ffu))
							return fail(pitch == rowBytes ? "packed BC1 rows" : "padded BC1 rows");
			}
			RHIMipData padded = {blocks, sizeof(blocks), 12};
			std::unique_ptr<IRHITexture> decoded(device.CreateTexture(3, 5, PixelFormat::DXT1, 1, usage, &padded, 1));
			if (!decoded || !device.ReadTexturePixels(decoded.get(), pixels) ||
				pixels[11] != 0xff0000ff || pixels[14] != 0xff00ff00)
				return fail("padded software BC1");
			const uint8_t rgb[] = {1,2,3,4,5,6,0,0, 7,8,9,10,11,12};
			RHIMipData expanded = {rgb, sizeof(rgb)-1, 8};
			auto uploadRGB = [&]() {
				return std::unique_ptr<IRHITexture>(device.CreateTexture(2, 2, PixelFormat::R8G8B8, 1, usage, &expanded, 1));
			};
			if (uploadRGB()) return fail("truncated RGB expansion");
			expanded.dataSize = 0; // Legacy caller with implicit length.
			auto converted = uploadRGB();
			if (!converted || !device.ReadTexturePixels(converted.get(), pixels) ||
				pixels[0] != 0xff030201 || pixels[3] != 0xff0c0b0a)
				return fail("padded RGB expansion");
			// No forced GPU OOM: occupy the CPU descriptors and then return
			// them. A partially created shadow map must never escape the factory.
			auto retryTarget = [&](D3D12CpuDescriptorAllocator& heap, PixelFormat depth) {
				std::vector<uint32_t> held;
				for (uint32_t slot = heap.Allocate(); slot != UINT32_MAX; slot = heap.Allocate())
					held.push_back(slot);
				auto make = [&]() {
					return std::unique_ptr<IRHIRenderTarget>(device.CreateRenderTarget(16, 16, PixelFormat::R32F, depth));
				};
				auto exhausted = make();
				for (uint32_t slot : held) heap.Free(slot);
				auto retry = make();
				return !exhausted && retry && retry->GetColorTexture(0) &&
					(depth == PixelFormat::Unknown || retry->GetDepthTexture());
			};
			if (!retryTarget(device.GetDsvAllocator(), PixelFormat::D24S8)) return fail("shadow DSV exhaustion/retry");
			if (!retryTarget(device.GetRtvAllocator(), PixelFormat::Unknown)) return fail("screen RTV exhaustion/retry");
			std::printf("PASS D3D12 texture upload failures, retry all 21 mip pixels, BC1, RGB and RT descriptor retry\n");
			return true;
		}
	};
}

namespace
{
	constexpr unsigned Side = 64;

	bool TestHdrWarmup()
	{
		auto configure = [](D3D12HdrPipeline& pipeline, const char* name, const char* vs, const char* ps) {
			RHIShaderProgramDesc shader = {};
			shader.debugName = name;
			shader.vsEntryPoint = vs;
			shader.psEntryPoint = ps;
			return pipeline.Configure(shader);
		};
		auto fail = [](const char* stage) {
			std::fprintf(stderr, "D3D12 HDR warmup failed at %s\n", stage);
			return false;
		};
		const char* blocks = ":IDR_FX_MRT_BLOCKS";
		const char* lights = ":IDR_FX_DEFERRED_POINT_LIGHTING";
		D3D12HdrPipeline foreign, mixed, composite, shadow, stencil, light;
		if (configure(foreign, "custom.fx", "BasicBlockVS", "BasicBlockPS") ||
			configure(mixed, blocks, "BasicBlockVS", "BumpBlockPS"))
			return fail("unrelated shader or mismatched entry points");
		if (!configure(composite, "script/apps/Aries/Creator/Game/Shaders/composite.fx", "CompositeQuadVS", "CompositePS0") ||
			composite.desc.NumRenderTargets != 2 || composite.desc.RTVFormats[0] != DXGI_FORMAT_R16G16B16A16_FLOAT ||
			composite.desc.DepthStencilState.DepthEnable)
			return fail("HDR composite");
		if (!configure(shadow, ":IDR_FX_MRT_MESH_NORMAL", "VertShadow", "__ParaRHI_LinkPS_0") ||
			shadow.desc.NumRenderTargets != 1 || shadow.desc.RTVFormats[0] != DXGI_FORMAT_R32_FLOAT ||
			shadow.desc.DepthStencilState.DepthWriteMask != D3D12_DEPTH_WRITE_MASK_ALL)
			return fail("mesh shadow");
		if (!configure(stencil, lights, "VS1", "PS1") || !configure(light, lights, "MainVS", "MainPS") ||
			!stencil.desc.DepthStencilState.StencilEnable || stencil.desc.BlendState.RenderTarget[0].RenderTargetWriteMask ||
			light.desc.NumRenderTargets != 2 || light.desc.BlendState.RenderTarget[0].DestBlend != D3D12_BLEND_ONE ||
			stencil.Matches(light.desc))
			return fail("point light stencil and additive passes");

		D3D12HdrPipeline sky, forward, daytime, low;
		if (!configure(sky, ":IDR_FX_SKYDOME", "Transform", "AdvancedSkyPS") ||
			sky.shared != D3D12HdrPipeline::Shared::Sky || !sky.desc.BlendState.IndependentBlendEnable ||
			sky.desc.BlendState.RenderTarget[0].RenderTargetWriteMask != 7 ||
			sky.desc.BlendState.RenderTarget[1].RenderTargetWriteMask ||
			sky.desc.BlendState.RenderTarget[1].BlendEnable ||
			configure(daytime, ":IDR_FX_SKYDOME", "Transform", "DaytimeSkyPs"))
			return fail("advanced sky without an alpha write");
		if (!configure(forward, ":IDR_FX_SIMPLE_MESH_NORMAL", "vertexShader", "pixelShader") ||
			forward.shared != D3D12HdrPipeline::Shared::Mesh ||
			forward.desc.RTVFormats[0] != DXGI_FORMAT_R16G16B16A16_FLOAT ||
			forward.desc.DepthStencilState.DepthWriteMask || !forward.desc.DepthStencilState.DepthEnable ||
			forward.desc.BlendState.RenderTarget[0].DestBlend != D3D12_BLEND_ONE ||
			configure(low, ":IDR_FX_SIMPLE_MESH_NORMAL_LOW", "vertexShader", "pixelShader"))
			return fail("HDR transparent mesh");
		auto regular = forward.desc;
		regular.RTVFormats[0] = DXGI_FORMAT_R8G8B8A8_UNORM;
		if (forward.Matches(regular) || !forward.Matches(forward.desc) || !sky.Matches(sky.desc))
			return fail("forward target isolation");

		D3D12HdrPipeline basic, bump;
		if (!configure(basic, blocks, "BasicBlockVS", "BasicBlockPS") ||
			!configure(bump, blocks, "BumpBlockVS", "BumpBlockPS") ||
			basic.desc.NumRenderTargets != 4 || bump.desc.RTVFormats[1] != DXGI_FORMAT_R32_FLOAT ||
			bump.desc.InputLayout.NumElements != 5)
			return fail("block G-buffer");
		// Draws rebuild the layout, including semantic strings at different addresses.
		auto draw = bump.desc;
		D3D12_INPUT_ELEMENT_DESC elements[5];
		std::memcpy(elements, draw.InputLayout.pInputElementDescs, sizeof(elements));
		char position[] = "POSITION";
		elements[0].SemanticName = position;
		draw.InputLayout.pInputElementDescs = elements;
		if (!bump.Matches(draw)) return fail("equivalent layout rejected");
		position[0] = 'X';
		if (bump.Matches(draw)) return fail("wrong semantic");
		position[0] = 'P';
		++elements[4].AlignedByteOffset;
		if (bump.Matches(draw)) return fail("wrong input offset");
		draw = bump.desc;
		draw.RTVFormats[3] = DXGI_FORMAT_R16G16B16A16_FLOAT;
		if (bump.Matches(draw)) return fail("wrong fourth target");
		draw = bump.desc;
		draw.BlendState.RenderTarget[0].BlendEnable = TRUE;
		if (bump.Matches(draw)) return fail("wrong blend");
		draw = bump.desc;
		draw.DepthStencilState.DepthEnable = FALSE;
		if (bump.Matches(draw)) return fail("wrong depth");
		draw = bump.desc;
		draw.SampleDesc.Count = 4;
		if (bump.Matches(draw)) return fail("wrong sample count");
		draw = bump.desc;
		draw.BlendState.RenderTarget[0].RenderTargetWriteMask = 0;
		if (bump.Matches(draw)) return fail("wrong color mask");
		std::puts("PASS D3D12 HDR warmup selection and exact descriptor matching");
		return true;
	}

	class TestWindow final : public IRenderWindow
	{
	public:
		HWND hwnd = CreateWindowW(L"STATIC", L"D3D12 buffer test", WS_POPUP, 0, 0, Side, Side,
			nullptr, nullptr, GetModuleHandle(nullptr), nullptr);
		~TestWindow() { DestroyWindow(hwnd); }
		unsigned GetWidth() const override { return Side; }
		unsigned GetHeight() const override { return Side; }
		float GetScaleX() const override { return 1; }
		float GetScaleY() const override { return 1; }
		intptr_t GetNativeHandle() const override { return reinterpret_cast<intptr_t>(hwnd); }
	};

	bool WriteMapped(IRHIBuffer& buffer, unsigned offset, const void* data, unsigned size, ERHIMapMode mode)
	{
		void* dst = buffer.Map(offset, size, mode);
		if (!dst) return false;
		std::memcpy(dst, data, size);
		buffer.Unmap();
		return true;
	}

#ifdef TEST_D3D11_FALLBACK
	int TestD3D11Selection(RenderConfiguration config, bool forceWarp)
	{
		// This standalone executable deliberately contains no built-in PFX resources.
		// A D3D12 preference must fall through to D3D11 before attempting WARP.
		auto& registry = RHIBackendRegistry::GetInstance();
		registry.RegisterBackend(ERHIBackend::D3D12, "D3D12", CreateRenderContextD3D12, 100);
		registry.RegisterBackend(ERHIBackend::D3D11, "D3D11", CreateRenderContextD3D11, 90);
		config.preferredBackend = forceWarp ? ERHIBackend::D3D11 : ERHIBackend::D3D12;
		RHIBackendRegistry::ConfigureWindowsSelection(config, forceWarp ? "--d3d11-warp" : "", false);
		static bool rejectedD3D12 = false;
		config.reportBackendAttempt = [](ERHIBackend backend, ERHIAdapterPolicy pass, const char* result) {
			std::printf("Attempt: %s policy=%d %s\n", RHIBackendRegistry::GetBackendName(backend), int(pass), result);
			if (backend == ERHIBackend::D3D12 && pass == ERHIAdapterPolicy::HardwareOnly &&
				std::strcmp(result, "device-failed") == 0) rejectedD3D12 = true;
		};
		std::unique_ptr<IRenderContext> context(registry.CreateBackendContext());
		std::unique_ptr<IRenderDevice> device(context->CreateDevice(config));
		if (!forceWarp && !rejectedD3D12) return 1;
		if (!device) return 77;
		if (device->GetBackendType() != ERHIBackend::D3D11) return 1;
		if (!forceWarp && device->GetCaps().isSoftwareAdapter) return 77;
		if (device->GetCaps().isSoftwareAdapter != forceWarp || !device->Present()) return 1;
		std::printf("Presented D3D11 software=%d adapter=%s\n", forceWarp, device->GetCaps().adapterName);
		return 0;
	}
#endif

	int TestDeviceRemoval(IRenderDevice& device)
	{
		if (!device.GetCaps().isSoftwareAdapter)
		{
			std::fprintf(stderr, "Device removal test requires --d3d12-warp.\n");
			return 1;
		}
		auto& d3d12 = static_cast<RenderDeviceD3D12&>(device);
		auto* native = d3d12.GetD3D12Device();
		ComPtr<ID3D12Device5> device5;
		const HRESULT hr = native->QueryInterface(IID_PPV_ARGS(&device5));
		if (hr == E_NOINTERFACE) return 77;
		if (FAILED(hr) || !device.Present() || RenderContextD3D12::IsDeviceLost(&device))
		{
			std::fprintf(stderr, "Could not present a healthy WARP frame.\n");
			return 1;
		}

		// Present queues a WARP copy. Finish it while the fence still reports
		// real progress. After RemoveDevice a lost fence cannot certify that
		// the software renderer has stopped reading the back buffer.
		if (!d3d12.ExecuteAndSyncGPU() || FAILED(native->GetDeviceRemovedReason()))
		{
			std::fprintf(stderr, "WARP did not complete the healthy frame before device removal.\n");
			return 1;
		}
		device5->RemoveDevice();
		if (SUCCEEDED(native->GetDeviceRemovedReason()) || device.Present() || !RenderContextD3D12::IsDeviceLost(&device))
		{
			std::fprintf(stderr, "The first frame after removal did not report the lost device.\n");
			return 1;
		}
		std::unique_ptr<IRHITexture> texture(device.CreateTexture(Side, Side, PixelFormat::A8R8G8B8));
		if (texture || device.BeginScene() || device.Present())
		{
			std::fprintf(stderr, "The removed device still accepted rendering work.\n");
			return 1;
		}
		device.Flush();
		if (d3d12.ExecuteAndSyncGPU() || !RenderContextD3D12::IsDeviceLost(&device))
		{
			std::fprintf(stderr, "A lost WARP device reported a successful queue sync.\n");
			return 1;
		}
		return 0;
	}

	bool TestDraws(IRenderDevice& device, bool sm6)
	{
		const char shader[] =
			"float4 VS(float3 p : POSITION) : SV_Position { return float4(p,1); }"
			"float4 PS() : SV_Target { return float4(1,1,1,1); }";
		ComPtr<ID3DBlob> vs, ps;
		FxCompiledEffect effect;
		RHIShaderProgramDesc desc = {};
		if (sm6)
		{
			const std::string source = std::string(shader) +
				"\ntechnique Probe { pass P0 { VertexShader = compile vs_3_0 VS(); PixelShader = compile ps_3_0 PS(); } }";
			std::string error;
			if (!CFxCompiler::Compile(source, "sm6_probe.fx", EShaderTarget::DXIL_SM60, effect, error) ||
				effect.techniques.empty() || effect.techniques.front().passes.empty())
			{
				std::fprintf(stderr, "SM6 probe failed: %s\n", error.c_str());
				return false;
			}
			const auto& pass = effect.techniques.front().passes.front();
			if (!pass.vs.valid || !pass.ps.valid) return false;
			desc.vsBytecode = pass.vs.bytecode.data();
			desc.vsBytecodeSize = static_cast<uint32_t>(pass.vs.bytecode.size());
			desc.psBytecode = pass.ps.bytecode.data();
			desc.psBytecodeSize = static_cast<uint32_t>(pass.ps.bytecode.size());
			std::printf("SM6 probe: %s / %s\n", pass.vs.profile.c_str(), pass.ps.profile.c_str());
		}
		else
		{
			if (FAILED(D3DCompile(shader, sizeof(shader)-1, nullptr, nullptr, nullptr, "VS", "vs_5_0", 0, 0, &vs, nullptr)) ||
				FAILED(D3DCompile(shader, sizeof(shader)-1, nullptr, nullptr, nullptr, "PS", "ps_5_0", 0, 0, &ps, nullptr)))
				return false;
			desc.vsBytecode = vs->GetBufferPointer();
			desc.vsBytecodeSize = static_cast<uint32_t>(vs->GetBufferSize());
			desc.psBytecode = ps->GetBufferPointer();
			desc.psBytecodeSize = static_cast<uint32_t>(ps->GetBufferSize());
		}
		std::unique_ptr<IRHIShaderProgram> program(device.CompileShaderProgram(desc));
		std::unique_ptr<IRHIRenderTarget> rt(device.CreateRenderTarget(Side, Side, PixelFormat::A8R8G8B8, PixelFormat::Unknown));
		const float left[] = {-.8f,-.6f,.5f, -.5f,.6f,.5f, -.2f,-.6f,.5f};
		const float right[] = {.2f,-.6f,.5f, .5f,.6f,.5f, .8f,-.6f,.5f};
		const uint16_t first[] = {0,1,2}, second[] = {3,4,5};
		const auto usage = ERHIBufferUsage::Dynamic | ERHIBufferUsage::WriteOnly;
		std::unique_ptr<IRHIBuffer> vertices(device.CreateBuffer(sizeof(left)+sizeof(right), false, usage));
		std::unique_ptr<IRHIBuffer> indices(device.CreateBuffer(sizeof(first), true, usage));
		const uint8_t zeros[256] = {};
		std::unique_ptr<IRHIBuffer> other(device.CreateBuffer(sizeof(zeros), false, usage));
		if (!program || !rt || !vertices || !indices || !other) return false;

		device.Flush();
		if (!WriteMapped(*vertices, 0, left, sizeof(left), ERHIMapMode::WriteDiscard) ||
			!WriteMapped(*indices, 0, first, sizeof(first), ERHIMapMode::WriteDiscard))
			return false;
		// Reuse every frame slot with unrelated data while both triangle buffers stay live.
		for (int frame = 0; frame < 6; ++frame)
		{
			if (!device.Present() || !other->UpdateData(0, sizeof(zeros), zeros)) return false;
		}
		if (!WriteMapped(*vertices, sizeof(left), right, sizeof(right), ERHIMapMode::WriteNoOverwrite))
			return false;

		device.SetRenderTarget(0, rt.get());
		device.SetRenderState(ERenderState::CULLMODE, D3DCULL_NONE);
		device.SetRenderState(ERenderState::ZENABLE, 0);
		device.SetClearColor(Color4f(0, 0, 0, 1));
		device.Clear(true, false, false);
		device.BindShaderProgram(program.get());
		device.SetFVF(D3DFVF_XYZ);
		device.SetStreamSource(0, vertices.get(), 0, sizeof(float)*3);
		device.SetIndices(indices.get());
		// Rewriting the same index buffer before submission must preserve the first draw.
		auto draw = [&]() { return device.DrawIndexedPrimitive(EPrimitiveType::TRIANGLELIST, 0, 0, 6, 0, 1); };
		if (!draw() || !indices->UpdateData(0, sizeof(second), second) || !draw()) return false;
		uint32_t pixels[Side*Side] = {};
		if (!device.ReadTexturePixels(rt->GetColorTexture(), pixels)) return false;
		const uint32_t* row = pixels + (Side/2)*Side;
		std::printf("Left, center, right: %08x %08x %08x\n", row[16], row[32], row[48]);
		if (row[16] != 0xffffffff || row[32] != 0xff000000 || row[48] != 0xffffffff)
			return false;

		// Six 160 KiB buffers fit per page. Keep interior slices and an
		// independent buffer beyond all eight pages live across readbacks.
		{
			constexpr uint32_t bytes = 160 * 1024, offset = bytes - sizeof(left);
			constexpr auto chunkUsage = ERHIBufferUsage::Static | ERHIBufferUsage::WriteOnly;
			std::unique_ptr<IRHIBuffer> chunks[49];
			for (auto& chunk : chunks)
			{
				chunk.reset(device.CreateBuffer(bytes, false, chunkUsage, nullptr));
				if (!chunk || chunk->GetSize() != bytes) return false;
			}
			auto checkChunk = [&](unsigned index, bool expectRight) {
				device.Clear(true, false, false);
				if (!device.SetStreamSource(0, chunks[index].get(), offset, sizeof(float)*3) ||
					!device.DrawPrimitive(EPrimitiveType::TRIANGLELIST, 0, 1) ||
					!device.ReadTexturePixels(rt->GetColorTexture(), pixels))
					return false;
				if (row[expectRight ? 48 : 16] == 0xffffffff && row[32] == 0xff000000 &&
					row[expectRight ? 16 : 48] == 0xff000000)
					return true;
				std::fprintf(stderr, "Chunk VB %u pixel mismatch: %08x %08x %08x\n", index, row[16], row[32], row[48]);
				return false;
			};
			if (!chunks[1]->UpdateData(offset, sizeof(left), left) ||
				!chunks[2]->UpdateData(offset, sizeof(right), right) ||
				!chunks[7]->UpdateData(offset, sizeof(left), left) ||
				!chunks[48]->UpdateData(offset, sizeof(right), right) ||
				!checkChunk(1, false) || !checkChunk(2, true) || !checkChunk(7, false) || !checkChunk(48, true))
				return false;
			for (unsigned i = 0; i < 48; ++i)
				if (i != 1 && i != 2 && i != 7) chunks[i].reset();
			if (!chunks[2]->UpdateData(offset, sizeof(left), left) ||
				!chunks[1]->UpdateData(offset, sizeof(right), right) ||
				!checkChunk(2, false) || !checkChunk(1, true) || !checkChunk(7, false) || !checkChunk(48, true))
				return false;
			device.SetStreamSource(0, vertices.get(), 0, sizeof(float)*3);
			std::printf("PASS D3D12 chunk VB offsets, page rollover, capacity fallback and sibling release\n");
		}

		// Observe stream 1 alone. A per-instance position collapses the triangle
		// to a point. Resetting the frequency must restore three distinct vertices.
		VertexElement elements[] = {
			{1, 0, D3DDECLTYPE_FLOAT3, D3DDECLMETHOD_DEFAULT, D3DDECLUSAGE_POSITION, 0},
			D3DDECL_END()
		};
		CVertexDeclaration declaration(elements);
		device.SetVertexDeclaration(&declaration);
		device.SetStreamSource(1, vertices.get(), 0, sizeof(float)*3);
		device.Clear(true, false, false);
		device.SetStreamSourceFreq(0, 0x40000002u);
		device.SetStreamSourceFreq(1, 0x80000001u);
		if (!draw() || !device.ReadTexturePixels(rt->GetColorTexture(), pixels) || row[48] != 0xff000000)
			return false;
		device.SetStreamSourceFreq(0, 1);
		device.SetStreamSourceFreq(1, 1);
		bool restored = draw() && device.ReadTexturePixels(rt->GetColorTexture(), pixels) && row[48] == 0xffffffff;
		device.SetVertexDeclaration(nullptr);
		std::printf("Per-vertex positions after instancing reset: %s\n", restored ? "pass" : "fail");
		return restored;
	}
}

int main(int argc, char** argv)
{
	if (argc == 2 && std::strcmp(argv[1], "--test-hdr-warmup") == 0)
		return TestHdrWarmup() ? 0 : 1;
	if (RenderContextD3D12::AcceptsShaderModel6(E_INVALIDARG, D3D_SHADER_MODEL_6_0) ||
		RenderContextD3D12::AcceptsShaderModel6(S_OK, D3D_SHADER_MODEL_5_1) ||
		!RenderContextD3D12::AcceptsShaderModel6(S_OK, D3D_SHADER_MODEL_6_0))
		return 1;
	TestWindow window;
	RenderConfiguration config;
	config.renderWindow = &window;
	config.screenWidth = config.screenHeight = Side;
#ifdef TEST_D3D11_FALLBACK
	if (argc > 1 && std::strcmp(argv[1], "--test-incomplete-pack") == 0)
		return TestD3D11Selection(config, false);
	if (argc > 1 && std::strcmp(argv[1], "--d3d11-warp") == 0)
		return TestD3D11Selection(config, true);
#endif
	const bool hardwareLoss = argc == 3 && !std::strcmp(argv[1], "--test-hardware-loss");
	if (argc > 1 && !hardwareLoss && std::strcmp(argv[1], "--test-sm6") != 0 &&
		std::strcmp(argv[1], "--test-texture-upload") != 0 &&
		std::strcmp(argv[1], "--test-device-removed") != 0 && std::strcmp(argv[1], "--d3d12-warp") != 0)
	{
		std::fprintf(stderr, "Unsupported test scenario: %s\n", argv[1]);
		return 1;
	}
	RenderContextD3D12 context;
	std::unique_ptr<IRenderDevice> device(context.CreateDevice(config));
	if (!device) return 77;
	if (device->GetCaps().GetShaderModelMajor() != 6) return 1;
	const bool requestedWarp = std::strcmp(argv[argc - 1], "--d3d12-warp") == 0;
	if (device->GetCaps().isSoftwareAdapter != requestedWarp) return requestedWarp ? 1 : 77;
	std::printf("D3D12 adapter: %s\n", device->GetCaps().adapterName);
	if (hardwareLoss)
		return D3D12DeviceLossTest::Run(static_cast<RenderDeviceD3D12&>(*device), argv[2]);
	if (argc > 1 && std::strcmp(argv[1], "--test-device-removed") == 0)
		return TestDeviceRemoval(*device);
	if (argc > 1 && std::strcmp(argv[1], "--test-texture-upload") == 0)
		return D3D12TextureUploadTest::Run(static_cast<RenderDeviceD3D12&>(*device)) ? 0 : 1;
	const auto viewport = device->GetViewport();
	const ParaViewport large(0, 0, 1280, 720);
	if (!device->SetViewport(large) || ProbeStartupDraw(*device, false) != StartupProbeResult::PixelMismatch ||
		ProbeStartupDraw(*device) != StartupProbeResult::Passed || device->GetViewport() != large) return 1;
	device->SetViewport(viewport);
	return TestDraws(*device, argc > 1 && std::strcmp(argv[1], "--test-sm6") == 0) ? 0 : 1;
}
