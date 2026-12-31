#pragma once

#include <cstddef>
#include <vector>

namespace ParaEngine
{
	// The desktop theme ships uncompressed, bottom-up BGR(A) TGA cursors.
	// Convert to top-down RGBA with a top-left hotspot.
	inline bool DecodeCursorTga(const unsigned char* data, std::size_t size,
		std::vector<unsigned char>& rgba, int& width, int& height)
	{
		if (!data || size < 18 || data[1] || data[2] != 2 ||
			(data[16] != 24 && data[16] != 32) || (data[17] & 0xc0))
			return false;
		const int w = data[12] | (data[13] << 8);
		const int h = data[14] | (data[15] << 8);
		const int stride = data[16] / 8;
		const std::size_t start = 18 + data[0];
		if (w < 1 || h < 1 || w > 256 || h > 256 || start + w * h * stride > size)
			return false;
		width = w;
		height = h;
		rgba.resize(w * h * 4);
		for (int y = 0; y < h; ++y)
		{
			const int row = (data[17] & 32) ? y : h - y - 1;
			for (int x = 0; x < w; ++x)
			{
				const int col = (data[17] & 16) ? w - x - 1 : x;
				const auto* pixel = data + start + (row * w + col) * stride;
				auto* out = rgba.data() + (y * w + x) * 4;
				out[0] = pixel[2];
				out[1] = pixel[1];
				out[2] = pixel[0];
				out[3] = stride == 4 ? pixel[3] : 255;
			}
		}
		return true;
	}
}
