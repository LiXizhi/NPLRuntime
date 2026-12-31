#include "ParaEngine.h"
#include "ParaEngineSettings.h"
#include "util/os_calls.h"
#include "util/StringHelper.h"
#include "ObjectAutoReleasePool.h"
#include "AttributesManager.h"
#include "PluginManager.h"
#include "MeshPhysicsObject.h"
#include "MeshObject.h"
#include "MissileObject.h"
#include "BipedObject.h"
#include "BMaxModel/BMaxObject.h"
#include "SkyMesh.h"
#include "BlockPieceParticle.h"
#include "ContainerObject.h"
#include "RenderTarget.h"
#include "WeatherEffect.h"
#include "OverlayObject.h"
#include "LightObject.h"
#include "NPLRuntime.h"
#include "EventsCenter.h"
#include "BootStrapper.h"
#include "NPL/NPLHelper.h"
#include "AISimulator.h"
#include "AsyncLoader.h"
#include "FileManager.h"
#include "Archive.h"
#include "NPLPackageConfig.h"
#include "IO/ResourceEmbedded.h"
#include "2dengine/GUIRoot.h"
#include "2dengine/GUIMouseVirtual.h"
#include "FrameRateController.h"
#include "FileLogger.h"
#include "InfoCenter/ICDBManager.h"
#include "InfoCenter/ICConfigManager.h"
#include "SceneObject.h"
#include "ParaWorldAsset.h"
#include "terrain/Terrain.h"
#include "ViewportManager.h"
#include "MoviePlatform.h"
#include "Framework/Common/Time/ParaTimer.h"
#include "EnvironmentSim.h"
#include "AutoCamera.h"
#include "BlockEngine/BlockWorldClient.h"
#include "BlockEngine/BlockWorldManager.h"
#include "ObjectManager.h"
#include "2dengine/GUIHighlight.h"
#include "3dengine/AudioEngine2.h"
#include "WindowsApplication.h"
#include "WindowsSingleInstance.h"
#include <cstdlib>
#include "Core/FrameStageTrace.h"
#include "RenderWindowDelegate.h"
#include "DynamicAttributeField.h"
#include "ParaEngineInfo.h"
#include "OSWindows.h"
#include <timeapi.h>
#include "GuiConsole.h"
#include "RHIBackendRegistry.h"
#include "FxCompiler.h"
#include "IO/ParaFile.h"
#include "IO/FileUtils.h"

#if defined(PARA_RHI_HAS_VULKAN) && __has_include("RenderContextVulkan.h")
#include "RenderContextVulkan.h"
#define PARA_WIN_HAS_VULKAN_CTX 1
#endif
#if defined(PARA_RHI_HAS_D3D12) && __has_include("RenderContextD3D12.h")
#include "RenderContextD3D12.h"
#define PARA_WIN_HAS_D3D12_CTX 1
#endif
#ifdef PARA_RHI_HAS_D3D11
#include "RenderContextD3D11.h"
#endif
#ifdef PARA_RHI_HAS_OPENGL
#include "Render/context/wgl/RenderContextWGL.h"
#endif
#if defined(PARA_RHI_HAS_WEBGPU) && __has_include("RenderContextWebGPU.h")
#include "RenderContextWebGPU.h"
#define PARA_WIN_HAS_WEBGPU_CTX 1
#endif

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <sstream>
#include <thread>
#include <vector>
#include <objbase.h>
#include <objidl.h>
#include <VersionHelpers.h>
#include <gdiplus.h>
#include "resource.h"

HINSTANCE g_hAppInstance = nullptr;

ParaEngine::IParaEngineApp* CreateParaEngineApp()
{
	return new ParaEngine::CWindowsApplication(g_hAppInstance);
}

namespace ParaEngine
{
	namespace
	{
		constexpr int kMaxEffectCacheBytes = 32 * 1024 * 1024;

		std::string EffectCachePath(const std::string& key)
		{
			return CParaFile::GetWritablePath() + "temp/shader_cache/" + key;
		}

		bool ReadEffectCache(const std::string& key, std::vector<uint8_t>& bytes)
		{
			const auto path = EffectCachePath(key);
			if (!CParaFile::DoesFileExist(path.c_str()))
				return false;
			const int size = CParaFile::GetFileSize(path.c_str());
			if (size <= 0 || size > kMaxEffectCacheBytes)
				return false;
			auto file = CFileUtils::OpenFile(path.c_str(), true, false);
			if (!file.IsValid())
				return false;
			bytes.resize(size);
			const int count = CFileUtils::ReadBytes(file, bytes.data(), size);
			CFileUtils::CloseFile(file);
			return count == size;
		}

		void WriteEffectCache(const std::string& key, const std::vector<uint8_t>& bytes)
		{
			if (bytes.empty() || bytes.size() > kMaxEffectCacheBytes)
				return;
			const auto path = EffectCachePath(key);
			// Publish only closed, complete files, even when two clients compile at once.
			const auto temp = path + "." + std::to_string(GetCurrentProcessId()) + "." +
				std::to_string(GetCurrentThreadId()) + ".tmp";
			CParaFile file;
			if (!file.CreateNewFile(temp.c_str()))
				return;
			const int size = static_cast<int>(bytes.size());
			const int written = file.write(bytes.data(), size);
			file.close();
			if (written != size || CParaFile::GetFileSize(temp.c_str()) != size ||
				!CParaFile::MoveFile(temp.c_str(), path.c_str()))
				CFileUtils::DeleteFile(temp.c_str());
		}

		HKEY ResolveRootHKey(const std::string& rootKey)
		{
			if (rootKey == "HKCR" || rootKey == "HKEY_CLASSES_ROOT")
				return HKEY_CLASSES_ROOT;
			if (rootKey == "HKLM" || rootKey == "HKEY_LOCAL_MACHINE")
				return HKEY_LOCAL_MACHINE;
			if (rootKey == "HKCU" || rootKey == "HKEY_CURRENT_USER")
				return HKEY_CURRENT_USER;
			if (rootKey == "HKU" || rootKey == "HKEY_USERS")
				return HKEY_USERS;
			return HKEY_CURRENT_USER;
		}

		std::wstring NormalizeRegSubKeyW(const std::string& subKeyUtf8)
		{
			std::string normalized = subKeyUtf8;
			for (char& ch : normalized)
			{
				if (ch == '/')
					ch = '\\';
			}
			while (!normalized.empty() && normalized.front() == '\\')
				normalized.erase(normalized.begin());
			return StringHelper::MultiByteToWideChar(normalized.c_str(), CP_UTF8);
		}

		HKEY OpenOrCreateRegKey(const std::string& rootKey, const std::string& subKey, REGSAM samDesired, bool bCreate)
		{
			HKEY hRoot = ResolveRootHKey(rootKey);
			std::wstring wSubKey = NormalizeRegSubKeyW(subKey);
			HKEY hKey = nullptr;
			LONG lRet = ERROR_SUCCESS;
			if (bCreate)
			{
				DWORD dwDisposition = 0;
				lRet = ::RegCreateKeyExW(
					hRoot,
					wSubKey.c_str(),
					0,
					nullptr,
					REG_OPTION_NON_VOLATILE,
					samDesired,
					nullptr,
					&hKey,
					&dwDisposition);
			}
			else
			{
				lRet = ::RegOpenKeyExW(hRoot, wSubKey.c_str(), 0, samDesired, &hKey);
			}

			if (lRet != ERROR_SUCCESS)
			{
				return nullptr;
			}
			return hKey;
		}

		void BringHwndToForegroundForce(HWND hWnd)
		{
			if (!hWnd || !::IsWindow(hWnd))
				return;
			HWND hFore = ::GetForegroundWindow();
			if (hFore == hWnd)
				return;
			DWORD dwForeThread = hFore ? ::GetWindowThreadProcessId(hFore, nullptr) : 0;
			DWORD dwTargetThread = ::GetWindowThreadProcessId(hWnd, nullptr);
			if (dwForeThread != 0 && dwTargetThread != 0 && dwForeThread != dwTargetThread)
			{
				::AttachThreadInput(dwForeThread, dwTargetThread, TRUE);
				::SetForegroundWindow(hWnd);
				::BringWindowToTop(hWnd);
				::AttachThreadInput(dwForeThread, dwTargetThread, FALSE);
			}
			else
			{
				::SetForegroundWindow(hWnd);
				::BringWindowToTop(hWnd);
			}
		}

		void GraphicsMessage(HWND owner, const wchar_t* chinese, const wchar_t* english)
		{
			if (::GetEnvironmentVariableW(L"PARAENGINE_NO_CRASH_DIALOG", nullptr, 0))
				return;
			const bool zh = PRIMARYLANGID(::GetUserDefaultUILanguage()) == LANG_CHINESE;
			::MessageBoxW(owner, zh ? chinese : english, zh ? L"图形设备" : L"Graphics device",
				MB_OK | MB_ICONWARNING | MB_SETFOREGROUND);
		}

		std::wstring GameExecutableForRestart()
		{
			std::wstring path(32768, L'\0');
			const DWORD size = ::GetModuleFileNameW(nullptr, path.data(), static_cast<DWORD>(path.size()));
			if (!size || size >= path.size())
				return {};
			path.resize(size);

			// The Win32 retail EXE hosts the engine DLL. Other DLL hosts own their lifecycle.
			HMODULE engineModule = nullptr;
			::GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
				reinterpret_cast<LPCWSTR>(&CreateParaEngineApp), &engineModule);
			const wchar_t* name = path.c_str() + (path.find_last_of(L"\\/") + 1);
			if (engineModule != ::GetModuleHandleW(nullptr) &&
				_wcsicmp(name, L"ParaEngineClient.exe") && _wcsicmp(name, L"ParaEngineClient_d.exe"))
				return {};
			return path;
		}

		unsigned long long ProcessCreationTime(HANDLE process)
		{
			FILETIME created, exited, kernel, user;
			if (!::GetProcessTimes(process, &created, &exited, &kernel, &user))
				return 0;
			return (static_cast<unsigned long long>(created.dwHighDateTime) << 32) | created.dwLowDateTime;
		}

		bool PreviousGameExited(const char* previous, bool& restarted)
		{
			restarted = false;
			DWORD pid;
			unsigned long long created;
			if (!previous || !WindowsGraphicsRecovery::Restart::ParseParent(previous, pid, created))
				return true;
			restarted = true;
			if (pid == ::GetCurrentProcessId()) return true; // PID was reused
			HANDLE process = ::OpenProcess(SYNCHRONIZE | PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
			if (!process)
				return ::GetLastError() == ERROR_INVALID_PARAMETER; // PID no longer exists
			const auto actual = ProcessCreationTime(process);
			const bool exited = (actual && actual != created) || ::WaitForSingleObject(process, 15000) == WAIT_OBJECT_0;
			::CloseHandle(process);
			return exited;
		}

		bool RestartGame(const std::wstring& directory, const WindowsGraphicsRecovery::Restart& restart)
		{
			const std::wstring exe = GameExecutableForRestart();
			if (exe.empty() || directory.empty())
				return false;
			// Skip the original executable, retaining the UTF-16 arguments.
			const wchar_t* args = ::GetCommandLineW();
			while (*args == L' ' || *args == L'\t') ++args;
			bool quoted = false;
			while (*args && (quoted || (*args != L' ' && *args != L'\t')))
			{
				if (*args++ == L'"') quoted = !quoted;
			}
			// A single-instance host forwards its whole command line to the first ParaWorld window.
			// If another game is open, do not send this player's launch arguments to it.
			const std::string utf8 = StringHelper::WideCharToMultiByte(args, CP_UTF8);
			const auto target = WindowsSingleInstance::ProtocolTarget(utf8);
			const bool single = wcsstr(args, L"-single") || WindowsSingleInstance::HasSingleInstanceFlag(utf8) ||
				(!WindowsSingleInstance::IsParacraft(target) && wcsstr(args, L"single=\"true\""));
			if (single && WindowsSingleInstance::FindWindowForClient(target, RenderWindowWin32::ClassName))
				return false;
			auto command = restart.Command(exe, args, ::GetCurrentProcessId(), ProcessCreationTime(::GetCurrentProcess()));
			if (command.empty()) return false;
			STARTUPINFOW startup = {};
			startup.cb = sizeof(startup);
			PROCESS_INFORMATION child = {};
			if (!::CreateProcessW(exe.c_str(), command.data(), nullptr, nullptr, FALSE, 0, nullptr, directory.c_str(), &startup, &child))
				return false;
			::CloseHandle(child.hThread);
			::CloseHandle(child.hProcess);
			return true;
		}
	} // anonymous namespace

