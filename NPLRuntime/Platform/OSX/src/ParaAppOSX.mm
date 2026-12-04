#import <Cocoa/Cocoa.h>
#include "ParaAppOSX.h"
#include "RenderWindowOSX.h"
#include "FramePacing.h"
#import <QuartzCore/CAMetalLayer.h>
#include "RenderDeviceAGL.h"
#include <chrono>

using namespace  ParaEngine;

IParaEngineApp* CreateParaEngineApp()
{
    return new CParaEngineAppOSX();
}

ParaEngine::CParaEngineAppOSX::CParaEngineAppOSX()
{
    // SetTouchInputting(true);
}

bool ParaEngine::CParaEngineAppOSX::InitApp(IRenderWindow* pWindow, const char* sCommandLine /*= nullptr*/)
{
    if (!CParaEngineAppBase::InitApp(pWindow, sCommandLine))
        return false;

    if (auto* osxWindow = static_cast<RenderWindowOSX*>(pWindow))
    {
        osxWindow->UpdateAutoUIScaling(true);
    }
    return true;
}

void ParaEngine::CParaEngineAppOSX::GameToClient(int& inout_x, int & inout_y, bool bInBackbuffer /*= true*/)
{
    //throw std::logic_error("The method or operation is not implemented.");
}

void ParaEngine::CParaEngineAppOSX::ClientToGame(int& inout_x, int & inout_y, bool bInBackbuffer /*= true*/)
{
    //throw std::logic_error("The method or operation is not implemented.");
}

bool ParaEngine::CParaEngineAppOSX::AppHasFocus()
{
    if ([NSApp isActive]) {
        return true;
    } else {
        return false;
    }
}

void ParaEngine::CParaEngineAppOSX::GetStats(string& output, DWORD dwFields)
{
    if (dwFields == 0)
    {
        if (m_pRenderDevice && m_pRenderDevice->GetCaps().backendName)
            output = std::string(m_pRenderDevice->GetCaps().backendName) + " (macOS)";
        else
            output = "Metal (macOS)";
    }
}

static NSString* MakeOSXRegDefaultsKey(const string& root_key, const string& sSubKey, const string& name)
{
    std::string combined = "ParaReg/" + root_key + "/" + sSubKey + "/" + name;
    for (size_t i = 0; i < combined.size(); ++i)
    {
        if (combined[i] == '\\')
            combined[i] = '/';
    }
    return [NSString stringWithUTF8String:combined.c_str()];
}

bool ParaEngine::CParaEngineAppOSX::WriteRegStr(const string& root_key, const string& sSubKey, const string& name, const string& value)
{
    NSString* nsKey = MakeOSXRegDefaultsKey(root_key, sSubKey, name);
    NSString* nsVal = [NSString stringWithUTF8String:value.c_str()];
    if (!nsKey || !nsVal)
        return false;
    [[NSUserDefaults standardUserDefaults] setObject:nsVal forKey:nsKey];
    [[NSUserDefaults standardUserDefaults] synchronize];
    return true;
}

void ParaEngine::CParaEngineAppOSX::SetAutoLowerFrameRateWhenNotFocused(bool bEnabled)
{
    m_bAutoLowerFrameRateWhenNotFocused = bEnabled;
}

const char* ParaEngine::CParaEngineAppOSX::ReadRegStr(const string& root_key, const string& sSubKey, const string& name)
{
    static std::string s_lastRegStr;
    NSString* nsKey = MakeOSXRegDefaultsKey(root_key, sSubKey, name);
    if (!nsKey)
        return nullptr;
    NSString* nsVal = [[NSUserDefaults standardUserDefaults] stringForKey:nsKey];
    if (!nsVal)
        return nullptr;
    s_lastRegStr = [nsVal UTF8String];
    return s_lastRegStr.c_str();
}

bool ParaEngine::CParaEngineAppOSX::WriteRegDWORD(const string& root_key, const string& sSubKey, const string& name, DWORD value)
{
    NSString* nsKey = MakeOSXRegDefaultsKey(root_key, sSubKey, name);
    if (!nsKey)
        return false;
    [[NSUserDefaults standardUserDefaults] setObject:[NSNumber numberWithUnsignedLong:value] forKey:nsKey];
    [[NSUserDefaults standardUserDefaults] synchronize];
    return true;
}

DWORD ParaEngine::CParaEngineAppOSX::ReadRegDWORD(const string& root_key, const string& sSubKey, const string& name)
{
    NSString* nsKey = MakeOSXRegDefaultsKey(root_key, sSubKey, name);
    if (!nsKey)
        return 0;
    id obj = [[NSUserDefaults standardUserDefaults] objectForKey:nsKey];
    if ([obj isKindOfClass:[NSNumber class]])
        return (DWORD)[(NSNumber*)obj unsignedLongValue];
    return 0;
}

bool ParaEngine::CParaEngineAppOSX::GetAutoLowerFrameRateWhenNotFocused()
{
    return m_bAutoLowerFrameRateWhenNotFocused;
}

void ParaEngine::CParaEngineAppOSX::SetToggleSoundWhenNotFocused(bool bEnabled)
{
    m_bToggleSoundWhenNotFocused = bEnabled;
}

bool ParaEngine::CParaEngineAppOSX::GetToggleSoundWhenNotFocused()
{
    return m_bToggleSoundWhenNotFocused;
}

