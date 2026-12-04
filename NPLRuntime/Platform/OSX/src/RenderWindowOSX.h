#pragma once
#import <Cocoa/Cocoa.h>
#include <string>
#include <cstdint>
#include "ParaEngine.h"
#include "ParaEngineRenderBase.h"
#include "Framework/InputSystem/VirtualKey.h"

namespace ParaEngine
{
    class RenderWindowOSX : public CParaEngineRenderBase
    {
    public:
        RenderWindowOSX(const int width, const int height, bool showWindow = true);
        explicit RenderWindowOSX(NSWindow* existingWindow);
        virtual ~RenderWindowOSX() override;
    public:
        virtual unsigned int GetWidth() const override;
        virtual unsigned int GetHeight() const override;
        virtual intptr_t GetNativeHandle() const override;
        bool GetMonitorSize(int& width, int& height) const override;
        void PollEvents();
        bool ShouldClose() const;

        void setTitle(const char* title);
        const char* getTitle();
        
        void GetScaleFactor(double& x, double& y) const;
        float currentBackingScaleFactor = 1;
        void GetScreenResolution(float* pX, float* pY);
        void SetScreenResolution(CGFloat w, CGFloat h);
        double ComputeAutoUIScale() const;
        void UpdateAutoUIScaling(bool bForce = false);
        void OnWindowSizeChanged();
    public:
        bool OnShouldClose();
        
               
        void OnMouseDown(EMouseButton button, NSEvent* event);
        void OnMouseUp(EMouseButton button, NSEvent* event);
        void OnMouseMove(NSEvent* event);
        void OnKey(EKeyState state, NSEvent* event);
        void OnFlagsChanged(NSEvent* event);
        void SyncInputModifiers(NSEventModifierFlags flags);
        void OnScrollWheel(NSEvent* event);
        void OnMagnify(NSEvent* event);
        void CancelScrollGesture();
        bool SampleTrackpadDrag(DeviceMouseState& frame, DeviceMouseState& cursor);
        void OnInsertText(NSString* string);
        bool ShouldAcceptTextInput() const;
        bool ShouldEnableIME() const;
        void SyncIMEState();
        
        NSRect GetCharacterRect();
    private:
        NSPoint GetMousePosition(NSEvent* event) const;
        void EndTrackpadDrag();
        void OnMouseEvent(EMouseButton button, EKeyState state, NSEvent* event);
        void OnMouseButton(EMouseButton button, EKeyState state, int x, int y);
        void OnKey(EVirtualKey key, EKeyState state);
        
        void OnMouseMove(int x, int y);
        void SendWheel(float deltaX, float deltaY, bool precise = false);
    protected:
        bool m_shouldClose;
        NSWindow* m_window;
        bool m_scrollGestureOverUI = false;
        bool m_magnifyingWorld = false;
        double m_pinchMilliRemainder = 0.0;
        enum class TrackpadDrag { Idle, Active, Released };
        TrackpadDrag m_trackpadDrag = TrackpadDrag::Idle;
        NSPoint m_dragPosition = NSZeroPoint;
        NSPoint m_lastDragSample = NSZeroPoint;
        float m_lastAutoUIScale = 0.0f;
        uint32_t m_lastPhysicalWidth = 0;
        uint32_t m_lastPhysicalHeight = 0;
        int m_startupLuaSyncFrames = 8;
        EVirtualKey m_curPressKey = ParaEngine::EVirtualKey::KEY_UNKNOWN;
        NSEventModifierFlags m_inputModifiers = 0;
    };
}