	CWindowsApplication::CWindowsApplication(HINSTANCE hInstance)
		: m_hInst(hInstance)
		, m_hExternalWnd(nullptr)
		, m_bIsExternalWindow(false)
		, m_dwWinThreadID(::GetCurrentThreadId())
		, m_dwCoreUsage(PE_USAGE_STANDALONE | PE_USAGE_OWN_D3D | PE_USAGE_OWN_WINDOW)
		, m_nCreationWidth(1020)
		, m_nCreationHeight(680)
		, m_nMultiSampleType(0)
		, m_nMultiSampleQuality(0)
		, m_hMenu(nullptr)
		, m_bComInitialized(false)
		, m_gdiplusToken(0)
		, m_bUpdateScreenDevice(false)
		, m_bSizeChanged(false)
		, m_bModeChanged(false)
		, m_bAllowWindowClosing(true)
		, m_bHasNewConfig(false)
		, m_bIgnoreSizeChange(false)
		, m_bPassiveRendering(false)
		, m_bAutoLowerFrameRateWhenNotFocused(false)
		, m_bToggleSoundWhenNotFocused(false)
		, m_savedWindowStyle(0)
		, m_bInBorderlessFullscreen(false)
	{
		memset(&m_wpPrev, 0, sizeof(m_wpPrev));
		m_wpPrev.length = sizeof(m_wpPrev);

		HRESULT hrCom = ::CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
		if (SUCCEEDED(hrCom))
		{
			m_bComInitialized = true;
		}

		Gdiplus::GdiplusStartupInput gdiplusStartupInput;
		ULONG_PTR gdiplusToken = 0;
		if (Gdiplus::GdiplusStartup(&gdiplusToken, &gdiplusStartupInput, nullptr) == Gdiplus::Ok)
		{
			m_gdiplusToken = static_cast<uintptr_t>(gdiplusToken);
		}
	}

	CWindowsApplication::~CWindowsApplication()
	{
		if (m_hMenu)
		{
			::DestroyMenu(m_hMenu);
			m_hMenu = nullptr;
		}
		if (m_gdiplusToken != 0)
		{
			Gdiplus::GdiplusShutdown(static_cast<ULONG_PTR>(m_gdiplusToken));
			m_gdiplusToken = 0;
		}
		if (m_bComInitialized)
		{
			::CoUninitialize();
			m_bComInitialized = false;
		}
	}

	void CWindowsApplication::GameToClient(int& inout_x, int& inout_y, bool bInBackbuffer /*= true*/)
	{
		HWND hWnd = CGlobals::GetAppHWND();
		auto pWinDelegate = static_cast<RenderWindowDelegate*>(m_pRenderWindow);

		if (pWinDelegate && pWinDelegate->IsRotateScreen())
		{
			// Inverse of counter-clockwise rotation (render_x = h - 1 - win_y, render_y = win_x)
			const int renderX = inout_x;
			const int renderY = inout_y;
			inout_x = renderY;
			inout_y = std::max(0, pWinDelegate->m_window_height - 1 - renderX);
		}

		if (bInBackbuffer && hWnd && ::IsWindow(hWnd))
		{
			RECT rcClient = {};
			if (::GetClientRect(hWnd, &rcClient))
			{
				const int clientW = rcClient.right - rcClient.left;
				const int clientH = rcClient.bottom - rcClient.top;
				int backW = static_cast<int>(m_cfg.screenWidth);
				int backH = static_cast<int>(m_cfg.screenHeight);
				if (pWinDelegate && pWinDelegate->IsRotateScreen())
				{
					std::swap(backW, backH);
				}
				if (clientW > 0 && clientH > 0 && backW > 0 && backH > 0
					&& (clientW != backW || clientH != backH))
				{
					inout_x = static_cast<int>(std::lround(static_cast<double>(inout_x) * static_cast<double>(clientW) / static_cast<double>(backW)));
					inout_y = static_cast<int>(std::lround(static_cast<double>(inout_y) * static_cast<double>(clientH) / static_cast<double>(backH)));
				}
			}
		}
	}

	void CWindowsApplication::ClientToGame(int& inout_x, int& inout_y, bool bInBackbuffer /*= true*/)
	{
		HWND hWnd = CGlobals::GetAppHWND();
		auto pWinDelegate = static_cast<RenderWindowDelegate*>(m_pRenderWindow);

		if (bInBackbuffer && hWnd && ::IsWindow(hWnd))
		{
			RECT rcClient = {};
			if (::GetClientRect(hWnd, &rcClient))
			{
				const int clientW = rcClient.right - rcClient.left;
				const int clientH = rcClient.bottom - rcClient.top;
				int backW = static_cast<int>(m_cfg.screenWidth);
				int backH = static_cast<int>(m_cfg.screenHeight);
				if (pWinDelegate && pWinDelegate->IsRotateScreen())
				{
					std::swap(backW, backH);
				}
				if (clientW > 0 && clientH > 0 && backW > 0 && backH > 0
					&& (clientW != backW || clientH != backH))
				{
					inout_x = static_cast<int>(std::lround(static_cast<double>(inout_x) * static_cast<double>(backW) / static_cast<double>(clientW)));
					inout_y = static_cast<int>(std::lround(static_cast<double>(inout_y) * static_cast<double>(backH) / static_cast<double>(clientH)));
				}
			}
		}

		if (pWinDelegate && pWinDelegate->IsRotateScreen())
		{
			pWinDelegate->WindowXYToRenderXY(inout_x, inout_y, inout_x, inout_y);
		}
	}

	void CWindowsApplication::GetCursorPosition(int* pX, int* pY, bool bInBackbuffer /*= true*/)
	{
		int x = 0;
		int y = 0;
		if (IsTouchInputting() && CGUIRoot::GetInstance() && CGUIRoot::GetInstance()->GetMouse())
		{
			CGUIRoot::GetInstance()->GetMouse()->GetDeviceCursorPos(x, y);
		}
		else
		{
			POINT ptCursor = { 0, 0 };
			if (::GetCursorPos(&ptCursor))
			{
				HWND hWnd = CGlobals::GetAppHWND();
				if (hWnd && ::IsWindow(hWnd))
				{
					::ScreenToClient(hWnd, &ptCursor);
				}
				x = static_cast<int>(ptCursor.x);
				y = static_cast<int>(ptCursor.y);
				ClientToGame(x, y, bInBackbuffer);
			}
		}
		if (pX)
			*pX = x;
		if (pY)
			*pY = y;
	}

	void CWindowsApplication::SetRefreshTimer(float fTimeInterval, int nFrameRateControl /*= 0*/)
	{
		CParaEngineAppBase::SetRefreshTimer(fTimeInterval, nFrameRateControl);
	}

	bool CWindowsApplication::AppHasFocus()
	{
		if (!IsAppActive())
			return false;
		HWND hMain = GetMainWindow();
		if (!hMain || !::IsWindow(hMain))
			return m_bActive;
		HWND hFocus = ::GetFocus();
		for (int depth = 0; depth < 4 && hFocus != nullptr; ++depth)
		{
			if (hFocus == hMain)
				return true;
			hFocus = ::GetParent(hFocus);
		}
		HWND hFore = ::GetForegroundWindow();
		if (hFore == hMain || (hFore && ::IsChild(hFore, hMain)))
			return true;
		auto pWinDelegate = static_cast<RenderWindowDelegate*>(m_pRenderWindow);
		return pWinDelegate ? pWinDelegate->HasFocus() : m_bActive;
	}

	void CWindowsApplication::ActivateApp(bool bActivate)
	{
		const bool wasActive = m_bActive;
		CParaEngineAppBase::ActivateApp(bActivate);
#ifndef _WIN64
		if (!bActivate) m_warpPriority.Reset();
#endif

		if (m_pGUIRoot.get())
		{
			if (m_pGUIRoot->IsActive() != bActivate)
			{
				if (bActivate)
					m_pGUIRoot->ActivateRoot();
				else
					m_pGUIRoot->InactivateRoot();
			}
		}

		if (wasActive != bActivate && m_bToggleSoundWhenNotFocused && m_bAudioEngineInitialized)
		{
			CAudioEngine2::GetInstance()->OnSwitch(bActivate);
		}

		if (wasActive != bActivate && m_bAutoLowerFrameRateWhenNotFocused)
		{
			const float fLowTimer = 1.0f / 20.0f;
			const float fCurrent = (GetRefreshTimer() <= 0.0f) ? IDEAL_FRAME_RATE : GetRefreshTimer();
			if (!bActivate)
			{
				if (fCurrent < fLowTimer)
				{
					m_fSavedRefreshInterval = GetRefreshTimer();
					SetRefreshTimer(fLowTimer, m_nFrameRateControl);
				}
			}
			else if (m_fSavedRefreshInterval)
			{
				SetRefreshTimer(*m_fSavedRefreshInterval, m_nFrameRateControl);
				m_fSavedRefreshInterval.reset();
			}
		}
	}

	bool CWindowsApplication::IsSlateMode()
	{
		return (::GetSystemMetrics(SM_CONVERTIBLESLATEMODE) == 0);
	}

	void CWindowsApplication::GetStats(string& output, DWORD dwFields)
	{
		if (dwFields == 0)
		{
			std::ostringstream oss;
			if (m_pRenderDevice)
			{
				const RHIDeviceCaps& caps = m_pRenderDevice->GetCaps();
				oss << "Backend: " << (caps.backendName ? caps.backendName : "Unknown") << "\n";
				oss << "Adapter: " << (caps.adapterName ? caps.adapterName : "Unknown") << "\n";
				oss << "SoftwareAdapter: " << (caps.isSoftwareAdapter ? 1 : 0) << "\n";
				oss << "FeatureLevel: 0x" << std::hex << caps.featureLevel << std::dec
					<< " (SM " << caps.GetShaderModelMajor() << ")\n";
				oss << "MaxSimultaneousRTs: " << caps.maxSimultaneousRTs
					<< ", MaxTextureSize: " << caps.maxTextureSize << "\n";
			}
			else
			{
				oss << "Backend: Null\n";
			}
			oss << "Resolution: " << m_cfg.screenWidth << "x" << m_cfg.screenHeight
				<< (m_cfg.isWindowed ? " (Windowed)" : " (Fullscreen)") << "\n";
			oss << "FPS: " << GetFPS();
			output = oss.str();
		}
		else
		{
			output = COSInfo::GetSystemInfoString((dwFields & 2) != 0);
		}
	}

