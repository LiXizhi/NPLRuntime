#pragma once
#include <cstdint>
#include <memory>

namespace ParaEngine
{
	class IRenderDevice;
	class IRHITexture;
	enum class PixelFormat;

	// A worker owns the unbound allocation. Only the render thread may install a view.
	class IPreparedTexture
	{
	public:
		virtual ~IPreparedTexture() = default;
		virtual void Allocate() = 0;
		virtual IRHITexture* Finish(IRenderDevice& device) = 0;
	};

	class IBackgroundTextureDevice
	{
	public:
		virtual ~IBackgroundTextureDevice() = default;
		virtual std::unique_ptr<IPreparedTexture> PrepareSampledTexture(uint32_t width,
			uint32_t height, PixelFormat format, uint32_t mipLevels) = 0;
	};
}
