#pragma once
#include "Framework/Interface/Render/IRenderContext.h"

namespace ParaEngine
{
	class RenderContextD3D12 : public IRenderContext
	{
	public:
		RenderContextD3D12() = default;
		virtual ~RenderContextD3D12() override = default;

		virtual ERHIBackend GetBackendType() const override { return ERHIBackend::D3D12; }
		virtual IRenderDevice* CreateDevice(const RenderConfiguration& cfg) override;
		virtual bool ResetDevice(IRenderDevice* device, const RenderConfiguration& cfg) override;
		static bool IsDeviceLost(const IRenderDevice* device);
		// The ordinary effects use DXIL, independently of the optional DXR path.
		static bool AcceptsShaderModel6(long queryResult, unsigned highestModel);
	};

	IRenderContext* CreateRenderContextD3D12();
}