	bool CWindowsApplication::WriteRegStr(const string& root_key, const string& sSubKey, const string& name, const string& value)
	{
		HKEY hKey = OpenOrCreateRegKey(root_key, sSubKey, KEY_SET_VALUE, true);
		if (!hKey)
		{
			OUTPUT_LOG("warning: WriteRegStr failed to open/create %s\\%s\n", root_key.c_str(), sSubKey.c_str());
			return false;
		}

		std::wstring wName = StringHelper::MultiByteToWideChar(name.c_str(), CP_UTF8);
		std::wstring wValue = StringHelper::MultiByteToWideChar(value.c_str(), CP_UTF8);
		const DWORD cbData = static_cast<DWORD>((wValue.size() + 1) * sizeof(wchar_t));
		LONG lRet = ::RegSetValueExW(
			hKey,
			wName.empty() ? nullptr : wName.c_str(),
			0,
			REG_SZ,
			reinterpret_cast<const BYTE*>(wValue.c_str()),
			cbData);
		::RegCloseKey(hKey);

		if (lRet != ERROR_SUCCESS)
		{
			OUTPUT_LOG("warning: WriteRegStr failed to set %s\\%s:%s (err=%ld)\n", root_key.c_str(), sSubKey.c_str(), name.c_str(), lRet);
			return false;
		}
		return true;
	}

	const char* CWindowsApplication::ReadRegStr(const string& root_key, const string& sSubKey, const string& name)
	{
		thread_local static std::string s_regStrResult;
		s_regStrResult.clear();

		HKEY hKey = OpenOrCreateRegKey(root_key, sSubKey, KEY_QUERY_VALUE, false);
		if (!hKey)
		{
			return nullptr;
		}

		std::wstring wName = StringHelper::MultiByteToWideChar(name.c_str(), CP_UTF8);
		DWORD dwType = 0;
		DWORD cbData = 0;
		LONG lRet = ::RegQueryValueExW(
			hKey,
			wName.empty() ? nullptr : wName.c_str(),
			nullptr,
			&dwType,
			nullptr,
			&cbData);
		if (lRet != ERROR_SUCCESS)
		{
			::RegCloseKey(hKey);
			// Legacy ParaEngine ReadRegStr returns "" when the key itself exists
			// and the unnamed default value ("") is queried but unset.
			if (name.empty() && lRet == ERROR_FILE_NOT_FOUND)
				return s_regStrResult.c_str();
			return nullptr;
		}

		if ((dwType == REG_SZ || dwType == REG_EXPAND_SZ) && cbData > 0)
		{
			std::vector<wchar_t> wBuf((cbData / sizeof(wchar_t)) + 2, L'\0');
			DWORD cbRead = cbData;
			lRet = ::RegQueryValueExW(
				hKey,
				wName.empty() ? nullptr : wName.c_str(),
				nullptr,
				&dwType,
				reinterpret_cast<LPBYTE>(wBuf.data()),
				&cbRead);
			::RegCloseKey(hKey);
			if (lRet != ERROR_SUCCESS)
				return nullptr;
			s_regStrResult = StringHelper::WideCharToMultiByte(wBuf.data(), CP_UTF8);
			return s_regStrResult.c_str();
		}
		else if (dwType == REG_DWORD && cbData >= sizeof(DWORD))
		{
			DWORD dwValue = 0;
			DWORD cbRead = sizeof(DWORD);
			lRet = ::RegQueryValueExW(
				hKey,
				wName.empty() ? nullptr : wName.c_str(),
				nullptr,
				&dwType,
				reinterpret_cast<LPBYTE>(&dwValue),
				&cbRead);
			::RegCloseKey(hKey);
			if (lRet != ERROR_SUCCESS)
				return nullptr;
			s_regStrResult = std::to_string(dwValue);
			return s_regStrResult.c_str();
		}

		::RegCloseKey(hKey);
		return s_regStrResult.c_str();
	}

	bool CWindowsApplication::WriteRegDWORD(const string& root_key, const string& sSubKey, const string& name, DWORD value)
	{
		HKEY hKey = OpenOrCreateRegKey(root_key, sSubKey, KEY_SET_VALUE, true);
		if (!hKey)
		{
			OUTPUT_LOG("warning: WriteRegDWORD failed to open/create %s\\%s\n", root_key.c_str(), sSubKey.c_str());
			return false;
		}

		std::wstring wName = StringHelper::MultiByteToWideChar(name.c_str(), CP_UTF8);
		LONG lRet = ::RegSetValueExW(
			hKey,
			wName.empty() ? nullptr : wName.c_str(),
			0,
			REG_DWORD,
			reinterpret_cast<const BYTE*>(&value),
			sizeof(DWORD));
		::RegCloseKey(hKey);

		if (lRet != ERROR_SUCCESS)
		{
			OUTPUT_LOG("warning: WriteRegDWORD failed to set %s\\%s:%s (err=%ld)\n", root_key.c_str(), sSubKey.c_str(), name.c_str(), lRet);
			return false;
		}
		return true;
	}

	DWORD CWindowsApplication::ReadRegDWORD(const string& root_key, const string& sSubKey, const string& name)
	{
		HKEY hKey = OpenOrCreateRegKey(root_key, sSubKey, KEY_QUERY_VALUE, false);
		if (!hKey)
		{
			return 0;
		}

		std::wstring wName = StringHelper::MultiByteToWideChar(name.c_str(), CP_UTF8);
		DWORD dwType = 0;
		DWORD dwValue = 0;
		DWORD cbData = sizeof(DWORD);
		LONG lRet = ::RegQueryValueExW(
			hKey,
			wName.empty() ? nullptr : wName.c_str(),
			nullptr,
			&dwType,
			reinterpret_cast<LPBYTE>(&dwValue),
			&cbData);
		::RegCloseKey(hKey);

		if (lRet != ERROR_SUCCESS || dwType != REG_DWORD)
		{
			return 0;
		}
		return dwValue;
	}

	void CWindowsApplication::SetAutoLowerFrameRateWhenNotFocused(bool bEnabled)
	{
		if (!bEnabled && m_fSavedRefreshInterval)
		{
			SetRefreshTimer(*m_fSavedRefreshInterval, m_nFrameRateControl);
			m_fSavedRefreshInterval.reset();
		}
		m_bAutoLowerFrameRateWhenNotFocused = bEnabled;
	}

	bool CWindowsApplication::GetAutoLowerFrameRateWhenNotFocused()
	{
		return m_bAutoLowerFrameRateWhenNotFocused;
	}

	void CWindowsApplication::SetToggleSoundWhenNotFocused(bool bEnabled)
	{
		m_bToggleSoundWhenNotFocused = bEnabled;
	}

	bool CWindowsApplication::GetToggleSoundWhenNotFocused()
	{
		return m_bToggleSoundWhenNotFocused;
	}

	void CWindowsApplication::SetMainWindow(HWND hWnd, bool bIsExternalWindow /*= true*/)
	{
		m_hExternalWnd = hWnd;
		m_bIsExternalWindow = bIsExternalWindow;
		if (bIsExternalWindow && hWnd)
		{
			m_dwCoreUsage &= ~PE_USAGE_OWN_WINDOW;
		}
		else
		{
			m_dwCoreUsage |= PE_USAGE_OWN_WINDOW;
		}
	}

	HWND CWindowsApplication::GetMainWindow()
	{
		if (m_pRenderWindow)
		{
			HWND hWnd = reinterpret_cast<HWND>(m_pRenderWindow->GetNativeHandle());
			if (hWnd)
				return hWnd;
		}
		if (m_cfg.renderWindow)
		{
			HWND hWnd = reinterpret_cast<HWND>(m_cfg.renderWindow->GetNativeHandle());
			if (hWnd)
				return hWnd;
		}
		return m_hExternalWnd;
	}

	HINSTANCE CWindowsApplication::GetModuleHandle()
	{
		return m_hInst ? m_hInst : ::GetModuleHandleW(nullptr);
	}

	DWORD CWindowsApplication::GetCoreUsage()
	{
		return m_dwCoreUsage;
	}

	void CWindowsApplication::SetCoreUsage(DWORD dwUsage)
	{
		m_dwCoreUsage = (m_dwCoreUsage & 0xfffffff0u) | dwUsage;
	}

	bool CWindowsApplication::PostWinThreadMessage(UINT uMsg, WPARAM wParam, LPARAM lParam)
	{
		HWND hWnd = GetMainWindow();
		if (hWnd && ::IsWindow(hWnd))
		{
			return ::PostMessageW(hWnd, uMsg, wParam, lParam) != FALSE;
		}
		if (m_dwWinThreadID != 0)
		{
			return ::PostThreadMessageW(m_dwWinThreadID, uMsg, wParam, lParam) != FALSE;
		}
		return false;
	}

	void CWindowsApplication::EnablePassiveRendering(bool bEnable)
	{
		m_bPassiveRendering = bEnable;
		if (m_renderBeforeReset)
			m_renderBeforeReset = !bEnable;
		else
			setRenderEnabled(!bEnable);
	}

	bool CWindowsApplication::IsPassiveRenderingEnabled()
	{
		return m_bPassiveRendering;
	}

	void CWindowsApplication::SetAllowWindowClosing(bool bAllowClosing)
	{
		m_bAllowWindowClosing = bAllowClosing;
	}

	bool CWindowsApplication::IsWindowClosingAllowed()
	{
		return m_bAllowWindowClosing;
	}

	bool CWindowsApplication::HasNewConfig()
	{
		return m_bHasNewConfig;
	}

	void CWindowsApplication::SetHasNewConfig(bool bHasNewConfig)
	{
		m_bHasNewConfig = bHasNewConfig;
	}

	void CWindowsApplication::GetWindowCreationSize(int* pWidth, int* pHeight)
	{
		if (pWidth)
			*pWidth = m_nCreationWidth;
		if (pHeight)
			*pHeight = m_nCreationHeight;
	}

	void CWindowsApplication::SetMinUIResolution(int nWidth, int nHeight, bool bAutoUIScaling /*= true*/)
	{
		if (m_pGUIRoot.get())
			m_pGUIRoot->SetMinimumScreenSize(nWidth, nHeight, bAutoUIScaling);
	}

	void CWindowsApplication::SetMaxUIResolution(int nWidth, int nHeight, bool bAutoUIScaling /*= true*/)
	{
		if (m_pGUIRoot.get())
			m_pGUIRoot->SetMaximumScreenSize(nWidth, nHeight, bAutoUIScaling);
	}

	void CWindowsApplication::SetIgnoreWindowSizeChange(bool bIgnoreSizeChange)
	{
		m_bIgnoreSizeChange = bIgnoreSizeChange;
	}

	bool CWindowsApplication::GetIgnoreWindowSizeChange()
	{
		return m_bIgnoreSizeChange;
	}

	void CWindowsApplication::SetMultiSampleType(int nType)
	{
		if (m_nMultiSampleType != nType)
		{
			m_nMultiSampleType = nType;
			m_cfg.msaaSamples = static_cast<uint32_t>((std::max)(0, nType));
			m_bSizeChanged = true;
		}
	}

	int CWindowsApplication::GetMultiSampleType()
	{
		return m_nMultiSampleType;
	}

	void CWindowsApplication::SetMultiSampleQuality(int nType)
	{
		if (m_nMultiSampleQuality != nType)
		{
			m_nMultiSampleQuality = nType;
			m_bSizeChanged = true;
		}
	}

	int CWindowsApplication::GetMultiSampleQuality()
	{
		return m_nMultiSampleQuality;
	}