void ParaEngine::CParaEngineAppOSX::OnProfilingFrameRateChanged(bool enabled)
{
    if (m_pRenderDevice && m_pRenderDevice->GetBackendType() == ERHIBackend::OpenGL)
    {
        NSOpenGLContext* context = static_cast<RenderDeviceAGL*>(m_pRenderDevice)->GetGLContext();
        if (enabled)
            [context getValues:&m_savedSwapInterval forParameter:NSOpenGLContextParameterSwapInterval];
        GLint interval = enabled ? 0 : m_savedSwapInterval;
        [context setValues:&interval forParameter:NSOpenGLContextParameterSwapInterval];
    }
    else if (m_pRenderDevice && m_pRenderDevice->GetBackendType() == ERHIBackend::Metal)
    {
        NSWindow* window = (NSWindow*)m_pRenderWindow->GetNativeHandle();
        CAMetalLayer* layer = (CAMetalLayer*)window.contentView.layer;
        if ([layer respondsToSelector:@selector(setDisplaySyncEnabled:)])
        {
            if (enabled)
                m_savedSwapInterval = layer.displaySyncEnabled;
            layer.displaySyncEnabled = enabled ? NO : (m_savedSwapInterval != 0);
        }
    }
}

void ParaEngine::CParaEngineAppOSX::handle_mainloop_timer(const boost::system::error_code& err)
{
    if (!err)
    {
        auto pWindow = (RenderWindowOSX*)m_pRenderWindow;
        if (pWindow && !pWindow->ShouldClose() && GetAppState() != PEAppState_Exiting)
        {
            const auto frameStart = std::chrono::steady_clock::now();
            pWindow->PollEvents();
            if (pWindow->ShouldClose() || GetAppState() == PEAppState_Exiting)
            {
                MainLoopStop();
                return;
            }
            if (m_pRenderDevice && GetAppState() == PEAppState_Ready)
            {
                const uint32_t winW = pWindow->GetWidth();
                const uint32_t winH = pWindow->GetHeight();
                if (winW > 0 && winH > 0 &&
                    (winW != m_pRenderDevice->GetBackBufferWidth() || winH != m_pRenderDevice->GetBackBufferHeight()))
                {
                    m_pRenderDevice->Flush();
                    ResetRenderEnvironment();
                    ParaViewport vp = m_pRenderDevice->GetViewport();
                    vp.X = 0;
                    vp.Y = 0;
                    vp.Width = winW;
                    vp.Height = winH;
                    m_pRenderDevice->SetViewport(vp);
                    pWindow->UpdateAutoUIScaling(true);
                }
            }
            this->DoWork();
            // A script can request exit during this frame. Run() owns cleanup
            // after the script and frame callbacks have unwound.
            if (GetAppState() == PEAppState_Exiting)
            {
                MainLoopStop();
                return;
            }

            // Render/Present may already consume the frame budget (including
            // display sync). Wait only for the remainder, not another 10 ms.
            const double elapsed = std::chrono::duration<double>(
                std::chrono::steady_clock::now() - frameStart).count();
            const int delayMs = GetRemainingFrameDelayMs(GetRefreshTimer(), elapsed, m_profileUnlimitedFPS);
            NextLoop(delayMs, &CParaEngineAppOSX::handle_mainloop_timer, this);
        }
        else
        {
            MainLoopStop();
        }
    }
}

int ParaEngine::CParaEngineAppOSX::Run(HINSTANCE hInstance)
{
    NextLoop(50, &CParaEngineAppOSX::handle_mainloop_timer, this);
    MainLoopRun();
    FinalCleanup();
    
    return GetReturnCode();
}

void ParaEngine::CParaEngineAppOSX::StopApp()
{
    CParaEngineAppBase::StopApp();
    MainLoopStop();
}

/** set the window title when at windowed mode */
void ParaEngine::CParaEngineAppOSX::SetWindowText(const char* pChar)
{
    auto pWindow = (RenderWindowOSX*)m_pRenderWindow;
    pWindow->setTitle(pChar);
    
}

/** get the window title when at windowed mode */
const char* ParaEngine::CParaEngineAppOSX::GetWindowText()
{
    auto pWindow = (RenderWindowOSX*)m_pRenderWindow;
    return pWindow->getTitle();
}

void ParaEngine::CParaEngineAppOSX::GetScreenResolution(Vector2* pOut)
{
    if (pOut) {
        RenderWindowOSX *renderWindow = (RenderWindowOSX*)m_pRenderWindow;
        renderWindow->GetScreenResolution(&(pOut->x), &(pOut->y));
    }
}

void ParaEngine::CParaEngineAppOSX::SetScreenResolution(const Vector2& vSize)
{
    RenderWindowOSX *renderWindow = (RenderWindowOSX*)m_pRenderWindow;
    if (renderWindow)
        renderWindow->SetScreenResolution(vSize.x, vSize.y);
}

void ParaEngine::CParaEngineAppOSX::GetVisibleSize(Vector2* pOut)
{
    if (pOut && m_pRenderWindow)
    {
        pOut->x = static_cast<float>(m_pRenderWindow->GetWidth());
        pOut->y = static_cast<float>(m_pRenderWindow->GetHeight());
    }
}

bool ParaEngine::CParaEngineAppOSX::IsWindowMaximized()
{
    if (!m_pRenderWindow)
        return false;
    NSWindow* win = (NSWindow*)m_pRenderWindow->GetNativeHandle();
    if (!win)
        return false;
    return [win isZoomed] || (([win styleMask] & NSWindowStyleMaskFullScreen) != 0);
}

void ParaEngine::CParaEngineAppOSX::SetWindowMaximized(bool isMaximized)
{
    if (!m_pRenderWindow)
        return;
    NSWindow* win = (NSWindow*)m_pRenderWindow->GetNativeHandle();
    if (!win)
        return;
    const bool currentlyZoomed = ([win isZoomed] != NO);
    if (currentlyZoomed != isMaximized && (([win styleMask] & NSWindowStyleMaskFullScreen) == 0))
    {
        [win zoom:nil];
    }
}
