#pragma once
#include "Framework/InputSystem/VirtualKey.h"
#include <map>

#define L_PRESSED(x) (((x)->m_dims2.rgbButtons[0]&0x80)!=0)
#define R_PRESSED(x) (((x)->m_dims2.rgbButtons[1]&0x80)!=0)
#define M_PRESSED(x) (((x)->m_dims2.rgbButtons[2]&0x80)!=0)

#define SAMPLE_BUFFER_SIZE 1024

namespace ParaEngine
{
	struct SpriteFontEntity;
	struct TextureEntity;

	/** base class for GUI mouse
	*/
	class CGUIMouseVirtual
	{
	public:
		CGUIMouseVirtual();
		virtual ~CGUIMouseVirtual();
	public:
		virtual bool ReadBufferedData();
		virtual bool ReadImmediateData();
		virtual void Update();
		/** reset mouse to make the mouse delta correct in the next frame. */
		virtual void ResetLastMouseState();

		virtual void Reset();
		virtual bool IsButtonDown(const EMouseButton button);
		/** the current mouse wheel delta in steps, such as -2,-1,0,1,2 */
		virtual int	 GetMouseWheelDeltaSteps();
		/** the current mouse X delta in steps, such as -2,-1,0,1,2 */
		virtual int	 GetMouseXDeltaSteps();
		/** the current mouse Y delta in steps, such as -2,-1,0,1,2 */
		virtual int	 GetMouseYDeltaSteps();

		virtual bool IsLocked();
		/** true to lock the mouse at its current location*/
		virtual void SetLock(bool bLock);

		/** push a standard windows mouse event to the buffer for processing in the next frame move. */
		virtual void PushMouseEvent(const DeviceMouseEventPtr &msg);
#ifdef __EMSCRIPTEN__
		void SetTrackpadDrag(bool active) { m_trackpadDrag = active; }
		void AddTrackpadMotion(int dx, int dy);
#endif

		virtual void SetCapture(CGUIBase* obj);
		virtual void ReleaseCapture(CGUIBase* obj);
		virtual CGUIBase* GetCapture();
		virtual void ReleaseCapture();

		/** true to show the cursor. only show if previous call is hide and vice versa. */
		virtual void ShowCursor(bool bShowCursor);

		/** Force the device to show its cursor. this is different from ShowCursor in that it always calls the device API to set the cursor. */
		virtual void ForceShowCursor(bool bShow);

		bool IsCursorVisible() const { return m_bShowCursor; }

		/** get the cursor size in pixels */
		virtual int GetCursorSize(){ return 32; };

		virtual void SetCursorFromFile(const char *szCursor, int XHotSpot = -1, int YHotSpot = -1, bool force = false);

#if defined(WIN32) && !defined(NPLRUNTIME_SERVER)
		/** Apply the active custom/hidden cursor on WM_SETCURSOR (returns true if handled). */
		bool ApplySystemCursor();
#endif
		virtual const char* GetCursorFile(int * pXHotSpot = NULL, int* pYHotSpot = NULL)
		{
			if (pXHotSpot) *pXHotSpot = m_XHotSpot;
			if (pYHotSpot) *pYHotSpot = m_YHotSpot;
			return m_szCursorName.c_str();
		}
		virtual void SetCursorFont(SpriteFontEntity* pFont, Color defaultFontColor, DWORD dwTextFormat = DT_CENTER | DT_VCENTER) {}
		virtual void SetCursorTextA(const char* strText) {}
		virtual void SetCursorTexture(TextureEntity* pTexture, RECT* prcTexture, Color defaultTextureColor = 0xffffffff) {}

		/** swap left/right button.*/
		virtual bool IsMouseButtonSwapped();
		virtual void SetMouseButtonSwapped(bool bSwapped);

		/** get current cursor position. */
		virtual void GetDeviceCursorPos(int& x, int&y);
		virtual void SetDeviceCursorPos(int x, int y);
		/** only change m_x, m_y, which is pretty fast. */
		virtual void SetMousePosition(int x, int y);

		/** check if there is any unprocessed buffered window mouse message. we call this function before Update() to check if there is any mouse event*/
		virtual int GetBufferedMessageCount();

		bool HasSimulatedMouseEvent() const;

		void SetHasSimulatedMouseEvent(bool value);
	protected:
		bool m_bLock;
		/** whether to use window message for buffered mouse event. default to true, if false, directInput will be used. */
		bool m_bUseWindowMessage;
		/** swap left/right button.*/
		bool m_bSwapMouseButton;
		bool m_bLastMouseReset;
		bool m_bHasSimulatedMouseEvent;
#ifdef __EMSCRIPTEN__
		bool m_trackpadDrag = false;
		int m_trackpadDX = 0;
		int m_trackpadDY = 0;
#endif
		std::string m_szCursorName;
		int m_XHotSpot = 0;
		int m_YHotSpot = 0;
		bool m_bShowCursor = true;
#if defined(WIN32) && !defined(NPLRUNTIME_SERVER)
		void UpdateLockedCursor();
		RECT m_lockedCursorRect = {};
		POINT m_cursorBeforeLock = {};
		HCURSOR m_hCurrentCursor = NULL;
		std::map<std::string, std::pair<HCURSOR, bool>> m_cursorCache;
#endif
	public:
		DeviceMouseEventPtr m_didod[SAMPLE_BUFFER_SIZE];  // Receives buffered data
		uint32_t m_dwElements;

		DeviceMouseState m_dims2; // DirectInput Mouse state buffer
		DeviceMouseState m_lastMouseState;
		DeviceMouseState m_curMouseState;
		int m_x, m_y; //coordinate of the current mouse position

		DeviceMouseEventPtr	m_buffered_mouse_msgs[SAMPLE_BUFFER_SIZE / 2];
		int m_buffered_mouse_msgs_count;

		bool m_isTouchInputting;

		CGUIBase * m_objCaptured;
	};
}