	void CWindowsApplication::ShowMenu(bool bShow)
	{
		HWND hWnd = CGlobals::GetAppHWND();
		if (!hWnd || !::IsWindow(hWnd))
			return;

		if (bShow)
		{
			if (!m_hMenu)
			{
				m_hMenu = ::LoadMenuW(GetModuleHandle(), MAKEINTRESOURCEW(IDR_MENU));
			}
			if (m_hMenu)
			{
				::SetMenu(hWnd, m_hMenu);
			}
		}
		else
		{
			::SetMenu(hWnd, nullptr);
		}
	}

	bool CWindowsApplication::InitApp(IRenderWindow* pWindow, const char* sCommandLine)
	{
		m_dwWinThreadID = ::GetCurrentThreadId();
		const DWORD dirSize = ::GetCurrentDirectoryW(0, nullptr);
		if (dirSize)
		{
			m_launchDirectory.resize(dirSize);
			const DWORD written = ::GetCurrentDirectoryW(dirSize, m_launchDirectory.data());
			m_launchDirectory.resize(written < dirSize ? written : 0);
		}
		CCommandLineParams launch(sCommandLine);
		const char* count = launch.GetAppCommandLineByParam("graphicsrestart", "0");
		const char* mode = launch.GetAppCommandLineByParam("graphicsrecovery", "");
		const char* parent = launch.GetAppCommandLineByParam("graphicsrecoveryparent", "");
		m_restart.Read(count, mode);
		bool recovery = m_restart.mode == WindowsGraphicsRecovery::Restart::Mode::Compatibility;
		bool recoveryRestart = false;
		if (!PreviousGameExited(parent, recoveryRestart))
		{
			GraphicsMessage(nullptr, L"上一次游戏仍在退出。请稍后重新启动客户端。",
				L"The previous game is still closing. Please restart the client in a moment.");
			m_recoveryStartupFailed = true;
			return false;
		}
		if (!m_hInst)
		{
			m_hInst = g_hAppInstance ? g_hAppInstance : ::GetModuleHandleW(nullptr);
		}

		// Locate working directory first so ParaEngine.sig, VerifyCommandLine, and config/config.txt resolve relative paths properly
		FindParaEngineDirectory();
		std::string verifiedCmd;
		VerifyCommandLine(sCommandLine, verifiedCmd);
		// config.txt can append its own values. Keep the renderer and NPL on
		// the same validated recovery state as the child process.
		if (recoveryRestart && m_restart.mode != WindowsGraphicsRecovery::Restart::Mode::Invalid &&
			verifiedCmd.find("graphicsre", strlen(sCommandLine)) != std::string::npos)
		{
			verifiedCmd += std::string(" graphicsrestart=") + count + " graphicsrecovery=\"" + mode +
				"\" graphicsrecoveryparent=" + parent;
		}
		SetAppCommandLine(verifiedCmd.c_str());

		BootStrapAndLoadConfig();
		LoadAndApplySettings();

		m_nCreationWidth = static_cast<int>(m_cfg.screenWidth);
		m_nCreationHeight = static_cast<int>(m_cfg.screenHeight);

		ERHIBackend preferred = ERHIBackend::Null;
		if (!Is3DRenderingEnabled())
		{
			preferred = ERHIBackend::Null;
			setRenderEnabled(false);
		}
		else
		{
			preferred = RHIBackendRegistry::GetInstance().ResolvePreferredBackend(verifiedCmd.c_str());
		}
		if (preferred == ERHIBackend::Null)
			recovery = false;
		else if (recovery)
			preferred = ERHIBackend::D3D11;
		// Match System.options.isEducatePlatform after config.txt has supplied the launch channel.
		// Recovery can pin --renderer=d3d11 or opengl. Keep the education
		// fallback list even then. Explicit targets are still tried first.
		const char* channel = GetAppCommandLineByParam("channelId", "");
		const bool educationChannel = strcmp(channel, "431") == 0 || strcmp(channel, "shenzhen_ai5") == 0;

#ifdef PARA_WIN_HAS_D3D12_CTX
		RHIBackendRegistry::GetInstance().RegisterBackend(ERHIBackend::D3D12, "D3D12", CreateRenderContextD3D12, 100, !educationChannel);
#endif
#ifdef PARA_WIN_HAS_VULKAN_CTX
		// Vulkan remains available for explicitly requested compatibility tests.
		RHIBackendRegistry::GetInstance().RegisterBackend(ERHIBackend::Vulkan, "Vulkan", CreateRenderContextVulkan, 95, false);
#endif
#ifdef PARA_RHI_HAS_D3D11
		// Legacy Windows 7 drivers can initialize Vulkan and then crash while drawing the world.
		const int d3d11Priority = IsWindows8OrGreater() ? 90 : 110;
		RHIBackendRegistry::GetInstance().RegisterBackend(ERHIBackend::D3D11, "D3D11", CreateRenderContextD3D11, d3d11Priority);
#endif
#ifdef PARA_WIN_HAS_WEBGPU_CTX
		RHIBackendRegistry::GetInstance().RegisterBackend(ERHIBackend::WebGPU, "WebGPU", CreateRenderContextWebGPU, 60, !educationChannel);
#endif
#ifdef PARA_RHI_HAS_OPENGL
		RHIBackendRegistry::GetInstance().RegisterBackend(ERHIBackend::OpenGL, "OpenGL", CreateRenderContextWGL, 50);
#endif

		HWND hParentWnd = nullptr;
		const char* sParentWnd = GetAppCommandLineByParam("parentwindow", nullptr);
		if (sParentWnd && sParentWnd[0] != '\0')
		{
			uintptr_t rawVal = static_cast<uintptr_t>(std::strtoull(sParentWnd, nullptr, 0));
			if (rawVal != 0 && ::IsWindow(reinterpret_cast<HWND>(rawVal)))
			{
				hParentWnd = reinterpret_cast<HWND>(rawVal);
				m_dwCoreUsage = (m_dwCoreUsage & ~0xfu) | PE_USAGE_WEB_BROWSER;
			}
		}

#ifdef PARA_RHI_HAS_D3D11
		const bool automaticBackend = preferred == ERHIBackend::Auto;
		if (automaticBackend && educationChannel)
		{
			preferred = ERHIBackend::D3D11;
			OUTPUT_LOG("ParaRHI: education channel %s defaults to D3D11 with OpenGL fallback\n", channel);
		}
		else if (automaticBackend && CBootStrapper::GetSingleton()->IsHaqiClient())
		{
			// Haqi's DX9-era content gains nothing from D3D12, and 32-bit D3D12 drivers are the least tested path.
			preferred = ERHIBackend::D3D11;
			OUTPUT_LOG("ParaRHI: Haqi client uses D3D11 by default; pass --renderer=d3d12 to opt in\n");
		}
		if (preferred != ERHIBackend::Null && (m_dwCoreUsage & 0xf) == PE_USAGE_STANDALONE &&
			!m_bIsExternalWindow && pWindow && !GetAppCommandLineByParam("appid", nullptr) &&
			strcmp(GetAppCommandLineByParam("servermode", ""), "true") != 0 &&
			strcmp(GetAppCommandLineByParam("i", ""), "true") != 0)
		{
			m_graphicsRecovery->Open(GameExecutableForRestart());
			std::wstring unfinished;
			const std::wstring startupFallback = automaticBackend ? m_graphicsRecovery->TakeStartupFallback(unfinished) : std::wstring();
			const std::string fallbackName(startupFallback.begin(), startupFallback.end());
			const ERHIBackend fallback = RHIBackendRegistry::ParseBackendName(fallbackName.c_str());
			const bool available = fallback != ERHIBackend::Auto && RHIBackendRegistry::GetInstance().HasBackend(fallback, true);
			const auto action = preferred == ERHIBackend::Auto ?
				m_graphicsRecovery->TakeAutomaticStartup(available ? startupFallback : std::wstring()) :
				WindowsGraphicsRecovery::Startup::Default;
			if (automaticBackend && action == WindowsGraphicsRecovery::Startup::Default)
			{
				if (!unfinished.empty())
					OUTPUT_LOG("ParaRHI: the previous %s launch did not reach the world\n", std::string(unfinished.begin(), unfinished.end()).c_str());
				if (available)
				{
					preferred = fallback;
					OUTPUT_LOG("ParaRHI: using %s on this driver after failed launches\n", fallbackName.c_str());
				}
			}
			if (action != WindowsGraphicsRecovery::Startup::Default)
			{
				recovery = true;
				if (m_restart.mode == WindowsGraphicsRecovery::Restart::Mode::Normal)
					m_restart.mode = WindowsGraphicsRecovery::Restart::Mode::Compatibility;
				preferred = ERHIBackend::D3D11;
				verifiedCmd = "--renderer=d3d11 " + verifiedCmd + " graphicsrecovery=d3d11";
				if (action == WindowsGraphicsRecovery::Startup::Trial)
					OUTPUT_LOG("ParaRHI: unexplained access violation; starting a D3D11 trial\n");
				else if (action == WindowsGraphicsRecovery::Startup::SuccessfulTrial)
					OUTPUT_LOG("ParaRHI: using D3D11 after a successful trial on this driver\n");
				else
					OUTPUT_LOG("ParaRHI: confirmed D3D12 device loss on this driver; using D3D11 compatibility mode\n");
			}
			// Also track launches pinned to D3D11 by a past device loss.
			// A first trial owns its own single-use recovery record.
			if ((automaticBackend || recoveryRestart) && action != WindowsGraphicsRecovery::Startup::Trial)
			{
				m_startupPending = true;
				const std::string requested = RHIBackendRegistry::GetBackendName(preferred);
				m_graphicsRecovery->BeginStartup(std::wstring(requested.begin(), requested.end()).c_str());
			}
			StartWatchdog();
		}
#endif
		RHIBackendRegistry::GetInstance().SetPreferredBackend(preferred);
		m_cfg.preferredBackend = preferred;

		auto pWinDelegate = static_cast<RenderWindowDelegate*>(pWindow);
		m_pRenderWindow = pWindow;
		m_cfg.renderWindow = pWinDelegate;

		if (pWinDelegate && preferred != ERHIBackend::Null && Is3DRenderingEnabled())
		{
			if (m_bIsExternalWindow && m_hExternalWnd && ::IsWindow(m_hExternalWnd))
			{
				pWinDelegate->AttachExternalWindow(m_hExternalWnd);
				if (pWinDelegate->GetWidth() > 0 && pWinDelegate->GetHeight() > 0)
				{
					m_cfg.screenWidth = pWinDelegate->GetWidth();
					m_cfg.screenHeight = pWinDelegate->GetHeight();
				}
			}
			else if (!pWinDelegate->GetHandle() &&
				pWinDelegate->Create(m_hInst, m_cfg.screenWidth, m_cfg.screenHeight, hParentWnd) &&
				!pWinDelegate->IsChildWindow())
			{
				m_cfg.screenWidth = pWinDelegate->GetWidth();
				m_cfg.screenHeight = pWinDelegate->GetHeight();
				m_nCreationWidth = static_cast<int>(m_cfg.screenWidth);
				m_nCreationHeight = static_cast<int>(m_cfg.screenHeight);
			}

			HWND hCreated = pWinDelegate->GetHandle();
			if (hCreated)
			{
				if (!m_cfg.isWindowed && !pWinDelegate->IsChildWindow())
				{
					ApplyFullscreenWindowStyle(hCreated, true);
				}
				else if (!pWinDelegate->IsChildWindow())
				{
					CDynamicAttributeField* pMaxField = ParaEngineSettings::GetSingleton().GetDynamicField("IsWindowMaximized");
					if (pMaxField && static_cast<bool>(*pMaxField))
					{
						::ShowWindow(hCreated, SW_SHOWMAXIMIZED);
					}
				}
			}
		}

		const char* sConsole = GetAppCommandLineByParam("console", nullptr);
		if (sConsole && strcmp(sConsole, "true") == 0)
		{
			RedirectIOToConsole();
		}

		static const CFxCompiler::WindowsEffectCacheIO effectCache{ ReadEffectCache, WriteEffectCache };
		CFxCompiler::SetWindowsEffectCache(&effectCache);
		const bool initialized = CParaEngineAppBase::InitApp(pWindow, verifiedCmd.c_str());
		const bool interactive = preferred != ERHIBackend::Null && pWindow && !m_bIsExternalWindow &&
			(m_dwCoreUsage & 0xf) == PE_USAGE_STANDALONE &&
			strcmp(GetAppCommandLineByParam("servermode", ""), "true") != 0 &&
			strcmp(GetAppCommandLineByParam("i", ""), "true") != 0;
		// A user reading a startup dialog must not appear hung to the watchdog.
		if (interactive && m_watch)
			m_watch->window = GetMainWindow();
		if (interactive && !recovery && (!m_pRenderDevice || m_pRenderDevice->GetBackendType() == ERHIBackend::Null))
		{
			OUTPUT_LOG("ParaRHI: no compatible graphics device available, stopping startup\n");
			FinishStartup(false);
			GraphicsMessage(GetMainWindow(), L"无法启动图形显示。请安装或更新显卡驱动后重试。",
				L"No compatible graphics device could start. Install or update your graphics driver and try again.");
			Exit(EXIT_FAILURE);
			m_recoveryStartupFailed = true;
			return false;
		}
		if (interactive && initialized && m_pRenderDevice && m_pRenderDevice->GetCaps().isSoftwareAdapter &&
			verifiedCmd.find("-d3d11-warp") == std::string::npos && verifiedCmd.find("-d3d12-warp") == std::string::npos)
		{
			const char* adapter = m_pRenderDevice->GetCaps().adapterName;
			if (m_graphicsRecovery->TakeSoftwareWarning(StringHelper::MultiByteToWideChar(adapter ? adapter : "", CP_UTF8)))
			{
				GraphicsMessage(GetMainWindow(), L"当前使用处理器绘制画面，运行可能较慢。建议安装或更新显卡驱动后重新启动。",
					L"Software rendering is active and may run slowly. Install or update your graphics driver and restart.");
			}
		}
		if (m_startupPending && initialized && m_pRenderDevice && !recovery)
		{
			const std::string active = RHIBackendRegistry::GetBackendName(m_pRenderDevice->GetBackendType());
			m_graphicsRecovery->BeginStartup(std::wstring(active.begin(), active.end()).c_str());
		}
		if (recovery && (!initialized || !m_pRenderDevice || m_pRenderDevice->GetBackendType() != ERHIBackend::D3D11 ||
			m_pRenderDevice->GetCaps().isSoftwareAdapter))
		{
			if (m_graphicsRecovery->IsRunningTrial())
			{
				m_graphicsRecovery->ArchiveLog("D3D11 trial failed to initialize; next launch uses the default renderer");
				GraphicsMessage(GetMainWindow(), L"Direct3D 11 试用启动失败。下次打开游戏时将使用默认渲染设置。",
					L"The Direct3D 11 trial could not start. The next launch will use the default renderer.");
			}
			else
				GraphicsMessage(GetMainWindow(), L"Direct3D 11 兼容模式启动失败。请更新显卡驱动后重新启动客户端。",
					L"Direct3D 11 compatibility mode could not start. Update your graphics driver and restart the client.");
			Exit(EXIT_FAILURE);
			m_recoveryStartupFailed = true;
			return false;
		}
		return initialized;
	}

