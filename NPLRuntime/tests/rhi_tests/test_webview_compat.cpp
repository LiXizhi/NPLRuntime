// Exercise missing Windows 8 APIs without creating a browser or installing a runtime.
#include "WebViewCompatibility.h"

int main()
{
	IDCompositionDevice* device = nullptr;
	if (WebViewCompatibility::TryCreateDevice(nullptr, &device) ||
		WebViewCompatibility::TryCreateDevice(GetModuleHandleW(L"kernel32.dll"), &device) || device)
		return 1;

	DelayLoadInfo info{};
	info.szDll = "ADVAPI32.dll";
	info.dlp.fImportByName = TRUE;
	info.dlp.szProcName = "EventSetInformation";
	auto failure = WebViewCompatibility::OnDelayLoadFailure;
	auto providerInfo = reinterpret_cast<decltype(&WebViewCompatibility::UnsupportedProviderInfo)>(
		failure(dliFailGetProc, &info));
	if (!providerInfo || providerInfo(0, EventProviderSetTraits, nullptr, 0) != ERROR_NOT_SUPPORTED)
		return 2;
	if (failure(dliFailLoadLib, &info))
		return 3;
	info.szDll = "another.dll";
	if (failure(dliFailGetProc, &info))
		return 4;
	info.szDll = "advapi32.dll";
	info.dlp.szProcName = "RegGetValueW";
	if (failure(dliFailGetProc, &info))
		return 5;
	info.dlp.fImportByName = FALSE;
	info.dlp.dwOrdinal = 1;
	return failure(dliFailGetProc, &info) ? 6 : 0;
}
