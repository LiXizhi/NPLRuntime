#include "RHIBackendRegistry.h"
#include "Framework/Interface/Render/IRenderDevice.h"
#include <cstdio>
#include <cstdlib>
#include <memory>

using namespace ParaEngine;

namespace
{
	using Backend = ERHIBackend;
	using Policy = ERHIAdapterPolicy;
	std::vector<Backend> attempted;

	enum class Result { Failed, Hardware, Software, Unknown };
	struct Attempt
	{
		Backend backend;
		Policy pass;
		Result result = Result::Failed;
	};
	std::vector<Attempt> steps;
	size_t step = 0, contexts = 0, released = 0, devices = 0, destroyed = 0;
	bool valid = true;

	// Keep the unit independent of the Windows SDK, native drivers and engine libraries.
	struct FakeDevice final : IRenderDevice
	{
		RHIDeviceCaps caps;
		FakeDevice(Backend backend, bool software)
		{
			++devices;
			caps.backend = backend;
			caps.isSoftwareAdapter = software;
		}
		~FakeDevice() override { ++destroyed; }
		Backend GetBackendType() const override { return caps.backend; }
		const RHIDeviceCaps& GetCaps() const override { return caps; }
		uint32_t GetRenderState(const ERenderState&) override { return 0; }
		bool SetRenderState(const ERenderState, const uint32_t) override { return {}; }
		bool SetClipPlane(uint32_t, const float*) override { return {}; }
		bool ReadPixels(int, int, int, int, void*, uint32_t, uint32_t) override { return {}; }
		int GetMaxSimultaneousTextures() override { return {}; }
		bool SetTexture(uint32_t, DeviceTexturePtr_type) override { return {}; }
		bool DrawPrimitive(EPrimitiveType, uint32_t, uint32_t) override { return {}; }
		bool DrawIndexedPrimitive(EPrimitiveType, int, uint32_t, uint32_t, uint32_t, uint32_t) override { return {}; }
		bool DrawPrimitiveUP(EPrimitiveType, uint32_t, const void*, uint32_t) override { return {}; }
		bool DrawIndexedPrimitiveUP(EPrimitiveType, uint32_t, uint32_t, uint32_t, const void *, PixelFormat, const void*, uint32_t) override { return {}; }
		bool SetTransform(ETransformsStateType, DeviceMatrix_ptr) override { return {}; }
		bool SetFVF(uint32_t) override { return {}; }
		void SetCursorPosition(int, int, uint32_t) override {}
		bool SetSamplerState(uint32_t, ESamplerStateType, uint32_t) override { return {}; }
		bool GetSamplerState(uint32_t, ESamplerStateType, uint32_t*) override { return {}; }
		bool SetVertexDeclaration(VertexDeclarationPtr) override { return {}; }
		bool CreateVertexDeclaration(VertexElement*, VertexDeclarationPtr*) override { return {}; }
		bool SetIndices(IndexBufferDevicePtr_type) override { return {}; }
		bool SetStreamSource(uint32_t, VertexBufferDevicePtr_type, uint32_t, uint32_t) override { return {}; }
		ParaViewport GetViewport() override { return {}; }
		bool SetViewport(const ParaViewport&) override { return {}; }
		bool SetClearColor(const Color4f&) override { return {}; }
		bool SetClearDepth(const float) override { return {}; }
		bool SetClearStencil(const int) override { return {}; }
		bool Clear(bool, bool, bool) override { return {}; }
		bool SetScissorRect(RECT*) override { return {}; }
		bool GetScissorRect(RECT*) override { return {}; }
		bool BeginScene() override { return {}; }
		bool EndScene() override { return {}; }
		bool Present() override { return {}; }
		void Flush() override {}
	};