	bool CWindowsApplication::InitCommandLineParams()
	{
		const bool initialized = CParaEngineAppBase::InitCommandLineParams();
		if (m_graphicsRecovery->IsRunningTrial())
			m_graphicsRecovery->WatchForCrash(StringHelper::MultiByteToWideChar(
				CLogger::GetSingleton().GetLogFile().c_str(), CP_UTF8), L"D3D11", true);
		else if (m_graphicsRecovery->IsOpen())
		{
			const std::string requested = RHIBackendRegistry::GetBackendName(m_cfg.preferredBackend);
			m_graphicsRecovery->WatchForCrash(StringHelper::MultiByteToWideChar(
				CLogger::GetSingleton().GetLogFile().c_str(), CP_UTF8), std::wstring(requested.begin(), requested.end()).c_str());
		}
		return initialized;
	}

	HRESULT CWindowsApplication::InitDeviceObjects()
	{
		m_deviceLossHandled = false;
		FinishScreenReset();
		if (!m_graphicsRecovery->IsRunningTrial() && m_pRenderDevice)
		{
			const std::string active = RHIBackendRegistry::GetBackendName(m_pRenderDevice->GetBackendType());
			m_graphicsRecovery->WatchForCrash(StringHelper::MultiByteToWideChar(
				CLogger::GetSingleton().GetLogFile().c_str(), CP_UTF8), std::wstring(active.begin(), active.end()).c_str());
		}
		return CParaEngineAppBase::InitDeviceObjects();
	}

	bool CWindowsApplication::CheckGraphicsDeviceLost(bool probe)
	{
		if (!m_pRenderDevice) return false;
		if (m_deviceLossHandled)
		{
			// A host may re-enable rendering before replacing the dead device.
			setRenderEnabled(false);
			return false;
		}
		const auto backend = m_pRenderDevice->GetBackendType();
#ifdef PARA_WIN_HAS_VULKAN_CTX
		if (backend == ERHIBackend::Vulkan)
			return !m_pRenderDevice->CheckDeviceError() && HandleGraphicsDeviceLost();
#endif
		if (backend != ERHIBackend::D3D11 && backend != ERHIBackend::D3D12)
			return false;
		if (probe) m_pRenderDevice->CheckDeviceError();
#ifdef PARA_WIN_HAS_D3D12_CTX
		if (RenderContextD3D12::IsDeviceLost(m_pRenderDevice)) return HandleGraphicsDeviceLost();
#endif
#ifdef PARA_RHI_HAS_D3D11
		if (RenderContextD3D11::IsDeviceLost(m_pRenderDevice)) return HandleGraphicsDeviceLost();
#endif
		return false;
	}

	void CWindowsApplication::StagePendingWorldEdits(int eventType)
	{
		// There may be no next frame. Only this event must run before teardown.
		struct RecoveryEvent final : SystemEvent
		{
			explicit RecoveryEvent(int type) : SystemEvent(type, "") {}
			bool IsAsyncMode() const override { return false; }
		};
		try
		{
			auto* app = CGlobals::GetApp();
			auto* world = BlockWorldClient::GetInstance();
			auto* events = CGlobals::GetEventsCenter();
			if (app && world && events && app->GetAppState() != PEAppState_Exiting && !app->HasClosingRequest() &&
				!CGlobals::GetAISim()->IsCleanedUp() && CGlobals::GetNPLRuntime()->GetMainRuntimeState())
			{
				// Outside FrameMove, acquire the same world lock for the synchronous NPL handler.
				Scoped_WriteLock<BlockReadWriteLock> lock(world->GetReadWriteLock(), __func__);
				RecoveryEvent event(eventType);
				events->FireEvent(event);
			}
		}
		catch (...)
		{
			OUTPUT_LOG("Local recovery event failed; continuing shutdown\n");
		}
	}

	bool CWindowsApplication::HandleGraphicsDeviceLost()
	{
		m_deviceLossHandled = true;
		setRenderEnabled(false);
		const bool standalone = (m_dwCoreUsage & 0xf) == PE_USAGE_STANDALONE && !m_bIsExternalWindow &&
			!GameExecutableForRestart().empty();
		if (!standalone)
		{
			// An external host owns its window and process lifetime.
			return false;
		}
		StagePendingWorldEdits(SystemEvent::SYS_GRAPHICS_LOST);
#ifdef PARA_RHI_HAS_D3D11
		const bool lostD3D11 = m_pRenderDevice->GetBackendType() == ERHIBackend::D3D11;
		bool useOpenGL = false;
		if (lostD3D11)
		{
			const bool repeated = m_graphicsRecovery->RecordGraphicsFault(L"D3D11", "Confirmed D3D11 device loss");
			useOpenGL = repeated && RHIBackendRegistry::GetInstance().HasBackend(ERHIBackend::OpenGL, true);
		}
		else if (m_pRenderDevice->GetBackendType() == ERHIBackend::Vulkan)
			m_graphicsRecovery->ArchiveLog("Vulkan device or submission failure");
		else
			m_graphicsRecovery->RememberDeviceLoss();
		m_restartGame = !m_launchDirectory.empty() && m_restart.Schedule(lostD3D11, useOpenGL);
		if (m_restartGame)
			OUTPUT_LOG("ParaRHI: device lost; restarting with %s (D3D11 retries=%u)\n",
				useOpenGL ? "OpenGL" : "D3D11", m_restart.retries);
		else
#endif
		{
			OUTPUT_LOG("ParaRHI: device lost; no further automatic restart\n");
			GraphicsMessage(GetMainWindow(), L"显卡连接中断，客户端即将关闭。请重新打开并检查存档，未保存的修改可能已丢失。",
				L"The graphics device was lost. Reopen the client and check your save. Unsaved changes may have been lost.");
		}
		Exit(EXIT_FAILURE);
		return true;
	}

	void CWindowsApplication::StartWatchdog()
	{
		m_watch = std::make_shared<Watch>();
		m_watch->lastFrameTick = ::GetTickCount64();
		m_watch->startup = m_startupPending;
		std::shared_ptr<Watch> watch = m_watch;
		std::shared_ptr<WindowsGraphicsRecovery> recovery = m_graphicsRecovery;
		std::thread([watch, recovery]() {
			// The dump is written early. The prompt waits long enough for a synchronous world load on a slow disk.
			const unsigned long long reportMs = 20000, promptMs = 60000;
			bool reported = false, asked = false;
			while (!watch->done)
			{
				::Sleep(1000);
				const unsigned long long stall = ::GetTickCount64() - watch->lastFrameTick;
				if (stall < reportMs)
				{
					reported = asked = false;
					continue;
				}
				// A modal dialog or menu still pumps window messages, so the player can use it.
				HWND window = watch->window;
				DWORD_PTR result;
				if (window && ::IsWindow(window) &&
					::SendMessageTimeoutW(window, WM_NULL, 0, 0, SMTO_ABORTIFHUNG | SMTO_BLOCK, 5000, &result))
					continue;
				if (watch->done)
					break;
				// Do not touch the logger: the main thread may hold it.
				const bool startup = watch->startup;
				if (!reported)
				{
					reported = true;
					recovery->ReportHang(static_cast<unsigned>(stall / 1000), startup, false);
				}
				if (asked || stall < promptMs || watch->done)
					continue;
				asked = true;
				if (::GetEnvironmentVariableW(L"PARAENGINE_NO_CRASH_DIALOG", nullptr, 0))
					continue;
				const bool zh = PRIMARYLANGID(::GetUserDefaultUILanguage()) == LANG_CHINESE;
				const wchar_t* text = startup ?
					(zh ? L"游戏长时间没有响应。\n\n选择“是”关闭游戏，下次启动将自动切换到兼容图形模式。\n选择“否”继续等待。" :
						L"The game has not responded for a long time.\n\nChoose Yes to close it. The next launch switches to a compatible graphics mode.\nChoose No to keep waiting.") :
					(zh ? L"游戏长时间没有响应。\n\n选择“是”关闭游戏。\n选择“否”继续等待。" :
						L"The game has not responded for a long time.\n\nChoose Yes to close it.\nChoose No to keep waiting.");
				const int answer = ::MessageBoxW(nullptr, text, zh ? L"游戏没有响应" : L"Not responding",
					MB_YESNO | MB_ICONWARNING | MB_SETFOREGROUND | MB_TOPMOST);
				const unsigned long long stalled = ::GetTickCount64() - watch->lastFrameTick;
				if (answer == IDYES && !watch->done && stalled >= reportMs)
				{
					recovery->ReportHang(static_cast<unsigned>(stalled / 1000), watch->startup, true);
					::TerminateProcess(::GetCurrentProcess(), EXIT_FAILURE);
				}
			}
		}).detach();
	}

