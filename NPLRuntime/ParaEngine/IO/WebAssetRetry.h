#pragma once

namespace ParaEngine
{
	// The browser reports transport failures as status 0. Only buffered manifest
	// GETs use this policy, before a response is handed to the asset loader.
	inline int WebAssetRetryDelayMs(long status, unsigned retries, float jitter)
	{
		switch (status)
		{
		case 0:
		case 408:
		case 429:
		case 500:
		case 502:
		case 503:
		case 504:
			break;
		default:
			return 0;
		}

		// Stagger the requests when an entire batch loses its connection.
		if (retries == 0)
			return 300 + static_cast<int>(250 * jitter);
		if (retries == 1)
			return 1200 + static_cast<int>(500 * jitter);
		return 0;
	}
}
