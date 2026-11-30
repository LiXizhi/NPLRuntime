#include "ParaEngine.h"
#include <chrono>
#include "RenderWindowDelegate.h"
#include "2dengine/GUIRoot.h"
#include "NPL/NPLHelper.h"
#include "SDL2Application.h"
#include "EventsCenter.h"
#include "util/StringHelper.h"
#ifdef __EMSCRIPTEN__
#include <algorithm>
#include <cmath>
#include <emscripten.h>
#include "AutoCamera.h"
#include "Core/DynamicAttributeField.h"
#include "Core/Variable.h"
#include "SceneObject.h"
#endif

extern HINSTANCE g_hAppInstance;
ParaEngine::IRenderWindow *CreateParaRenderWindow(const int width, const int height)
{
	auto p = new ParaEngine::RenderWindowDelegate();
	p->Create(width, height);
	return p;
}

namespace ParaEngine
{

	struct HeldKey
	{
		uint64_t lastKeyDown = 0;
		SDL_Scancode scancode = SDL_SCANCODE_UNKNOWN;
	};

	static std::unordered_map<EVirtualKey, HeldKey> s_keydown_map;
	static EVirtualKey s_ctrl_shift_alt_keys[] = {EVirtualKey::KEY_LCONTROL, EVirtualKey::KEY_RCONTROL, EVirtualKey::KEY_LSHIFT, EVirtualKey::KEY_RSHIFT, EVirtualKey::KEY_LMENU, EVirtualKey::KEY_RMENU};
	static int s_ctrl_shift_alt_keys_size = sizeof(s_ctrl_shift_alt_keys) / sizeof(s_ctrl_shift_alt_keys[0]);

	static void RefreshKeyDownMap()
	{
		static uint64_t last_refresh_timestamp = 0;
		uint64_t timestamp = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
		if (timestamp - last_refresh_timestamp < 1000)
		{
			return;
		}

		last_refresh_timestamp = timestamp;
		const Uint8* keyboardState = SDL_GetKeyboardState(nullptr);
		for (auto it = s_keydown_map.begin(); it != s_keydown_map.end();)
		{
			int timeout = 2000;
			for (int i = 0; i < s_ctrl_shift_alt_keys_size; i++)
			{
				if (s_ctrl_shift_alt_keys[i] == it->first)
				{
					timeout = 5000;
				}
			}

			// Changing modifiers can stop browser key repeat while the movement key is still down.
			// Keep the timeout for injected keys and lost releases that SDL no longer reports as held.
			const HeldKey& held = it->second;
			if ((held.lastKeyDown + timeout) < timestamp &&
				(held.scancode == SDL_SCANCODE_UNKNOWN || !keyboardState[held.scancode]))
			{
				CGUIRoot::GetInstance()->SendKeyUpEvent(it->first);
				it = s_keydown_map.erase(it);
			}
			else
			{
				it++;
			}
		}
	}

	void RenderWindowDelegate::OnTouch(int nType, TouchEvent::TouchEventMsgType nTouchType, int touch_id, float x, float y, int nTimeTick)
	{
		if (CGlobals::GetApp()->GetAppState() != PEAppState_Ready)
		{
			return;
		}

		if (nTouchType == TouchEvent::TouchEvent_POINTER_DOWN)
		{
			((CSDL2Application *)(CGlobals::GetApp()))->SetTouchInputting(true);
		}

		TouchEvent e(nType, nTouchType, touch_id, x, y, nTimeTick);
		CGUIRoot::GetInstance()->handleTouchEvent(e);
	}

	void RenderWindowDelegate::OnMouseButton(EMouseButton button, EKeyState state, uint32_t x, uint32_t y)
	{
		if (CGlobals::GetApp()->GetAppState() != PEAppState_Ready)
		{
			return;
		}

		if (state == EKeyState::PRESS)
		{
			((CSDL2Application *)(CGlobals::GetApp()))->SetTouchInputting(false);
		}

		CGUIRoot::GetInstance()->GetMouse()->PushMouseEvent(DeviceMouseEventPtr(new DeviceMouseButtonEvent(button, state, x, y)));
	}

	void RenderWindowDelegate::OnMouseMove(uint32_t x, uint32_t y)
	{
		if (CGlobals::GetApp()->GetAppState() != PEAppState_Ready)
		{
			return;
		}
		CGUIRoot::GetInstance()->GetMouse()->PushMouseEvent(DeviceMouseEventPtr(new DeviceMouseMoveEvent(x, y)));
	}