	void CWindowsApplication::FinishStartup(bool reachedWorld)
	{
		if (!m_startupPending)
			return;
		m_startupPending = false;
		const std::string active = m_pRenderDevice ? RHIBackendRegistry::GetBackendName(m_pRenderDevice->GetBackendType()) : "";
		const std::wstring backend(active.begin(), active.end());
		m_graphicsRecovery->FinishStartup(reachedWorld, backend.empty() ? nullptr : backend.c_str());
		if (m_watch)
			m_watch->startup = false;
	}

	void CWindowsApplication::Exit(int nReturnCode /*= 0*/)
	{
		if (m_watch)
			m_watch->done = true;
		m_graphicsRecovery->StopWatching();
		CParaEngineAppBase::Exit(nReturnCode);
		auto pWinDelegate = static_cast<RenderWindowDelegate*>(m_pRenderWindow);
		if (pWinDelegate && pWinDelegate->GetHandle())
		{
			pWinDelegate->ForceQuit();
		}
		MainLoopStop();
		m_frameTimer.Stop();
	}

	int CWindowsApplication::Run(HINSTANCE hInstance)
	{
		(void)hInstance;
		if (m_recoveryStartupFailed)
			return EXIT_FAILURE;
		COSInfo::DumpSystemInfo();
		using WindowsFramePacing::Mode;
		char option[16] = {};
		const DWORD length = ::GetEnvironmentVariableA("PE_WINDOWS_FRAME_TIMER", option, sizeof(option));
		const Mode mode = length < sizeof(option) && strcmp(option, "feedback") == 0 ? Mode::Feedback :
			length < sizeof(option) && strcmp(option, "normal") == 0 ? Mode::Normal : Mode::HighResolution;
		// Simulate the missing high-resolution timer on pre-1803 Windows.
		const bool legacy = length < sizeof(option) && strcmp(option, "legacy") == 0;
		bool available = !legacy && m_frameTimer.Open(mode);
		const bool raised = !available && mode == Mode::HighResolution && ::timeBeginPeriod(1) == TIMERR_NOERROR;
		if (raised)
			available = m_frameTimer.Open(Mode::Normal);
		OUTPUT_LOG("Windows frame timer: %s, arch=%u\n",
			available ? (raised ? "normal, 1 ms" : mode == Mode::Normal ? "normal" : "high-resolution") :
			(mode == Mode::Feedback ? "feedback" : "feedback (timer unavailable)"), unsigned(sizeof(void*) * 8));
		NextLoop(1, &CWindowsApplication::handle_mainloop_timer, this);
		MainLoopRun();
		if (raised)
			::timeEndPeriod(1);
#ifdef _WIN64
		UpdateFrameThreadPriority(false);
#else
		m_warpPriority.Reset();
#endif
		m_graphicsRecovery->StopWatching();
		// Closing normally before the world loads, such as at the login screen, is not a failed launch.
		if (GetReturnCode() == EXIT_SUCCESS)
			FinishStartup(false);
		if (m_watch)
			m_watch->done = true;
		FinalCleanup();
		if (m_graphicsRecovery->IsRunningTrial() && GetReturnCode() == EXIT_SUCCESS)
		{
			if (!m_graphicsRecovery->FinishCleanTrial(m_trialRenderedWorld))
				OUTPUT_LOG("ParaRHI: could not save D3D11 trial outcome\n");
			else if (m_trialRenderedWorld)
				OUTPUT_LOG("ParaRHI: D3D11 trial rendered the world and exited cleanly; remembering D3D11\n");
			else
				OUTPUT_LOG("ParaRHI: D3D11 trial closed before rendering a world; will try again\n");
		}
		// Exit() destroyed our window before cleanup. The retail host checks for that window
		// before loading the DLL. The new DLL then waits for the last process teardown.
		if (m_restartGame && !RestartGame(m_launchDirectory, m_restart))
		{
			GraphicsMessage(nullptr, L"无法自动重启。请重新打开客户端并检查存档，未保存的修改可能已丢失。",
				L"Automatic restart failed. Reopen the client and check your save. Unsaved changes may have been lost.");
		}

		return GetReturnCode();
	}

#ifdef _WIN64
	void CWindowsApplication::UpdateFrameThreadPriority(bool foreground)
	{
		if (foreground == m_frameThreadPriorityRaised)
			return;

		// Under CPU saturation the frame timer can expire well before this thread runs again.
		constexpr int foregroundPriority = THREAD_PRIORITY_HIGHEST;
		// Only change the default priority, and restore a priority we still own.
		HANDLE thread = ::GetCurrentThread();
		const int priority = ::GetThreadPriority(thread);
		if (foreground)
		{
			if (priority == THREAD_PRIORITY_NORMAL)
				m_frameThreadPriorityRaised = ::SetThreadPriority(thread, foregroundPriority) != FALSE;
		}
		else
		{
			if (priority == foregroundPriority)
				::SetThreadPriority(thread, THREAD_PRIORITY_NORMAL);
			m_frameThreadPriorityRaised = false;
		}
	}
#endif

	bool CWindowsApplication::ScheduleFrameAt(std::chrono::steady_clock::time_point deadline)
	{
		// This context drives the frame loop. Wait on its owner thread so a due frame
		// does not need a thread-pool callback to post a second wakeup through IOCP.
		using WindowsFramePacing::Wake;
		FrameStageTrace::Mark("afterPresent");
		const bool interactive = IsAppActive() && !m_bIsExternalWindow && m_pGUIRoot.get() &&
			m_pGUIRoot->IsActive() && m_nFrameRateControl == 0 && getRenderEnabled() && Is3DRenderingEnabled();
		const bool pending = interactive && (m_pGUIRoot->m_scripts.GetScript(EM_MOUSE_UP) ||
			m_pGUIRoot->m_scripts.GetScript(EM_MOUSE_CLICK));
		const auto target = interactive ? m_clickPacing.Adjust(deadline, WindowsFramePacing::Clock::now(), pending) : deadline;
		const auto result = m_frameTimer.WaitUntil(target);
		if (interactive && result.wake == Wake::Timer)
			m_clickPacing.Record(deadline, WindowsFramePacing::Clock::now());
		else
			m_clickPacing = {};
		if (result.wake == Wake::Stop)
			return true;
		if (result.wake != Wake::Timer)
		{
			if (result.wake != Wake::Disabled)
				OUTPUT_LOG("Windows frame timer %s failed (error=%lu), reverting to feedback\n",
					result.wake == Wake::ArmFailed ? "arm" : "wait", result.error);
			return false;
		}
		FrameStageTrace::Mark("timer", result.requestedMs);
		boost::asio::post(GetMainLoopContext(), [this]() { handle_mainloop_timer({}); });
		return true;
	}

	void CWindowsApplication::handle_mainloop_timer(const boost::system::error_code& err)
	{
		if (err)
			return;
		const auto frameStart = std::chrono::steady_clock::now();
		FrameStageTrace::Mark("dispatch");

		auto pWindow = static_cast<RenderWindowDelegate*>(m_pRenderWindow);
		const bool bHasNativeWindow = (pWindow != nullptr && pWindow->GetHandle() != nullptr);
#ifdef _WIN64
		UpdateFrameThreadPriority(bHasNativeWindow && !m_bIsExternalWindow && IsAppActive() &&
			getRenderEnabled() && !m_profileUnlimitedFPS && GetRefreshTimer() > 0.f && GetRefreshTimer() <= 0.1f);
#else
		static const bool enableWarpPriority = [] {
			char value[2] = {};
			return ::GetEnvironmentVariableA("PE_D3D11_WARP_PRIORITY", value, sizeof(value)) != 1 || value[0] != '0';
		}();
		const bool interactiveWarp = enableWarpPriority && bHasNativeWindow && !m_bIsExternalWindow &&
			m_pRenderDevice && m_pRenderDevice->GetBackendType() == ERHIBackend::D3D11 &&
			m_pRenderDevice->GetCaps().isSoftwareAdapter && getRenderEnabled() && Is3DRenderingEnabled() &&
			!m_profileUnlimitedFPS && GetRefreshTimer() > 0.f && GetRefreshTimer() <= 0.034f && AppHasFocus();
		const bool wasRaised = m_warpPriority.Raised();
		m_warpPriority.Update(interactiveWarp, frameStart);
		if (wasRaised != m_warpPriority.Raised())
			OUTPUT_LOG("ParaRHI Win32 WARP frame priority: raised=%d\n", int(m_warpPriority.Raised()));
#endif
		if (m_watch)
		{
			m_watch->lastFrameTick = ::GetTickCount64();
			if (bHasNativeWindow && !m_watch->window.load())
				m_watch->window = pWindow->GetHandle();
		}

		if (GetAppState() == PEAppState_Exiting || HasClosingRequest() || (bHasNativeWindow && pWindow->ShouldClose()))
		{
			MainLoopStop();
			return;
		}

		if (bHasNativeWindow)
		{
			pWindow->PollEvents();
		}
		FrameStageTrace::Mark("events");

		if (GetAppState() == PEAppState_Exiting || HasClosingRequest() || (bHasNativeWindow && pWindow->ShouldClose()))
		{
			MainLoopStop();
			return;
		}

		// Check even when rendering is paused and Present cannot report a loss.
		if (CheckGraphicsDeviceLost(true)) return;
		if (!m_deviceLossHandled && m_screenReset.RetryDue(frameStart))
			m_bUpdateScreenDevice = true;
		if (!m_deviceLossHandled && bHasNativeWindow && Is3DRenderingEnabled() && m_bUpdateScreenDevice && !UpdateScreenDevice())
		{
			if (CheckGraphicsDeviceLost(true)) return;
			if (!m_deviceLossHandled)
			{
				using Action = WindowsGraphicsRecovery::ScreenReset::Action;
				if (!m_renderBeforeReset) m_renderBeforeReset = getRenderEnabled();
				const bool suspended = m_screenReset.Suspended();
				switch (m_screenReset.Failed(m_cfg.isWindowed, std::chrono::steady_clock::now()))
				{
				case Action::Retry:
					m_bUpdateScreenDevice = true;
					break;
				case Action::RestoreWindow:
					OUTPUT_LOG("ParaRHI: fullscreen reset failed repeatedly, restoring windowed mode\n");
					SetWindowedMode(true);
					break;
				case Action::Suspend:
					if (!suspended)
						OUTPUT_LOG("ParaRHI: reset failed, suspending rendering and retrying once per second\n");
					break;
				}
			}
		}
		// DoWork still runs NPL, input and simulation. Only a successful
		// reset can restore rendering, never a tick between attempts.
		if (m_renderBeforeReset) setRenderEnabled(false);

		FrameStageTrace::Mark("screen");
		const HRESULT frame = DoWork();
		// NPL can call Exit during DoWork, destroying the window. Probing
		// the lost Vulkan surface then triggers a restart on normal exit.
		if (GetAppState() == PEAppState_Exiting) return;
		if (CheckGraphicsDeviceLost(false)) return;
		// A scene can advance its frame number before Present reports removal.
		if (frame == S_OK && getRenderEnabled() && m_pRootScene && m_pRootScene->GetFrameNumber() > 0)
		{
			if (m_graphicsRecovery->IsRunningTrial()) m_trialRenderedWorld = true;
			if (m_startupPending) FinishStartup(true);
		}

		if (GetAppState() == PEAppState_Exiting || HasClosingRequest() || (bHasNativeWindow && pWindow->ShouldClose()))
		{
			MainLoopStop();
			return;
		}

		if (m_renderBeforeReset)
		{
			NextLoop(50, &CWindowsApplication::handle_mainloop_timer, this);
			return;
		}

		// Notifications arriving while rendering would otherwise sit in the
		// main FIFO through the whole frame wait. Do not repeat a simulation
		// tick, advance other messages or block on a world edit here.
		static const bool lateWatchers = [] {
			const char* flag = std::getenv("PE_WATCHER_LATE_DISPATCH");
			return !(flag && flag[0] == '0' && flag[1] == 0);
		}();
		if (lateWatchers && frame == S_OK && !m_bIsExternalWindow && getRenderEnabled() &&
			!m_deviceLossHandled && m_nFrameRateControl == 0 && CGlobals::GetNPLRuntime()->TakeFileWatcherHint())
		{
			Scoped_WriteLock<BlockReadWriteLock> world(BlockWorldClient::GetInstance()->GetReadWriteLock(),
				std::try_to_lock, __func__);
			if (world.locked())
			{
				auto* simulation = CGlobals::GetFrameRateController(FRC_SIM);
				const auto until = std::chrono::steady_clock::now() + std::chrono::microseconds(250);
				for (int i = 0; i < 16; ++i)
				{
					if (GetAppState() == PEAppState_Stopped || simulation->IsPaused() ||
						simulation->GetElapsedTime() <= 0 || !CGlobals::GetNPLRuntime()->TryProcessFileWatcherEvent())
						break;
					if (GetAppState() == PEAppState_Exiting || HasClosingRequest() ||
						(bHasNativeWindow && pWindow->ShouldClose()))
					{
						MainLoopStop();
						return;
					}
					if (std::chrono::steady_clock::now() >= until)
						break;
				}
			}
		}

		using WindowsFramePacing::Path;
		const float interval = GetRefreshTimer();
		const auto plan = WindowsFramePacing::Choose(interval, IsAppActive(),
			m_bAutoLowerFrameRateWhenNotFocused, m_profileUnlimitedFPS);
		int nextWaitMs = plan.delayMs;
		if (plan.path == Path::Deadline || plan.path == Path::Feedback)
		{
			// Pace frame starts. Rendering and Present consume part of the configured interval.
			if (plan.path == Path::Deadline && ScheduleFrameAt(WindowsFramePacing::Deadline(frameStart, interval)))
				return;
			double fNextInterval = 0.01;
			CalculateRenderTime(&fNextInterval);
			nextWaitMs = std::clamp(static_cast<int>(fNextInterval * 1000.0), 1, 100);
		}
		m_clickPacing = {};
		FrameStageTrace::AwaitDispatch(nextWaitMs, plan.path == Path::Background ? "background" :
			plan.path == Path::Unlimited ? "unlimited" : plan.path == Path::Yield ? "yield" : "feedback");
		NextLoop(nextWaitMs, &CWindowsApplication::handle_mainloop_timer, this);
	}

