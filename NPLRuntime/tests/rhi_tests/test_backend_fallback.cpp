#include "RHIBackendRegistry.h"
#include <cstdio>
#include <memory>

using namespace ParaEngine;

namespace
{
	using Backend = ERHIBackend;
	std::vector<Backend> attempted;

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
	return CheckOrder(Backend::D3D11, { Backend::D3D11, Backend::D3D12, Backend::OpenGL, Backend::Null }) ? 0 : 1;
}