	template<Backend backend>
	struct FakeContext final : IRenderContext
	{
		FakeContext() { ++contexts; }
		~FakeContext() override
		{
			++released;
			valid = valid && devices == destroyed;
		}
		bool ResetDevice(IRenderDevice*, const RenderConfiguration&) override { return true; }
		IRenderDevice* CreateDevice(const RenderConfiguration& cfg) override
		{
			if (step >= steps.size() || steps[step].backend != backend || steps[step].pass != cfg.adapterPolicy ||
				(cfg.adapterPolicy != Policy::Default && cfg.allowSoftwareFallback != (cfg.adapterPolicy == Policy::SoftwareOnly)))
			{
				std::fprintf(stderr, "Unexpected attempt %zu: %s, policy %d\n", step,
					RHIBackendRegistry::GetBackendName(backend), int(cfg.adapterPolicy));
				valid = false;
				return nullptr;
			}
			const auto result = steps[step++].result;
			if (result == Result::Failed)
				return nullptr;
			auto* device = new FakeDevice(backend, result == Result::Software);
			device->caps.adapterName = result == Result::Unknown ? "Unknown" : "Test adapter";
			return device;
		}
	};

	template<Backend backend>
	IRenderContext* CreateFake() { return new FakeContext<backend>(); }

	bool CheckSelection(const char* name, Backend preferred, const char* args, bool recovery,
		std::initializer_list<Attempt> expected, Backend expectedBackend, bool allowSoftware = true, bool rejectD3D12 = false)
	{
		steps = expected;
		step = contexts = released = devices = destroyed = 0;
		valid = true;
		RenderConfiguration cfg;
		cfg.preferredBackend = preferred;
		cfg.allowSoftwareFallback = allowSoftware;
		RHIBackendRegistry::ConfigureWindowsSelection(cfg, args, recovery);
		if (rejectD3D12)
			cfg.verifyStartup = [](IRenderDevice*, Backend backend) { return backend != Backend::D3D12; };
		{
			std::unique_ptr<IRenderContext> ctx(RHIBackendRegistry::GetInstance().CreateBackendContext(preferred));
			std::unique_ptr<IRenderDevice> dev(ctx->CreateDevice(cfg));
			if (expectedBackend == Backend::Auto)
				valid = valid && !dev;
			else
				valid = valid && dev && dev->GetBackendType() == expectedBackend && ctx->GetBackendType() == expectedBackend &&
					dev->GetCaps().isSoftwareAdapter == (steps.back().result == Result::Software);
		}
		if (valid && step == steps.size() && contexts == released && devices == destroyed)
			return true;
		std::fprintf(stderr, "%s failed: attempts %zu/%zu, contexts released %zu/%zu, devices released %zu/%zu\n",
			name, step, steps.size(), released, contexts, destroyed, devices);
		return false;
	}

	// Failing factories let us exercise the entire fallback path without any GPU or driver.
	template<Backend backend>
	IRenderContext* Fail()
	{
		attempted.push_back(backend);
		return nullptr;
	}

	bool CheckOrder(Backend preferred, std::vector<Backend> expected)
	{
		attempted.clear();
		RenderConfiguration config;
		config.preferredBackend = preferred;
		auto& registry = RHIBackendRegistry::GetInstance();
		std::unique_ptr<IRenderContext> context(registry.CreateBackendContext(preferred));
		context->CreateDevice(config);
		if (attempted == expected)
			return true;
		for (Backend backend : attempted)
			std::fprintf(stderr, "Attempted %s\n", registry.GetBackendName(backend));
		return false;
	}
}

namespace ParaEngine
{
	IRenderContext* CreateRenderContextNull() { return Fail<Backend::Null>(); }
}