	void CWindowsApplication::WriteConfigFile(const char* FileName)
	{
		std::string sFileName;
		if (FileName == nullptr || FileName[0] == '\0')
			sFileName = "config/config.txt";
		else
			sFileName = FileName;

		{
			const auto output = CFileUtils::GetWritableFullPathForFilename(sFileName);
			const std::wstring path = StringHelper::MultiByteToWideChar(output.c_str(), CP_UTF8);
			DWORD dwAttrs = ::GetFileAttributesW(path.c_str());
			if (dwAttrs != INVALID_FILE_ATTRIBUTES && (dwAttrs & FILE_ATTRIBUTE_READONLY))
				::SetFileAttributesW(path.c_str(), dwAttrs & (~FILE_ATTRIBUTE_READONLY));
		}

		CParaFile file;
		if (!file.CreateNewFile(sFileName.c_str()))
		{
			OUTPUT_LOG("failed creating file %s\r\n", sFileName.c_str());
			return;
		}
		file.WriteFormated("-- ParaEngine startup settings.\n");
		file.WriteFormated("-- Auto generated by ParaEngine %s\n", ParaEngineInfo::CParaEngineInfo::GetVersion().c_str());

		file.WriteFormated("-- MultiSampleType: hardware fullscreen MultiSample AntiAliasing(AA): 0 to disable;2 to enable;4 is better\n");
		file.WriteFormated("-- MultiSampleQuality: 0 default quality, 1 for higher quality. the higher value, the more quality\n");
		file.WriteFormated("-- ScriptEditor: default is editor/notepad.exe, UltraEdit is another good choice if one has it.\n");
		file.WriteFormated("-- GameEffectSet: initial game effect set, 0 is recommended. possible value is [1024, 0,1,2,-1,-2]. 1024 means FF, otherwise the larger the better.\n");
		file.WriteFormated("-- language: possible values are enUS or zhCN\n");

		ParaEngineSettings& settings = ParaEngineSettings::GetSingleton();
		CVariable value;

		value = !m_cfg.isWindowed;
		settings.SetDynamicField("StartFullscreen", value);

		value = IsWindowMaximized();
		settings.SetDynamicField("IsWindowMaximized", value);

		value = m_nMultiSampleType;
		settings.SetDynamicField("MultiSampleType", value);

		value = settings.GetScriptEditor();
		settings.SetDynamicField("ScriptEditor", value);

		value = settings.GetGameEffectSet();
		settings.SetDynamicField("GameEffectSet", value);

		value = settings.GetMouseInverse();
		settings.SetDynamicField("InverseMouse", value);

		value = settings.GetLocale();
		settings.SetDynamicField("language", value);

		value = settings.GetTextureLOD();
		settings.SetDynamicField("TextureLOD", value);

		string field_text;
		settings.SaveDynamicFieldsToString(field_text);
		file.WriteString(field_text);

		OUTPUT_LOG("ParaEngine config file is saved to %s\r\n", sFileName.c_str());
	}

	void CWindowsApplication::GetScreenResolution(Vector2* pOut)
	{
		if (pOut)
		{
			GetResolution(&(pOut->x), &(pOut->y));
		}
	}

	void CWindowsApplication::SetScreenResolution(const Vector2& vSize)
	{
		SetResolution(vSize.x, vSize.y);
		UpdateScreenMode();
	}

	void CWindowsApplication::GetResolution(float* pX, float* pY)
	{
		if (pX)
			*pX = static_cast<float>(m_cfg.screenWidth);
		if (pY)
			*pY = static_cast<float>(m_cfg.screenHeight);
	}

	void CWindowsApplication::SetResolution(float x, float y)
	{
		uint32_t _x = static_cast<uint32_t>(std::max(1.0f, x));
		uint32_t _y = static_cast<uint32_t>(std::max(1.0f, y));

		if (m_cfg.screenWidth != _x || m_cfg.screenHeight != _y)
		{
			m_bSizeChanged = true;
			m_cfg.screenWidth = _x;
			m_cfg.screenHeight = _y;
			if (m_cfg.isWindowed)
			{
				m_nCreationWidth = static_cast<int>(_x);
				m_nCreationHeight = static_cast<int>(_y);
			}

			ParaEngineSettings& settings = ParaEngineSettings::GetSingleton();
			CVariable value;
			value = static_cast<int>(_x);
			settings.SetDynamicField("ScreenWidth", value);
			value = static_cast<int>(_y);
			settings.SetDynamicField("ScreenHeight", value);
		}
	}

	void CWindowsApplication::LoadAndApplySettings()
	{
		ParaEngineSettings& settings = ParaEngineSettings::GetSingleton();

		CDynamicAttributeField* pField = nullptr;
		if ((pField = settings.GetDynamicField("StartFullscreen")))
			m_cfg.isWindowed = !static_cast<bool>(*pField);
		else
			m_cfg.isWindowed = true;

		if ((pField = settings.GetDynamicField("ScreenWidth")))
			m_cfg.screenWidth = static_cast<int>(*pField);
		else
			m_cfg.screenWidth = 1280;

		if ((pField = settings.GetDynamicField("ScreenHeight")))
			m_cfg.screenHeight = static_cast<int>(*pField);
		else
			m_cfg.screenHeight = 720;

		if ((pField = settings.GetDynamicField("MultiSampleType")))
			SetMultiSampleType(static_cast<int>(*pField));

		if ((pField = settings.GetDynamicField("ScriptEditor")))
			settings.SetScriptEditor((const std::string&)(*pField));

		if ((pField = settings.GetDynamicField("InverseMouse")))
			settings.SetMouseInverse(static_cast<bool>(*pField));

		if ((pField = settings.GetDynamicField("language")))
			settings.SetLocale((const char*)(*pField));

		if ((pField = settings.GetDynamicField("TextureLOD")))
			settings.SetTextureLOD(static_cast<int>(*pField));

		const char* sIsFullScreen = GetAppCommandLineByParam("fullscreen", nullptr);
		if (sIsFullScreen)
			m_cfg.isWindowed = (strcmp("true", sIsFullScreen) != 0);

		const char* sWidth = GetAppCommandLineByParam("width", nullptr);
		if (sWidth && std::atoi(sWidth) > 0)
			m_cfg.screenWidth = static_cast<uint32_t>(std::atoi(sWidth));

		const char* sHeight = GetAppCommandLineByParam("height", nullptr);
		if (sHeight && std::atoi(sHeight) > 0)
			m_cfg.screenHeight = static_cast<uint32_t>(std::atoi(sHeight));
	}

	bool CWindowsApplication::UpdateScreenMode()
	{
		m_bUpdateScreenDevice = true;
		return true;
	}

	void CWindowsApplication::SetFullScreenMode(bool bFullscreen)
	{
		SetWindowedMode(!bFullscreen);
	}

	bool CWindowsApplication::IsFullScreenMode()
	{
		return !m_cfg.isWindowed;
	}

	bool CWindowsApplication::SetWindowedMode(bool bWindowed)
	{
		if (IsWindowedMode() == bWindowed)
			return true;

		m_cfg.isWindowed = bWindowed;
		m_screenReset = {};
		m_bModeChanged = true;
		return UpdateScreenMode();
	}

	bool CWindowsApplication::IsWindowedMode()
	{
		return m_cfg.isWindowed;
	}

	void CWindowsApplication::SetWindowMaximized(bool isMaximized)
	{
		HWND hWnd = CGlobals::GetAppHWND();
		if (hWnd && ::IsWindow(hWnd))
		{
			::ShowWindow(hWnd, isMaximized ? SW_SHOWMAXIMIZED : SW_SHOWNORMAL);
		}
	}

	bool CWindowsApplication::IsWindowMaximized()
	{
		HWND hWnd = CGlobals::GetAppHWND();
		return (hWnd && ::IsWindow(hWnd)) ? (::IsZoomed(hWnd) != FALSE) : false;
	}

