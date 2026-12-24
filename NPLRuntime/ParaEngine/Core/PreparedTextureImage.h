#pragma once
#include "ParaImage.h"
#include "TexturePreparation.h"
#include <vector>

namespace ParaEngine
{
	// Image policy is sampled on the device thread before dispatch, then
	// resolved again at upload in case the caller changed the format.
	struct TextureEntity;
	namespace TexturePreparation
	{
		PixelFormat ResolveTextureFormat(TextureEntity& texture, PixelFormat requested);
	}

	// Private to an async request. The decoded pixels remain authoritative if
	// the current device or a _32bits override rejects the prepared blocks.
	class PreparedTextureImage final : private TexturePreparation::Reservation, public ParaImage
	{
	public:
		friend class CTextureProcessor;
		enum class Result { Ready, Invalid };
		Result Prepare(const unsigned char* data, std::size_t size, PixelFormat requested, bool allowBlocks);
		bool hasAlpha = false;
		bool blockAllocationFailed = false;
		PixelFormat blockFormat = PixelFormat::Unknown;
		std::vector<std::uint8_t> blocks;
	};
}
