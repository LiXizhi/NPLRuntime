#pragma once
#include "RenderTypes.h"
#include "Framework/Interface/Render/RHITypes.h"
#include <stdint.h>
namespace ParaEngine
{
	// HardwareFirst is a dispatch request. Each Windows context receives a
	// concrete pass. Other hosts and direct context users retain Default.
	enum class ERHIAdapterPolicy : uint8_t
	{
		Default,
		HardwareFirst,
		HardwareOnly,
		SoftwareOnly
	};

	class IRenderDevice;
	struct RenderConfiguration
	{
		bool isWindowed;
		PixelFormat colorFormat;
		PixelFormat depthStencilFormat;
		uint32_t msaaSamples; ///< MSAA samples
		uint32_t screenWidth;
		uint32_t screenHeight;

		IRenderWindow* renderWindow;
		ERHIBackend preferredBackend;
		bool debugValidation;
		bool allowSoftwareFallback;
		bool allowBackendFallback = true;
		ERHIAdapterPolicy adapterPolicy = ERHIAdapterPolicy::Default;
		void (*reportBackendAttempt)(ERHIBackend, ERHIAdapterPolicy, const char*) = nullptr;
		bool (*verifyStartup)(IRenderDevice*, ERHIBackend) = nullptr;

		RenderConfiguration()
			: isWindowed(true)
			, colorFormat(PixelFormat::A8R8G8B8)
			, depthStencilFormat(PixelFormat::D24S8)
			, msaaSamples(0)
			, screenWidth(1024)
			, screenHeight(768)
			, renderWindow(nullptr)
			, preferredBackend(ERHIBackend::Auto)
			, debugValidation(false)
			, allowSoftwareFallback(true)
		{

		}
	};

}