int main()
{
#ifdef _WIN32
	_putenv_s("PARA_RENDERER", "");
#else
	unsetenv("PARA_RENDERER");
#endif
	auto& registry = RHIBackendRegistry::GetInstance();
	registry.RegisterBackend(Backend::D3D12, "D3D12", Fail<Backend::D3D12>, 100, false);
	registry.RegisterBackend(Backend::Vulkan, "Vulkan", Fail<Backend::Vulkan>, 95, false);
	registry.RegisterBackend(Backend::D3D11, "D3D11", Fail<Backend::D3D11>, 90);
	registry.RegisterBackend(Backend::WebGPU, "WebGPU", Fail<Backend::WebGPU>, 60, false);
	registry.RegisterBackend(Backend::OpenGL, "OpenGL", Fail<Backend::OpenGL>, 50);

	if (registry.HasBackend(Backend::D3D12, true) || !registry.HasBackend(Backend::D3D12) ||
		!CheckOrder(Backend::D3D11, { Backend::D3D11, Backend::OpenGL, Backend::Null }) ||
		!CheckOrder(Backend::OpenGL, { Backend::OpenGL, Backend::D3D11, Backend::Null }) ||
		!CheckOrder(Backend::D3D12, { Backend::D3D12, Backend::D3D11, Backend::OpenGL, Backend::Null }))
		return 1;

	registry.RegisterBackend(Backend::D3D12, "D3D12", Fail<Backend::D3D12>, 100);
	if (!CheckOrder(Backend::D3D11, { Backend::D3D11, Backend::D3D12, Backend::OpenGL, Backend::Null }))
		return 1;

	const auto dx11 = Backend::D3D11, dx12 = Backend::D3D12, gl = Backend::OpenGL, web = Backend::WebGPU;
	const auto vk = Backend::Vulkan, automatic = Backend::Auto, headless = Backend::Null;
#ifdef _WIN32
	// This resolution runs before the host may consume automatic recovery.
	if (registry.ResolvePreferredBackend("--d3d11-warp mc=true") != dx11 ||
		registry.ResolvePreferredBackend("renderer=\"webgl2\"") != gl ||
		registry.ResolvePreferredBackend("renderer=\"webgpu\"") != web ||
		registry.ResolvePreferredBackend("mc=true -d3d12-warp") != dx12 ||
		registry.ResolvePreferredBackend("--renderer=null --d3d11-warp") != headless ||
		registry.ResolvePreferredBackend("--renderer=d3d12 --d3d11-warp") != dx12 ||
		registry.ResolvePreferredBackend("world=test-d3d11-warp --d3d12-warp-extra") != automatic)
		return 1;
#endif
	const auto hw = Policy::HardwareOnly, sw = Policy::SoftwareOnly;
	const auto gpu = Result::Hardware, cpu = Result::Software;
	registry.RegisterBackend(dx12, "D3D12", CreateFake<dx12>, 100);
	registry.RegisterBackend(vk, "Vulkan", CreateFake<vk>, 95, false);
	registry.RegisterBackend(dx11, "D3D11", CreateFake<dx11>, 90);
	registry.RegisterBackend(web, "WebGPU", CreateFake<web>, 60);
	registry.RegisterBackend(gl, "OpenGL", CreateFake<gl>, 50);
	registry.RegisterBackend(headless, "Null", CreateFake<headless>, -100);
	if (!CheckSelection("430 hardware", automatic, "", false, {{dx12, hw, gpu}}, dx12) ||
		!CheckSelection("430 D3D11 retry", dx11, "--renderer=d3d11 graphicsrestart=1", false,
			{{dx11, hw}, {dx12, hw, gpu}}, dx12) ||
		!CheckSelection("bad probe rejects the first device", automatic, "", false,
			{{dx12, hw, gpu}, {dx11, hw, gpu}}, dx11, true, true) ||
		!CheckSelection("bad probe respects explicit lock", dx12, "--d3d12-warp", false,
			{{dx12, sw, cpu}}, automatic, true, true) ||
		!CheckSelection("D3D11 before WARP", automatic, "", false, {{dx12, hw}, {dx11, hw, gpu}}, dx11) ||
		!CheckSelection("explicit preference can fail", dx12, "--renderer=d3d12", false,
			{{dx12, hw}, {dx11, hw, gpu}}, dx11) ||
		!CheckSelection("Haqi default", dx11, "", false, {{dx11, hw, gpu}}, dx11) ||
		!CheckSelection("Vulkan opt-in", vk, "--renderer=vk", false, {{vk, hw, gpu}}, vk) ||
		!CheckSelection("unreported software", automatic, "", false,
			{{dx12, hw}, {dx11, hw, cpu}, {web, hw, cpu}, {gl, hw, gpu}}, gl) ||
		!CheckSelection("identified devices first", web, "", false, {{web, hw, Result::Unknown}, {dx12, hw, gpu}}, dx12) ||
		!CheckSelection("unidentified last resort", automatic, "", false,
			{{dx12, hw}, {dx11, hw}, {web, hw, Result::Unknown}, {gl, hw}, {web, hw, Result::Unknown}}, web) ||
		!CheckSelection("recovery requires identity", dx11, "", true, {{dx11, hw, Result::Unknown}}, automatic) ||
		!CheckSelection("software after hardware", automatic, "", false,
			{{dx12, hw}, {dx11, hw}, {web, hw}, {gl, hw, cpu}, {dx12, sw, cpu}}, dx12) ||
		!CheckSelection("rejected hardware cannot return", automatic, "", false,
			{{dx12, hw}, {dx11, hw}, {web, hw}, {gl, hw}, {dx12, sw, gpu}, {dx11, sw, cpu}}, dx11) ||
		!CheckSelection("forced WARP", dx12, "--renderer=d3d12 --d3d12-warp", false, {{dx12, sw, cpu}}, dx12) ||
		!CheckSelection("forced WARP failed", dx11, "-d3d11-warp", false, {{dx11, sw}}, automatic) ||
		!CheckSelection("recovery overrides WARP", dx12, "--d3d12-warp --d3d11-warp", true, {{dx11, hw, gpu}}, dx11) ||
		!CheckSelection("recovery rejects software", dx11, "--d3d11-warp", true, {{dx11, hw, cpu}}, automatic) ||
		!CheckSelection("headless", headless, "--d3d11-warp", true, {{headless, Policy::Default, gpu}}, headless) ||
		!CheckSelection("software excluded", dx12, "", false, {{dx12, hw}, {dx11, hw, gpu}}, dx11, false) ||
		!CheckSelection("only Null left", automatic, "", false,
			{{dx12, hw}, {dx11, hw}, {web, hw}, {gl, hw}, {dx12, sw}, {dx11, sw}, {headless, Policy::Default, gpu}}, headless))
		return 1;

	// Education channels exclude D3D12, WebGPU and Vulkan from both automatic passes.
	registry.RegisterBackend(dx12, "D3D12", CreateFake<dx12>, 100, false);
	registry.RegisterBackend(web, "WebGPU", CreateFake<web>, 60, false);
	return CheckSelection("education WGL", dx11, "", false, {{dx11, hw, cpu}, {gl, hw, gpu}}, gl) &&
		CheckSelection("education WARP", dx11, "", false, {{dx11, hw}, {gl, hw}, {dx11, sw, cpu}}, dx11) &&
		CheckSelection("education D3D11 retry", dx11, "--renderer=d3d11 graphicsrestart=1", false,
			{{dx11, hw}, {gl, hw}, {dx11, sw, cpu}}, dx11) &&
		CheckSelection("education OpenGL retry", gl, "--renderer=opengl graphicsrestart=2 graphicsrecovery=opengl", false,
			{{gl, hw}, {dx11, hw, gpu}}, dx11) &&
		CheckSelection("education locked recovery", dx11, "--renderer=d3d11 graphicsrecovery=d3d11", true,
			{{dx11, hw}}, automatic) &&
		CheckSelection("education D3D12 opt-in", dx12, "--renderer=d3d12", false, {{dx12, hw, gpu}}, dx12) &&
		CheckSelection("education WebGPU opt-in", web, "--renderer=webgpu", false, {{web, hw, gpu}}, web) ? 0 : 1;
}