	void RenderWindowDelegate::OnMouseWheel(float x, float y, float delta, bool horizontal)
	{
		if (CGlobals::GetApp()->GetAppState() != PEAppState_Ready)
		{
			return;
		}
		CGUIRoot::GetInstance()->GetMouse()->PushMouseEvent(DeviceMouseEventPtr(new DeviceMouseWheelEvent(delta, horizontal)));
	}

#ifdef __EMSCRIPTEN__
	extern "C" EMSCRIPTEN_KEEPALIVE bool WebTrackpadInput(int input, double dx, double dy, double x, double y)
	{
		auto* app = CGlobals::GetApp();
		if (!app || app->GetAppState() != PEAppState_Ready || !app->GetRenderWindow())
			return false;
		auto* window = static_cast<RenderWindowDelegate*>(app->GetRenderWindow());
		return window->OnTrackpadInput(static_cast<RenderWindowDelegate::TrackpadInput>(input), dx, dy, x, y);
	}

	bool RenderWindowDelegate::OnTrackpadInput(TrackpadInput input, double dx, double dy, double x, double y)
	{
		auto* gui = CGUIRoot::GetInstance();
		auto* mouse = gui->GetMouse();
		const auto setUIScrollActive = [gui](bool active) {
			CVariable tracking;
			tracking = active;
			gui->SetDynamicField("TrackpadScrollActive", tracking);
		};

		const bool momentum = input == TrackpadInput::Momentum;
		if (input == TrackpadInput::End || (momentum && m_trackpadTarget != TrackpadTarget::ScrollUI))
		{
			if (m_trackpadTarget == TrackpadTarget::DragCamera)
			{
				mouse->SetTrackpadDrag(false);
				OnMouseButton(EMouseButton::RIGHT, EKeyState::RELEASE, std::lround(m_trackpadX), std::lround(m_trackpadY));
				// Restore the cursor to the browser's actual pointer position.
				OnMouseMove(std::lround(x), std::lround(y));
			}
			else if (m_trackpadTarget == TrackpadTarget::ScrollUI)
				setUIScrollActive(false);
			m_trackpadTarget = momentum ? TrackpadTarget::Blocked : TrackpadTarget::None;
			m_pinchRemainder = 0;
			return true;
		}

		const bool overUI = gui->IsScrollableUIAt(std::lround(x), std::lround(y));
		const bool modal = gui->GetTopLevelControl() != nullptr;
		if (m_trackpadTarget == TrackpadTarget::None)
		{
			if (input == TrackpadInput::Pinch)
				m_trackpadTarget = (overUI || modal) ? TrackpadTarget::PinchUI : TrackpadTarget::ZoomCamera;
			else if (overUI)
			{
				m_trackpadTarget = TrackpadTarget::ScrollUI;
				setUIScrollActive(true);
			}
			else if (modal)
				m_trackpadTarget = TrackpadTarget::Blocked;
			else
			{
				m_trackpadTarget = TrackpadTarget::DragCamera;
				m_trackpadX = x;
				m_trackpadY = y;
				mouse->SetTrackpadDrag(true);
				OnMouseButton(EMouseButton::RIGHT, EKeyState::PRESS, std::lround(x), std::lround(y));
			}
		}

		switch (m_trackpadTarget)
		{
		case TrackpadTarget::ScrollUI:
			if (momentum)
				setUIScrollActive(false);
			if (overUI)
			{
				// Match the native conversion from trackpad points to wheel ticks.
				if (int ticks = std::lround(-dx * 3))
					mouse->PushMouseEvent(std::make_shared<DeviceMouseWheelEvent>(ticks, true, true));
				if (int ticks = std::lround(-dy * 3))
					mouse->PushMouseEvent(std::make_shared<DeviceMouseWheelEvent>(ticks, false, true));
			}
			break;
		case TrackpadTarget::DragCamera:
			if (!modal && std::abs(dx) + std::abs(dy) > 0)
			{
				const int oldX = std::lround(m_trackpadX);
				const int oldY = std::lround(m_trackpadY);
				m_trackpadX -= dx;
				m_trackpadY -= dy;
				const int newX = std::lround(m_trackpadX);
				const int newY = std::lround(m_trackpadY);
				mouse->AddTrackpadMotion(newX - oldX, newY - oldY);
				OnMouseMove(newX, newY);
			}
			break;
		case TrackpadTarget::PinchUI:
			if (auto* enabled = gui->GetDynamicField("EnableUIPinchZoom"); enabled && static_cast<bool>(*enabled))
			{
				const double scaled = dy * 1000.0 + m_pinchRemainder;
				const int ticks = std::lround(scaled);
				m_pinchRemainder = scaled - ticks;
				if (ticks)
					mouse->PushMouseEvent(std::make_shared<DeviceMouseWheelEvent>(ticks, false, false, true));
			}
			break;
		case TrackpadTarget::ZoomCamera:
		{
			auto* scene = CGlobals::GetScene();
			if (modal || !scene || !scene->IsSceneEnabled() || scene->IsBlockInput())
				break;
			auto* camera = dynamic_cast<CAutoCamera*>(scene->GetCurrentCamera());
			if (!camera || camera->IsBlockInput() || camera->GetMaxCameraObjectDistance() <= 0.5)
				break;
			const auto mode = camera->GetCameraMode();
			if (mode != CameraFollowFirstPerson && mode != CameraFollowThirdPerson)
				break;
			if (!camera->GetEnableMouseWheel() && !camera->IsEnableMouseRightDrag() && !camera->IsEnableMouseLeftDrag())
				break;
			const double minDistance = std::max(camera->GetMinCameraObjectDistance(), static_cast<double>(camera->GetNearPlane()));
			const double distance = camera->GetCameraObjectDistance() * std::exp(-dy);
			camera->SetCameraObjectDistance(std::min(camera->GetMaxCameraObjectDistance(), std::max(minDistance, distance)));
			break;
		}
		default:
			break;
		}
		return true;
	}
#endif