	void CWindowsApplication::GetVisibleSize(Vector2* pOut)
	{
		if (!pOut)
			return;
		HWND hWnd = CGlobals::GetAppHWND();
		if (hWnd && ::IsWindow(hWnd))
		{
			RECT rc = {};
			if (::GetClientRect(hWnd, &rc))
			{
				int w = rc.right - rc.left;
				int h = rc.bottom - rc.top;
				if (w > 0 && h > 0)
				{
					if (IsRotateScreen())
					{
						std::swap(w, h);
					}
					*pOut = Vector2(static_cast<float>(w), static_cast<float>(h));
					return;
				}
			}
		}
		*pOut = Vector2(static_cast<float>(m_cfg.screenWidth), static_cast<float>(m_cfg.screenHeight));
	}

	void CWindowsApplication::BringWindowToTop()
	{
		if (!IsFullScreenMode())
		{
			HWND hWnd = CGlobals::GetAppHWND();
			if (!hWnd || !::IsWindow(hWnd))
				return;

			if ((GetCoreUsage() & PE_USAGE_WEB_BROWSER) != 0)
			{
				HWND hTop = ::GetAncestor(hWnd, GA_ROOT);
				BringHwndToForegroundForce(hTop ? hTop : hWnd);
			}
			else
			{
				BringHwndToForegroundForce(hWnd);
			}
		}
	}

	void CWindowsApplication::SetWindowText(const char* pChar)
	{
		if (!pChar)
			return;
		std::wstring s = StringHelper::MultiByteToWideChar(pChar, CP_UTF8);
		HWND hWnd = CGlobals::GetAppHWND();
		if (hWnd && ::IsWindow(hWnd))
			::SetWindowTextW(hWnd, s.c_str());
	}

	const char* CWindowsApplication::GetWindowText()
	{
		thread_local static std::string s_title;
		s_title.clear();
		HWND hWnd = CGlobals::GetAppHWND();
		if (hWnd && ::IsWindow(hWnd))
		{
			WCHAR wTitle[512] = { 0 };
			::GetWindowTextW(hWnd, wTitle, 511);
			s_title = StringHelper::WideCharToMultiByte(wTitle, CP_UTF8);
		}
		return s_title.c_str();
	}

	void CWindowsApplication::ApplyFullscreenWindowStyle(HWND hWnd, bool bFullscreen)
	{
		if (!hWnd || !::IsWindow(hWnd))
			return;

		auto pWinDelegate = static_cast<RenderWindowDelegate*>(m_pRenderWindow);
		if (pWinDelegate && pWinDelegate->IsChildWindow())
			return;

		const bool prevIgnore = m_bIgnoreSizeChange;
		m_bIgnoreSizeChange = true;

		if (bFullscreen && !m_bInBorderlessFullscreen)
		{
			m_savedWindowStyle = ::GetWindowLongPtrW(hWnd, GWL_STYLE);
			m_wpPrev.length = sizeof(m_wpPrev);
			::GetWindowPlacement(hWnd, &m_wpPrev);

			MONITORINFO mi = {};
			mi.cbSize = sizeof(mi);
			HMONITOR hMonitor = ::MonitorFromWindow(hWnd, MONITOR_DEFAULTTONEAREST);
			if (::GetMonitorInfoW(hMonitor, &mi))
			{
				const int monW = mi.rcMonitor.right - mi.rcMonitor.left;
				const int monH = mi.rcMonitor.bottom - mi.rcMonitor.top;
				::SetWindowLongPtrW(hWnd, GWL_STYLE, (m_savedWindowStyle & ~(WS_OVERLAPPEDWINDOW)) | WS_POPUP | WS_VISIBLE);
				::SetWindowPos(
					hWnd,
					HWND_TOP,
					mi.rcMonitor.left,
					mi.rcMonitor.top,
					monW,
					monH,
					SWP_NOOWNERZORDER | SWP_FRAMECHANGED);
				m_cfg.screenWidth = static_cast<uint32_t>(std::max(1, monW));
				m_cfg.screenHeight = static_cast<uint32_t>(std::max(1, monH));
				if (pWinDelegate)
				{
					pWinDelegate->SetWindowedFlag(false);
					pWinDelegate->SetWindowSize(monW, monH);
				}
				m_bInBorderlessFullscreen = true;
			}
		}
		else if (!bFullscreen && m_bInBorderlessFullscreen)
		{
			LONG_PTR restoreStyle = (m_savedWindowStyle != 0) ? m_savedWindowStyle : (WS_OVERLAPPEDWINDOW | WS_VISIBLE);
			::SetWindowLongPtrW(hWnd, GWL_STYLE, restoreStyle);
			if (m_wpPrev.length == sizeof(m_wpPrev) && m_wpPrev.rcNormalPosition.right > m_wpPrev.rcNormalPosition.left)
			{
				::SetWindowPlacement(hWnd, &m_wpPrev);
			}
			::SetWindowPos(
				hWnd,
				nullptr,
				0,
				0,
				0,
				0,
				SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOOWNERZORDER | SWP_FRAMECHANGED);
			if (pWinDelegate)
			{
				pWinDelegate->SetWindowedFlag(true);
				int targetW = (m_nCreationWidth > 0) ? m_nCreationWidth : 1020;
				int targetH = (m_nCreationHeight > 0) ? m_nCreationHeight : 680;
				m_cfg.screenWidth = static_cast<uint32_t>(targetW);
				m_cfg.screenHeight = static_cast<uint32_t>(targetH);
				pWinDelegate->SetSize(targetW, targetH);
			}
			m_bInBorderlessFullscreen = false;
		}

		m_bIgnoreSizeChange = prevIgnore;
	}

	bool CWindowsApplication::UpdateViewPort()
	{
		if (m_pRenderDevice)
		{
			auto rc = m_pRenderDevice->GetViewport();
			if (rc.Width != m_cfg.screenWidth || rc.Height != m_cfg.screenHeight)
			{
				rc.Width = m_cfg.screenWidth;
				rc.Height = m_cfg.screenHeight;
				return m_pRenderDevice->SetViewport(rc);
			}
			return true;
		}
		return false;
	}

	void CWindowsApplication::FinishScreenReset()
	{
		m_deviceResetPending = false;
		m_screenReset = {};
		if (m_renderBeforeReset)
		{
			setRenderEnabled(*m_renderBeforeReset);
			m_renderBeforeReset.reset();
		}
	}

	bool CWindowsApplication::UpdateScreenDevice()
	{
		if (m_bUpdateScreenDevice && m_pRenderWindow)
		{
			if (!m_deviceResetPending)
				OUTPUT_LOG("update screen device to (%u, %u) windowed: %s\n", m_cfg.screenWidth, m_cfg.screenHeight, m_cfg.isWindowed ? "true" : "false");
			m_bUpdateScreenDevice = false;

			auto pWinDelegate = static_cast<RenderWindowDelegate*>(m_pRenderWindow);
			HWND hWnd = pWinDelegate->GetHandle();
			bool bReset = m_deviceResetPending || m_renderBeforeReset.has_value();

			if (m_bModeChanged && hWnd)
			{
				ApplyFullscreenWindowStyle(hWnd, !m_cfg.isWindowed);
				m_bModeChanged = false;
				bReset = true;
			}

			if (m_bSizeChanged)
			{
				if (m_cfg.isWindowed && !pWinDelegate->IsChildWindow())
				{
					int width = static_cast<int>(m_cfg.screenWidth);
					int height = static_cast<int>(m_cfg.screenHeight);
					if (IsRotateScreen())
					{
						std::swap(width, height);
					}
					const bool prevIgnore = m_bIgnoreSizeChange;
					m_bIgnoreSizeChange = true;
					pWinDelegate->SetSize(width, height);
					m_bIgnoreSizeChange = prevIgnore;
				}
				bReset = true;
				m_bSizeChanged = false;
			}

			if (bReset)
			{
				if (!m_pRenderContext || !m_pRenderDevice)
					return false;

				if (!m_deviceResetPending)
				{
					InvalidateDeviceObjects();
					m_deviceResetPending = true;
				}
				if (!m_pRenderContext->ResetDevice(m_pRenderDevice, m_cfg))
					return false;
				auto hr = RestoreDeviceObjects();
				if (FAILED(hr) || !UpdateViewPort())
				{
					OUTPUT_LOG("reset render device failed restoring objects or viewport (hr=%d)\n", hr);
					InvalidateDeviceObjects();
					return false;
				}
				FinishScreenReset();
				if (m_pGUIRoot.get())
				{
					m_pGUIRoot->SetUIScale(1.f, 1.f, true, true);
				}
				return true;
			}
		}
		return true;
	}

	void CWindowsApplication::FixWindowSize(bool fixed)
	{
		auto pWinDelegate = static_cast<RenderWindowDelegate*>(m_pRenderWindow);
		if (IsWindowedMode() && pWinDelegate)
		{
			HWND hwnd = pWinDelegate->GetHandle();
			if (!hwnd || pWinDelegate->IsChildWindow())
				return;

			LONG_PTR dwWindowStyle = ::GetWindowLongPtrW(hwnd, GWL_STYLE);
			if (fixed)
			{
				dwWindowStyle &= ~(WS_THICKFRAME | WS_MAXIMIZEBOX);
			}
			else
			{
				dwWindowStyle |= (WS_THICKFRAME | WS_MAXIMIZEBOX);
			}
			::SetWindowLongPtrW(hwnd, GWL_STYLE, dwWindowStyle);
			::SetWindowPos(hwnd, nullptr, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOOWNERZORDER | SWP_FRAMECHANGED);
		}
	}

	void CWindowsApplication::ShowWindow(bool bShow)
	{
		if (!IsFullScreenMode())
		{
			if ((GetCoreUsage() & PE_USAGE_WEB_BROWSER) != 0)
			{
				OUTPUT_LOG("ShowWindow doesn't know how to respond in web browser mode!\n");
			}
			else
			{
				HWND hWnd = CGlobals::GetAppHWND();
				if (hWnd && ::IsWindow(hWnd))
				{
					::ShowWindow(hWnd, bShow ? SW_SHOW : SW_HIDE);
				}
			}
		}
	}

	void CWindowsApplication::SetLandscapeMode(std::string landscapeMode)
	{
		m_sLandscapeMode = landscapeMode;
		auto pWinDelegate = static_cast<RenderWindowDelegate*>(m_pRenderWindow);
		if (!pWinDelegate)
			return;
		if (landscapeMode == "on")
		{
			pWinDelegate->SetScreenOrientation(RenderWindowDelegate::s_screen_orientation_landscape);
		}
		else if (landscapeMode == "off")
		{
			pWinDelegate->SetScreenOrientation(RenderWindowDelegate::s_screen_orientation_portrait);
		}
		else
		{
			pWinDelegate->SetScreenOrientation(RenderWindowDelegate::s_screen_orientation_auto);
		}
	}

	std::string CWindowsApplication::GetLandscapeMode()
	{
		auto pWinDelegate = static_cast<RenderWindowDelegate*>(m_pRenderWindow);
		if (!pWinDelegate)
			return m_sLandscapeMode.empty() ? "auto" : m_sLandscapeMode;
		auto screen_orientation = pWinDelegate->GetScreenOrientation();
		if (screen_orientation == RenderWindowDelegate::s_screen_orientation_landscape)
		{
			return "on";
		}
		else if (screen_orientation == RenderWindowDelegate::s_screen_orientation_portrait)
		{
			return "off";
		}
		else
		{
			return "auto";
		}
	}

	bool CWindowsApplication::IsRotateScreen()
	{
		auto pWinDelegate = static_cast<RenderWindowDelegate*>(m_pRenderWindow);
		return pWinDelegate ? pWinDelegate->IsRotateScreen() : false;
	}
} // end namespace
