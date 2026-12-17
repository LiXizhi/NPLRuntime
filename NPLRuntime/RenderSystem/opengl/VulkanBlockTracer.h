#pragma once
#include "Framework/Interface/Render/IBlockSkyRayTracer.h"
#include <memory>

namespace ParaEngine
{
	// Optional compute companion of the Linux SDL OpenGL device.
	class VulkanBlockTracer : public IBlockSkyRayTracer
	{
	public:
		VulkanBlockTracer();
		~VulkanBlockTracer() override;
		bool SupportsBlockSkyTracing() override;
		bool TraceBlockSky(const std::vector<BlockSkySpan>& spans, IRHITexture* atlas, const std::vector<BlockRayQuad>& quads = {}) override;
		bool TraceBlockReflections(const BlockReflectionView& view, IRHITexture* depth, IRHITexture* normal,
			IRHITexture* material, IRHITexture* sceneColor, IRHITexture* output, const PlayerReflectionMesh* player) override;

	private:
		struct State;
		std::unique_ptr<State> state;
		bool attempted = false;
	};
}
