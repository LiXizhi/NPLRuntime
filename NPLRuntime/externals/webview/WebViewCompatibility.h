#pragma once

#include <windows.h>
#include <dcomp.h>
#if defined(_MSC_VER)
#include <delayimp.h>
#include <evntprov.h>
#include <cstring>
#endif

namespace WebViewCompatibility
{
	inline bool TryCreateDevice(HMODULE module, IDCompositionDevice** device)
	{
		if (!module)
			return false;
		auto create = reinterpret_cast<decltype(&DCompositionCreateDevice)>(
			GetProcAddress(module, "DCompositionCreateDevice"));
		return create && SUCCEEDED(create(nullptr, IID_PPV_ARGS(device))) && *device;
	}

#if defined(_MSC_VER)
	// WebView2LoaderStatic uses this only for trace provider metadata.
	inline ULONG WINAPI UnsupportedProviderInfo(REGHANDLE, EVENT_INFO_CLASS, PVOID, ULONG)
	{
		return ERROR_NOT_SUPPORTED;
	}

	inline FARPROC WINAPI OnDelayLoadFailure(unsigned reason, PDelayLoadInfo info)
	{
		if (reason == dliFailGetProc && info->dlp.fImportByName &&
			_stricmp(info->szDll, "advapi32.dll") == 0 &&
			std::strcmp(info->dlp.szProcName, "EventSetInformation") == 0)
			return reinterpret_cast<FARPROC>(&UnsupportedProviderInfo);
		return nullptr;
	}
#endif
}
