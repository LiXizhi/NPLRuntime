#include "WindowsAdapterSelection.h"

#if !defined(_WIN64) && __has_include(<d3dkmthk.h>)
#include <d3dkmthk.h>
#endif

namespace ParaEngine
{
	namespace WindowsAdapterSelection
	{
		std::uint64_t DedicatedBytes(LUID luid, SIZE_T dxgiBytes)
		{
#if !defined(_WIN64) && __has_include(<d3dkmthk.h>)
			// DXGI reports SIZE_T and can cap a WOW64 process at 3 GiB. Query
			// the same adapter's 64-bit segment size, never its changing budget.
			HMODULE gdi = ::GetModuleHandleW(L"gdi32.dll");
			if (!gdi)
				return dxgiBytes;
			auto open = reinterpret_cast<PFND3DKMT_OPENADAPTERFROMLUID>(::GetProcAddress(gdi, "D3DKMTOpenAdapterFromLuid"));
			auto query = reinterpret_cast<PFND3DKMT_QUERYADAPTERINFO>(::GetProcAddress(gdi, "D3DKMTQueryAdapterInfo"));
			auto close = reinterpret_cast<PFND3DKMT_CLOSEADAPTER>(::GetProcAddress(gdi, "D3DKMTCloseAdapter"));
			if (!open || !query || !close)
				return dxgiBytes;

			D3DKMT_OPENADAPTERFROMLUID request = {};
			request.AdapterLuid = luid;
			if (open(&request) < 0)
				return dxgiBytes;
			D3DKMT_SEGMENTSIZEINFO segments = {};
			D3DKMT_QUERYADAPTERINFO info = {};
			info.hAdapter = request.hAdapter;
			info.Type = KMTQAITYPE_GETSEGMENTSIZE;
			info.pPrivateDriverData = &segments;
			info.PrivateDriverDataSize = sizeof(segments);
			const auto result = query(&info);
			D3DKMT_CLOSEADAPTER release = {};
			release.hAdapter = request.hAdapter;
			close(&release);
			if (result >= 0 && segments.DedicatedVideoMemorySize > dxgiBytes)
				return segments.DedicatedVideoMemorySize;
#endif
			return dxgiBytes;
		}
	}
}