	void RenderWindowDelegate::PollEvents()
	{
		RefreshKeyDownMap();
		RenderWindowSDL2::PollEvents();
	}

	void RenderWindowDelegate::OnKey(EVirtualKey key, EKeyState state, SDL_Scancode scancode)
	{
		if (CGlobals::GetApp()->GetAppState() != PEAppState_Ready)
		{
			return;
		}
		uint64_t timestamp = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
		bool pressed = state == EKeyState::PRESS ? true : false;
		if (pressed)
		{
			CGUIRoot::GetInstance()->SendKeyDownEvent(key);
			HeldKey& held = s_keydown_map[key];
			held.lastKeyDown = timestamp;
			if (scancode != SDL_SCANCODE_UNKNOWN)
				held.scancode = scancode;

			for (int i = 0; i < s_ctrl_shift_alt_keys_size; i++)
			{
				auto i_key = s_ctrl_shift_alt_keys[i];
				auto modifier = s_keydown_map.find(i_key);
				if (modifier != s_keydown_map.end())
				{
					modifier->second.lastKeyDown = timestamp;
				}
			}
		}
		else
		{
			CGUIRoot::GetInstance()->SendKeyUpEvent(key);
			s_keydown_map.erase(key);
		}

		RefreshKeyDownMap();
	}

	void RenderWindowDelegate::OnChar(unsigned int character)
	{
		if (CGlobals::GetApp()->GetAppState() != PEAppState_Ready)
		{
			return;
		}
		auto pGUI = CGUIRoot::GetInstance()->GetUIKeyFocus();
		if (pGUI)
		{
			std::wstring s;
			s += (WCHAR)character;
			pGUI->OnHandleWinMsgChars(s);
		}
	}

	void RenderWindowDelegate::OnClearChar(std::string text)
	{
		auto pGUI = CGUIRoot::GetInstance()->GetUIKeyFocus();
		if (pGUI)
			pGUI->SetTextA("");
		OnChar(text);
	}

	void RenderWindowDelegate::OnChar(std::string sTextUTF8)
	{
		auto app = CGlobals::GetApp();
		if (app->GetAppState() != PEAppState_Ready)
			return;

		auto pGUI = CGUIRoot::GetInstance()->GetUIKeyFocus();
		if (pGUI)
		{
			std::u16string sTextWide;
			if (StringHelper::UTF8ToUTF16(sTextUTF8, sTextWide))
			{
				pGUI->OnHandleWinMsgChars(std::wstring(sTextWide.begin(), sTextWide.end()));
			}
		}
	}
	void RenderWindowDelegate::OnDropFiles(const std::string &files)
	{
		if (!files.empty())
		{
			if (CGlobals::GetEventsCenter())
			{
				// msg = command line.
				std::string msg = "msg=";
				NPL::NPLHelper::EncodeStringInQuotation(msg, (int)msg.size(), files.c_str());
				msg.append(";");
				SystemEvent event(SystemEvent::SYS_WM_DROPFILES, msg);
				CGlobals::GetEventsCenter()->FireEvent(event);
			}
		}
	}

	void RenderWindowDelegate::OnSize(int w, int h)
	{
		auto app = CGlobals::GetApp();
		// static int s_last_width = 0;
		// static int s_last_height = 0;
		if (app->IsTouchInputting())
		{
			// if (s_last_width != w && s_last_height != h)
			// {
			// 	std::cout << "last_width: " << s_last_width << " last_height: " << s_last_height << " width: " << w << " height: " << h << std::endl;
			// 	s_last_width = w;
			// 	s_last_height = h;
			// }
			// else if (s_last_width == w && s_last_height != h)
			// {
			// 	// 触屏方式忽略垂直高度变化(输入法影响)
			// 	return;
			// }

			if (((CSDL2Application *)(CGlobals::GetApp()))->IsInputing())
			{
				return;
			}
		}

		std::cout << "OnSize" << " w: " << w << " h: " << h << std::endl;
		if (w > 0 && h > 0)
		{
			app->SetResolution((float)w, (float)h);
			app->UpdateScreenMode();
		}
	}
} // end namespace
