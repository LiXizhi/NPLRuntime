#include "ParaEngine.h"
#include "RenderWindowSDL2.h"
#include "2dengine/GUIRoot.h"
#include "SDL2Application.h"
#include <unordered_map>

#include "ViewportManager.h"
#include "Globals.h"
#include "IParaWebXR.h"
#if defined(__linux__) && !defined(ANDROID) && !defined(__EMSCRIPTEN__)
#include "LinuxDesktop.h"
#include "EventClasses.h"
#include "EventsCenter.h"
#include "2dengine/GUIMouseVirtual.h"
#include "ParaImage.h"
#include "ParaFile.h"
#endif

#ifdef __EMSCRIPTEN__
#include "emscripten.h"
#include "Js.h"
#endif

namespace ParaEngine
{
	static std::unordered_map<unsigned long, EVirtualKey> s_keymap;

	static void InitVirtualKeyMap()
	{
		if (s_keymap.size() == 0)
		{
			s_keymap[SDLK_UNKNOWN] = EVirtualKey::KEY_UNKNOWN;
			s_keymap[SDLK_SPACE] = EVirtualKey::KEY_SPACE;
			s_keymap[SDLK_QUOTEDBL] = EVirtualKey::KEY_APOSTROPHE;
			s_keymap[SDLK_BACKQUOTE] = EVirtualKey::KEY_GRAVE;
			s_keymap[SDLK_COMMA] = EVirtualKey::KEY_COMMA;
			s_keymap[SDLK_PERIOD] = EVirtualKey::KEY_PERIOD;
			s_keymap[SDLK_SLASH] = EVirtualKey::KEY_SLASH;
			s_keymap[SDLK_0] = EVirtualKey::KEY_0;
			s_keymap[SDLK_1] = EVirtualKey::KEY_1;
			s_keymap[SDLK_2] = EVirtualKey::KEY_2;
			s_keymap[SDLK_3] = EVirtualKey::KEY_3;
			s_keymap[SDLK_4] = EVirtualKey::KEY_4;
			s_keymap[SDLK_5] = EVirtualKey::KEY_5;
			s_keymap[SDLK_6] = EVirtualKey::KEY_6;
			s_keymap[SDLK_7] = EVirtualKey::KEY_7;
			s_keymap[SDLK_8] = EVirtualKey::KEY_8;
			s_keymap[SDLK_9] = EVirtualKey::KEY_9;
			s_keymap[SDLK_SEMICOLON] = EVirtualKey::KEY_SEMICOLON;
			s_keymap[SDLK_a] = EVirtualKey::KEY_A;
			s_keymap[SDLK_b] = EVirtualKey::KEY_B;
			s_keymap[SDLK_c] = EVirtualKey::KEY_C;
			s_keymap[SDLK_d] = EVirtualKey::KEY_D;
			s_keymap[SDLK_e] = EVirtualKey::KEY_E;
			s_keymap[SDLK_f] = EVirtualKey::KEY_F;
			s_keymap[SDLK_g] = EVirtualKey::KEY_G;
			s_keymap[SDLK_h] = EVirtualKey::KEY_H;
			s_keymap[SDLK_i] = EVirtualKey::KEY_I;
			s_keymap[SDLK_j] = EVirtualKey::KEY_J;
			s_keymap[SDLK_k] = EVirtualKey::KEY_K;
			s_keymap[SDLK_l] = EVirtualKey::KEY_L;
			s_keymap[SDLK_m] = EVirtualKey::KEY_M;
			s_keymap[SDLK_n] = EVirtualKey::KEY_N;
			s_keymap[SDLK_o] = EVirtualKey::KEY_O;
			s_keymap[SDLK_p] = EVirtualKey::KEY_P;
			s_keymap[SDLK_q] = EVirtualKey::KEY_Q;
			s_keymap[SDLK_r] = EVirtualKey::KEY_R;
			s_keymap[SDLK_s] = EVirtualKey::KEY_S;
			s_keymap[SDLK_t] = EVirtualKey::KEY_T;
			s_keymap[SDLK_u] = EVirtualKey::KEY_U;
			s_keymap[SDLK_v] = EVirtualKey::KEY_V;
			s_keymap[SDLK_w] = EVirtualKey::KEY_W;
			s_keymap[SDLK_x] = EVirtualKey::KEY_X;
			s_keymap[SDLK_y] = EVirtualKey::KEY_Y;
			s_keymap[SDLK_z] = EVirtualKey::KEY_Z;
			s_keymap[SDLK_LEFTBRACKET] = EVirtualKey::KEY_LBRACKET;
			s_keymap[SDLK_BACKSLASH] = EVirtualKey::KEY_BACKSLASH;
			s_keymap[SDLK_RIGHTBRACKET] = EVirtualKey::KEY_RBRACKET;
			s_keymap[SDLK_BACKQUOTE] = EVirtualKey::KEY_GRAVE;

			/// Function Keys
			s_keymap[SDLK_ESCAPE] = EVirtualKey::KEY_ESCAPE;
			s_keymap[SDLK_RETURN] = EVirtualKey::KEY_RETURN;
			s_keymap[SDLK_TAB] = EVirtualKey::KEY_TAB;
			s_keymap[SDLK_BACKSPACE] = EVirtualKey::KEY_BACK;
			s_keymap[SDLK_INSERT] = EVirtualKey::KEY_INSERT;
			s_keymap[SDLK_DELETE] = EVirtualKey::KEY_DELETE;
			s_keymap[SDLK_RIGHT] = EVirtualKey::KEY_RIGHT;
			s_keymap[SDLK_LEFT] = EVirtualKey::KEY_LEFT;
			s_keymap[SDLK_DOWN] = EVirtualKey::KEY_DOWN;
			s_keymap[SDLK_UP] = EVirtualKey::KEY_UP;
			s_keymap[SDLK_PAGEUP] = EVirtualKey::KEY_PRIOR;
			s_keymap[SDLK_PAGEDOWN] = EVirtualKey::KEY_NEXT;
			s_keymap[SDLK_HOME] = EVirtualKey::KEY_HOME;
			s_keymap[SDLK_END] = EVirtualKey::KEY_END;
			s_keymap[SDLK_CAPSLOCK] = EVirtualKey::KEY_CAPITAL;
			s_keymap[SDLK_SCROLLLOCK] = EVirtualKey::KEY_SCROLL;
			s_keymap[SDLK_NUMLOCKCLEAR] = EVirtualKey::KEY_NUMLOCK;
			s_keymap[SDLK_PAUSE] = EVirtualKey::KEY_PAUSE;
			s_keymap[SDLK_F1] = EVirtualKey::KEY_F1;
			s_keymap[SDLK_F2] = EVirtualKey::KEY_F2;
			s_keymap[SDLK_F3] = EVirtualKey::KEY_F3;
			s_keymap[SDLK_F4] = EVirtualKey::KEY_F4;
			s_keymap[SDLK_F5] = EVirtualKey::KEY_F5;
			s_keymap[SDLK_F6] = EVirtualKey::KEY_F6;
			s_keymap[SDLK_F7] = EVirtualKey::KEY_F7;
			s_keymap[SDLK_F8] = EVirtualKey::KEY_F8;
			s_keymap[SDLK_F9] = EVirtualKey::KEY_F9;
			s_keymap[SDLK_F10] = EVirtualKey::KEY_F10;
			s_keymap[SDLK_F11] = EVirtualKey::KEY_F11;
			s_keymap[SDLK_F12] = EVirtualKey::KEY_F12;

			s_keymap[SDLK_KP_0] = EVirtualKey::KEY_NUMPAD0;
			s_keymap[SDLK_KP_1] = EVirtualKey::KEY_NUMPAD1;
			s_keymap[SDLK_KP_2] = EVirtualKey::KEY_NUMPAD2;
			s_keymap[SDLK_KP_3] = EVirtualKey::KEY_NUMPAD3;
			s_keymap[SDLK_KP_4] = EVirtualKey::KEY_NUMPAD4;
			s_keymap[SDLK_KP_5] = EVirtualKey::KEY_NUMPAD5;
			s_keymap[SDLK_KP_6] = EVirtualKey::KEY_NUMPAD6;
			s_keymap[SDLK_KP_7] = EVirtualKey::KEY_NUMPAD7;
			s_keymap[SDLK_KP_8] = EVirtualKey::KEY_NUMPAD8;
			s_keymap[SDLK_KP_9] = EVirtualKey::KEY_NUMPAD9;
			s_keymap[SDLK_KP_ENTER] = EVirtualKey::KEY_NUMPADENTER;
			s_keymap[SDLK_KP_DECIMAL] = EVirtualKey::KEY_DECIMAL;
			s_keymap[SDLK_KP_DIVIDE] = EVirtualKey::KEY_DIVIDE;
			s_keymap[SDLK_KP_MULTIPLY] = EVirtualKey::KEY_MULTIPLY;
			s_keymap[SDLK_KP_MINUS] = EVirtualKey::KEY_SUBTRACT;
			s_keymap[SDLK_MINUS] = EVirtualKey::KEY_MINUS;
			s_keymap[SDLK_KP_PLUS] = EVirtualKey::KEY_ADD;
			s_keymap[SDLK_SEPARATOR] = EVirtualKey::KEY_RETURN;
			s_keymap[SDLK_LSHIFT] = EVirtualKey::KEY_LSHIFT;
			s_keymap[SDLK_LCTRL] = EVirtualKey::KEY_LCONTROL;
			s_keymap[SDLK_RSHIFT] = EVirtualKey::KEY_RSHIFT;
			s_keymap[SDLK_RCTRL] = EVirtualKey::KEY_RCONTROL;
			s_keymap[SDLK_LALT] = EVirtualKey::KEY_LMENU;
			s_keymap[SDLK_RALT] = EVirtualKey::KEY_RMENU;
			s_keymap[SDLK_MENU] = EVirtualKey::KEY_ALT;
			s_keymap[SDLK_EQUALS] = EVirtualKey::KEY_EQUALS;
			s_keymap[SDLK_KP_EQUALS] = EVirtualKey::KEY_NUMPADEQUALS;
			s_keymap[SDLK_QUOTE] = EVirtualKey::KEY_APOSTROPHE;

#ifdef __EMSCRIPTEN__
			// SDL_GetKeyName
			// SDL_GetKeyFromName
			for (auto it = s_keymap.begin(); it != s_keymap.end(); it++) {
				auto key = it->first;
				JS::SetKeyCodeName(int(it->second), SDL_GetKeyName(key));
			}
			std::cout << "===============SetKeyCodeName Done=======================" << std::endl;
#endif
		}
	}

	// Plain char is unsigned on Linux ARM64. Preserve -1 for non-keypad keys.
	int RenderWindowSDL2::GetKeyChar(unsigned long vk)
	{
		if (vk == SDLK_KP_0) return !m_isNumLockEnabled ? -1 : '0';
		else if (vk == SDLK_KP_1) return !m_isNumLockEnabled ? -1 : '1';
		else if (vk == SDLK_KP_2) return !m_isNumLockEnabled ? -1 : '2';
		else if (vk == SDLK_KP_3) return !m_isNumLockEnabled ? -1 : '3';
		else if (vk == SDLK_KP_4) return !m_isNumLockEnabled ? -1 : '4';
		else if (vk == SDLK_KP_5) return !m_isNumLockEnabled ? -1 : '5';
		else if (vk == SDLK_KP_6) return !m_isNumLockEnabled ? -1 : '6';
		else if (vk == SDLK_KP_7) return !m_isNumLockEnabled ? -1 : '7';
		else if (vk == SDLK_KP_8) return !m_isNumLockEnabled ? -1 : '8';
		else if (vk == SDLK_KP_9) return !m_isNumLockEnabled ? -1 : '9';
		else if (vk == SDLK_KP_DECIMAL) return !m_isNumLockEnabled ? -1 : '.';
		else if (vk == SDLK_KP_PERIOD) return !m_isNumLockEnabled ? -1 : '.';
		// else if (vk == SDLK_KP_ENTER) return m_isNumLockEnabled ? -1 : '\r';
		else if (vk == SDLK_KP_DIVIDE) return '/';
		else if (vk == SDLK_KP_MULTIPLY) return '*';
		else if (vk == SDLK_KP_MINUS) return '-';
		else if (vk == SDLK_KP_PLUS) return '+';
		else if (vk == SDLK_KP_EQUALS) return !m_isNumLockEnabled ? -1 : '=';
		
		return -1;
	}

	EVirtualKey RenderWindowSDL2::SDL2VirtualKeyToParaVK(unsigned long vk)
	{
		InitVirtualKeyMap();
		if (!m_isNumLockEnabled)
		{
			if (vk == SDLK_KP_4)
				return EVirtualKey::KEY_LEFT;
			else if (vk == SDLK_KP_6)
				return EVirtualKey::KEY_RIGHT;
			else if (vk == SDLK_KP_8)
				return EVirtualKey::KEY_UP;
			else if (vk == SDLK_KP_2)
				return EVirtualKey::KEY_DOWN;
			else if (vk == SDLK_KP_7)
				return EVirtualKey::KEY_HOME;
			else if (vk == SDLK_KP_1)
				return EVirtualKey::KEY_END;
			else if (vk == SDLK_KP_9)
				return EVirtualKey::KEY_PRIOR;
			else if (vk == SDLK_KP_3)
				return EVirtualKey::KEY_NEXT;
			else if (vk == SDLK_KP_0)
				return EVirtualKey::KEY_INSERT;
			else if (vk == SDLK_KP_PERIOD)
				return EVirtualKey::KEY_DELETE;
		}
		auto result = s_keymap.find(vk);
		if (result != s_keymap.end())
		{
			return result->second;
		}
		return EVirtualKey::KEY_UNKNOWN;
	}

	unsigned long RenderWindowSDL2::ParaVKToSDL2VirtualKey(EVirtualKey key)
	{
		InitVirtualKeyMap();
		for (auto kv : s_keymap)
		{
			if (kv.second == key)
			{
				return kv.first;
			}
		}
		return -1;
	}

	bool RenderWindowSDL2::Create(int defaultWdith, int defaultHeight, bool enableGL)
	{
		Uint32 winFlags = SDL_WINDOW_RESIZABLE;
#ifndef PARA_RHI_HAS_WEBGPU
		if (enableGL)
			winFlags |= SDL_WINDOW_OPENGL;
#endif
		m_sdl2_window = SDL_CreateWindow("Paracraft", SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED, defaultWdith, defaultHeight, winFlags);
		if (!m_sdl2_window)
		{
			SDL_LogError(SDL_LOG_CATEGORY_VIDEO, "SDL_CreateWindow(%dx%d) failed: %s", defaultWdith, defaultHeight, SDL_GetError());
			return false;
		}
		g_WindowMap[m_sdl2_window] = this;

		m_window_width = defaultWdith;
		m_window_height = defaultHeight;
		m_sdl_window_width = defaultWdith;
		m_sdl_window_height = defaultHeight;
#ifdef __EMSCRIPTEN__
		if (m_sdl2_window && m_sdl_window_width > 0 && m_sdl_window_height > 0)
		{
			SDL_SetWindowSize(m_sdl2_window, m_sdl_window_width, m_sdl_window_height);
		}
#endif

		const Uint8 *keyboardState = SDL_GetKeyboardState(NULL);
		(void)keyboardState;
#ifndef __EMSCRIPTEN__
		// Disable OS IME text composition by default until an IME-enabled edit control gains focus.
		SDL_StopTextInput();
#endif

#ifndef PARA_RHI_HAS_WEBGPU
		if (enableGL && !EnsureGLContext())
		{
			Destroy();
			return false;
		}
#endif
		return true;
	}

	bool RenderWindowSDL2::EnsureGLContext()
	{
		if (m_gl_context)
			return true;
		if (!m_sdl2_window)
			return false;

		auto configureGLAttributes = [](int esMajorVersion)
		{
			SDL_GL_SetAttribute(SDL_GL_DEPTH_SIZE, 24);
			SDL_GL_SetAttribute(SDL_GL_STENCIL_SIZE, 8);
#ifdef __EMSCRIPTEN__
			SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_ES);
			SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, esMajorVersion);
			SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 0);
#else
			(void)esMajorVersion;
#endif
		};

		configureGLAttributes(3);
		if ((SDL_GetWindowFlags(m_sdl2_window) & SDL_WINDOW_OPENGL) == 0)
		{
			g_WindowMap.erase(m_sdl2_window);
			SDL_DestroyWindow(m_sdl2_window);
			m_sdl2_window = SDL_CreateWindow("Paracraft", SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED, m_window_width, m_window_height, SDL_WINDOW_OPENGL | SDL_WINDOW_RESIZABLE);
			if (!m_sdl2_window)
				return false;
			g_WindowMap[m_sdl2_window] = this;
#ifdef __EMSCRIPTEN__
			if (m_sdl_window_width > 0 && m_sdl_window_height > 0)
				SDL_SetWindowSize(m_sdl2_window, m_sdl_window_width, m_sdl_window_height);
#endif
		}

#ifdef __EMSCRIPTEN__
		// Advertise support before SDL makes its first canvas.getContext call.
		EM_ASM({ Module['canvas']['paraBufferedPresent'] = true; });
#endif
		m_gl_context = SDL_GL_CreateContext(m_sdl2_window);
#ifdef __EMSCRIPTEN__
		if (!m_gl_context)
		{
			// Fallback to WebGL 1.0 (OpenGL ES 2.0) with 24-bit depth + 8-bit stencil if WebGL 2.0 is unavailable
			configureGLAttributes(2);
			g_WindowMap.erase(m_sdl2_window);
			SDL_DestroyWindow(m_sdl2_window);
			m_sdl2_window = SDL_CreateWindow("Paracraft", SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED, m_window_width, m_window_height, SDL_WINDOW_OPENGL | SDL_WINDOW_RESIZABLE);
			if (!m_sdl2_window)
				return false;
			g_WindowMap[m_sdl2_window] = this;
			if (m_sdl_window_width > 0 && m_sdl_window_height > 0)
				SDL_SetWindowSize(m_sdl2_window, m_sdl_window_width, m_sdl_window_height);
			m_gl_context = SDL_GL_CreateContext(m_sdl2_window);
		}
#endif
		if (!m_gl_context)
		{
			SDL_LogError(SDL_LOG_CATEGORY_VIDEO, "SDL_GL_CreateContext failed: %s", SDL_GetError());
			return false;
		}

#ifndef __EMSCRIPTEN__
		// The desktop GL loader only exposes core framebuffer functions from GL 3.0.
		if (!gladLoadGLLoader((GLADloadproc)SDL_GL_GetProcAddress) ||
			!glad_glBindFramebuffer || !glad_glGenFramebuffers || !glad_glFramebufferTexture2D)
		{
			const auto* version = glad_glGetString ? glad_glGetString(GL_VERSION) : nullptr;
			SDL_LogError(SDL_LOG_CATEGORY_VIDEO, "Desktop OpenGL framebuffer support unavailable (GL_VERSION=%s). Check the graphics driver.",
				version ? reinterpret_cast<const char*>(version) : "unknown");
			SDL_GL_DeleteContext(m_gl_context);
			m_gl_context = nullptr;
			return false;
		}
#endif
		SDL_GL_SetSwapInterval(1);
		const GLubyte* verStr = glGetString(GL_VERSION);
		if (verStr)
			std::cout << "GL_VERSION=" << verStr << std::endl;
		glClearColor(1.0f, 1.0f, 1.0f, 1.0f);
		glClear(GL_COLOR_BUFFER_BIT);
		return true;
	}

	std::unordered_map<SDL_Window *, RenderWindowSDL2 *> RenderWindowSDL2::g_WindowMap;
	RenderWindowSDL2::RenderWindowSDL2()
		: m_sdl2_window(nullptr), m_gl_context(nullptr), m_mouse_x(0), m_mouse_y(0), m_IsQuit(false), m_bLostFocus(false)
	{
		InitInput();
		InitVirtualKeyMap();
		m_paused = false;
		m_isNumLockEnabled = 2;

		m_window_width = 0;
		m_window_height = 0;
		m_sdl_window_width = 0;
		m_sdl_window_height = 0;
		m_screen_orientation = s_screen_orientation_auto;
		m_screen_rotated = false;
	}

	RenderWindowSDL2::~RenderWindowSDL2()
	{
		Destroy();
	}

	void RenderWindowSDL2::Destroy()
	{
#if defined(__linux__) && !defined(ANDROID) && !defined(__EMSCRIPTEN__)
		if (m_sdl2_window)
		{
			SDL_SetCursor(SDL_GetDefaultCursor());
			SDL_ShowCursor(SDL_ENABLE);
			for (const auto& item : m_cursors)
				SDL_FreeCursor(item.second);
			m_cursors.clear();
			if (m_systemArrow) SDL_FreeCursor(m_systemArrow);
			m_systemArrow = nullptr;
			m_cursorPath.clear();
			m_hotX = m_hotY = m_cursorVisible = -1;
		}
#endif
		if (m_gl_context)
		{
			SDL_GL_DeleteContext(m_gl_context);
			m_gl_context = nullptr;
		}
		if (m_sdl2_window)
		{
			g_WindowMap.erase(m_sdl2_window);
			SDL_DestroyWindow(m_sdl2_window);
			m_sdl2_window = nullptr;
		}
	}

	void RenderWindowSDL2::CheckFocus()
	{
		if (m_bLostFocus)
		{
			SDL_SetWindowInputFocus(m_sdl2_window);
		}
	}

	bool RenderWindowSDL2::ShouldClose() const
	{
		return m_IsQuit;
	}

	void RenderWindowSDL2::SetWindowText(std::string title)
	{
		SDL_SetWindowTitle(m_sdl2_window, title.c_str());
	}

	void RenderWindowSDL2::SetSize(int w, int h)
	{
		m_window_width = w;
		m_window_height = h;
		// SDL_SetWindowSize(m_sdl2_window, m_sdl_window_width, m_sdl_window_height);
	}

#ifdef __EMSCRIPTEN__
	void RenderWindowSDL2::ResizeToBrowserViewport()
	{
		// Match the shell's backing store, including a docked view and a runtime DPR cap.
		const double dpr = EM_ASM_DOUBLE({
			return typeof window.getEffectiveDevicePixelRatio === "function"
				? window.getEffectiveDevicePixelRatio() : (window.devicePixelRatio || 1);
		});
		SetSDLWindowSize(
			EM_ASM_INT({ return Math.ceil(document.documentElement.clientWidth * $0); }, dpr),
			EM_ASM_INT({ return Math.ceil(document.documentElement.clientHeight * $0); }, dpr));
	}
#endif

	void RenderWindowSDL2::SetSDLWindowSize(int width, int height, bool resizeWindow)
	{
		if (width <= 0 || height <= 0)
			return;

		if (CGlobals::GetApp()->IsTouchInputting() && ((CSDL2Application *)(CGlobals::GetApp()))->IsInputing())
		{
			if (m_sdl_window_width > 0 && m_sdl_window_height > 0)
				SDL_SetWindowSize(m_sdl2_window, m_sdl_window_width, m_sdl_window_height);
			return;
		}

		m_sdl_window_width = width;
		m_sdl_window_height = height;

		m_screen_rotated = m_screen_orientation == s_screen_orientation_landscape && m_sdl_window_width < m_sdl_window_height;
		m_screen_rotated = m_screen_rotated || (m_screen_orientation == s_screen_orientation_portrait && m_sdl_window_width > m_sdl_window_height);

		if (m_screen_rotated)
		{
			m_window_width = m_sdl_window_height;
			m_window_height = m_sdl_window_width;
		}
		else
		{
			m_window_width = m_sdl_window_width;
			m_window_height = m_sdl_window_height;
		}
		if (resizeWindow)
		{
			SDL_SetWindowSize(m_sdl2_window, m_sdl_window_width, m_sdl_window_height);
#if defined(__linux__) && !defined(ANDROID) && !defined(__EMSCRIPTEN__)
			// Keep an enlarged X11 window on the same monitor. Wayland owns placement.
			const char* driver = SDL_GetCurrentVideoDriver();
			if (driver && strcmp(driver, "x11") == 0 && !(SDL_GetWindowFlags(m_sdl2_window) &
				(SDL_WINDOW_FULLSCREEN | SDL_WINDOW_MAXIMIZED)))
			{
				SDL_Rect area;
				int left, top;
				const int display = SDL_GetWindowDisplayIndex(m_sdl2_window);
				if (display >= 0 && SDL_GetDisplayUsableBounds(display, &area) == 0)
				{
					SDL_GetWindowPosition(m_sdl2_window, &left, &top);
					if (left + width > area.x + area.w || top + height > area.y + area.h)
						SDL_SetWindowPosition(m_sdl2_window, SDL_WINDOWPOS_CENTERED_DISPLAY(display),
							SDL_WINDOWPOS_CENTERED_DISPLAY(display));
				}
			}
#endif
		}
		OnSize(m_window_width, m_window_height);
	}

	void RenderWindowSDL2::WindowXYToRenderXY(int window_x, int window_y, int &render_x, int &render_y)
	{
		if (m_screen_rotated)
		{
			// 逆时针旋转
			render_x = m_sdl_window_height - 1 - window_y;
			render_y = window_x;
		}
		else
		{
			render_x = window_x;
			render_y = window_y;
		}
	}

#if defined(__linux__) && !defined(ANDROID) && !defined(__EMSCRIPTEN__)
	static SDL_Cursor* LoadColorCursor(const char* path, int x, int y)
	{
		// Never wait for an asset download on the input thread.
		CParaFile file;
		if (!file.OpenAssetFile(path, false) || file.getSize() < 18)
			return nullptr;
		const auto* bytes = reinterpret_cast<const unsigned char*>(file.getBuffer());
		int width = 0, height = 0;
		std::vector<unsigned char> rgba;
		ParaImage image;
		unsigned char* pixels;
		if (DecodeCursorTga(bytes, file.getSize(), rgba, width, height))
			pixels = rgba.data();
		else
		{
			if (!image.initWithImageData(bytes, file.getSize()) ||
				image.getRenderFormat() != PixelFormat::A8R8G8B8)
				return nullptr;
			width = static_cast<int>(image.getWidth());
			height = static_cast<int>(image.getHeight());
			if (width < 1 || height < 1 || width > 256 || height > 256 ||
				image.getDataLen() < width * height * 4)
				return nullptr;
			pixels = image.getData();
		}
		auto* surface = SDL_CreateRGBSurfaceWithFormatFrom(pixels, width, height, 32, width * 4, SDL_PIXELFORMAT_RGBA32);
		if (!surface) return nullptr;
		auto* cursor = SDL_CreateColorCursor(surface, std::clamp(x, 0, width - 1), std::clamp(y, 0, height - 1));
		SDL_FreeSurface(surface);
		return cursor;
	}

	void RenderWindowSDL2::UpdateCursor()
	{
		auto* gui = CGUIRoot::GetInstance();
		auto* mouse = gui ? gui->GetMouse() : nullptr;
		if (!mouse || SDL_GetMouseFocus() != m_sdl2_window) return;
		const int visible = mouse->IsCursorVisible() && !mouse->IsLocked() ? SDL_ENABLE : SDL_DISABLE;
		if (visible != m_cursorVisible)
		{
			SDL_ShowCursor(visible);
			m_cursorVisible = visible;
		}
		if (!visible) return;
		int x = 0, y = 0;
		const char* path = "";
		if (!gui->GetUseSystemCursor())
		{
			path = mouse->GetCursorFile(&x, &y);
			if (!*path) path = gui->GetCursor(&x, &y).c_str();
		}
		if (m_hotX == x && m_hotY == y && m_cursorPath == path) return;
		m_cursorPath = path;
		m_hotX = x;
		m_hotY = y;
		// On X11 without a window manager, the inherited default may be an X.
		SDL_Cursor* cursor = nullptr;
		if (*path)
		{
			const auto key = m_cursorPath + "|" + std::to_string(x) + "|" + std::to_string(y);
			const auto it = m_cursors.find(key);
			if (it != m_cursors.end())
				cursor = it->second;
			else if (auto* loaded = LoadColorCursor(path, x, y))
			{
				if (m_cursors.size() >= 16)
				{
					auto victim = m_cursors.begin();
					SDL_FreeCursor(victim->second);
					m_cursors.erase(victim);
				}
				m_cursors.emplace(key, loaded);
				cursor = loaded;
			}
		}
		if (!cursor)
		{
			if (!m_systemArrow) m_systemArrow = SDL_CreateSystemCursor(SDL_SYSTEM_CURSOR_ARROW);
			cursor = m_systemArrow ? m_systemArrow : SDL_GetDefaultCursor();
		}
		SDL_SetCursor(cursor);
	}
#endif

	void RenderWindowSDL2::PollEvents()
	{
#if defined(__linux__) && !defined(ANDROID) && !defined(__EMSCRIPTEN__)
		if (CGlobals::GetApp() && CGlobals::GetApp()->GetAppState() == PEAppState_Ready)
			UpdateCursor();
#endif
		SDL_Event sdl_event;
#ifdef __EMSCRIPTEN__
		static bool is_wps_office_app = JS::IsWpsOfficeApp() == 1;
#else 
		static bool is_wps_office_app = false;
		bool bShouldAcceptText = false;
		bool bShouldEnableIME = false;
		if (CGlobals::GetApp() && CGlobals::GetApp()->GetAppState() == PEAppState_Ready && CGUIRoot::GetInstance())
		{
			if (auto* pFocus = CGUIRoot::GetInstance()->GetUIKeyFocus())
			{
				if (pFocus->GetVisibleRecursive())
				{
					bShouldAcceptText = true;
					bShouldEnableIME = pFocus->IsInputMethodEnabled();
					if (bShouldEnableIME)
					{
						QPoint pt = pFocus->GetCompositionPoint();
						SDL_Rect imeRect = { pt.x(), pt.y(), 1, 20 };
						SDL_SetTextInputRect(&imeRect);
					}
				}
			}
		}
		if (bShouldEnableIME)
		{
			if (!SDL_IsTextInputActive())
				SDL_StartTextInput();
		}
		else
		{
			if (SDL_IsTextInputActive())
				SDL_StopTextInput();
		}
#endif
#if defined(__linux__) && !defined(ANDROID) && !defined(__EMSCRIPTEN__)
		bool closeNotified = false;
#endif
		while (SDL_PollEvent(&sdl_event))
		{
#if defined(__linux__) && !defined(ANDROID) && !defined(__EMSCRIPTEN__)
			if (sdl_event.type == SDL_KEYDOWN || sdl_event.type == SDL_KEYUP)
				m_isNumLockEnabled = (sdl_event.key.keysym.mod & KMOD_NUM) != 0;
#endif
#if defined(__linux__) && !defined(ANDROID) && !defined(__EMSCRIPTEN__)
			if (sdl_event.type == SDL_QUIT || (sdl_event.type == SDL_WINDOWEVENT &&
				sdl_event.window.event == SDL_WINDOWEVENT_CLOSE && m_sdl2_window &&
				sdl_event.window.windowID == SDL_GetWindowID(m_sdl2_window)))
			{
				auto* app = CGlobals::GetApp();
				if (LinuxCloseRequested(!app || app->IsWindowClosingAllowed(), closeNotified, [] {
					if (auto* center = CGlobals::GetEventsCenter())
					{
						SystemEvent event(SystemEvent::SYS_WM_CLOSE, "msg={type=\"WM_CLOSE\"};");
						center->FireEvent(event);
					}
				}))
				{
					m_IsQuit = true;
					return;
				}
				continue;
			}
#else
			if (sdl_event.type == SDL_QUIT)
			{
				m_IsQuit = true;
				return;
			}
#endif
			else if (m_paused)
			{
				continue;
			}
			else if (sdl_event.type == SDL_WINDOWEVENT)
			{
				switch (sdl_event.window.event)
				{
				case SDL_WINDOWEVENT_SIZE_CHANGED:
#ifdef __EMSCRIPTEN__
					if (((IParaWebXR *)CGlobals::GetViewportManager()->GetChildAttributeObject("WebXR"))->GetIsXR()) {
						Vector4 leftView = ((IParaWebXR *)CGlobals::GetViewportManager()->GetChildAttributeObject("WebXR"))->m_webXRLeftView;
						SetSDLWindowSize(leftView[2] * 2, leftView[3]);
						return;
					}
					else
					{
						ResizeToBrowserViewport();
					}
#elif defined(__linux__) && !defined(ANDROID)
					{
						// A drag can queue several sizes. Accept the latest one without
						// requesting a resize back from the X11/Wayland compositor.
						int width = 0, height = 0;
						SDL_GetWindowSize(m_sdl2_window, &width, &height);
						if (width != m_sdl_window_width || height != m_sdl_window_height)
							SetSDLWindowSize(width, height, false);
					}
#else
					SetSDLWindowSize(sdl_event.window.data1, sdl_event.window.data2);
#endif
					break;
				case SDL_WINDOWEVENT_FOCUS_LOST:
					m_bLostFocus = true;
					break;
				case SDL_WINDOWEVENT_FOCUS_GAINED:
					m_bLostFocus = false;
					break;
				default:
					break;
				}
			}
			else if (sdl_event.type == SDL_MOUSEMOTION)
			{
#ifdef SDL_TOUCH_MOUSEID
				if (sdl_event.motion.which == SDL_TOUCH_MOUSEID)
					continue;
#endif
				m_mouse_x = sdl_event.motion.x;
				m_mouse_y = sdl_event.motion.y;
				WindowXYToRenderXY(m_mouse_x, m_mouse_y, m_mouse_x, m_mouse_y);
				OnMouseMove(m_mouse_x, m_mouse_y);
			}
			else if (sdl_event.type == SDL_MOUSEBUTTONDOWN)
			{
#ifdef SDL_TOUCH_MOUSEID
				if (sdl_event.button.which == SDL_TOUCH_MOUSEID)
					continue;
#endif
				// SetTouchInputting(false);
				m_mouse_x = sdl_event.button.x;
				m_mouse_y = sdl_event.button.y;
				WindowXYToRenderXY(m_mouse_x, m_mouse_y, m_mouse_x, m_mouse_y);
				if (sdl_event.button.button == SDL_BUTTON_LEFT)
				{
					m_MouseState[(uint32_t)EMouseButton::LEFT] = EKeyState::PRESS;
					OnMouseButton(EMouseButton::LEFT, EKeyState::PRESS, m_mouse_x, m_mouse_y);
				}
				else if (sdl_event.button.button == SDL_BUTTON_RIGHT)
				{
					m_MouseState[(uint32_t)EMouseButton::RIGHT] = EKeyState::PRESS;
					OnMouseButton(EMouseButton::RIGHT, EKeyState::PRESS, m_mouse_x, m_mouse_y);
				}
				else if (sdl_event.button.button == SDL_BUTTON_MIDDLE)
				{
					m_MouseState[(uint32_t)EMouseButton::MIDDLE] = EKeyState::PRESS;
					OnMouseButton(EMouseButton::MIDDLE, EKeyState::PRESS, m_mouse_x, m_mouse_y);
				}
				CheckFocus();
			}
			else if (sdl_event.type == SDL_MOUSEBUTTONUP)
			{
#ifdef SDL_TOUCH_MOUSEID
				if (sdl_event.button.which == SDL_TOUCH_MOUSEID)
					continue;
#endif
				m_mouse_x = sdl_event.button.x;
				m_mouse_y = sdl_event.button.y;
				WindowXYToRenderXY(m_mouse_x, m_mouse_y, m_mouse_x, m_mouse_y);
				if (sdl_event.button.button == SDL_BUTTON_LEFT)
				{
					m_MouseState[(uint32_t)EMouseButton::LEFT] = EKeyState::RELEASE;
					OnMouseButton(EMouseButton::LEFT, EKeyState::RELEASE, m_mouse_x, m_mouse_y);
				}
				else if (sdl_event.button.button == SDL_BUTTON_RIGHT)
				{
					m_MouseState[(uint32_t)EMouseButton::RIGHT] = EKeyState::RELEASE;
					OnMouseButton(EMouseButton::RIGHT, EKeyState::RELEASE, m_mouse_x, m_mouse_y);
				}
				else if (sdl_event.button.button == SDL_BUTTON_MIDDLE)
				{
					m_MouseState[(uint32_t)EMouseButton::MIDDLE] = EKeyState::RELEASE;
					OnMouseButton(EMouseButton::MIDDLE, EKeyState::RELEASE, m_mouse_x, m_mouse_y);
				}
				CheckFocus();
			}
			else if (sdl_event.type == SDL_MOUSEWHEEL)
			{
				float x = static_cast<float>(sdl_event.wheel.x);
				float y = static_cast<float>(sdl_event.wheel.y);
#if SDL_VERSION_ATLEAST(2, 0, 18)
				// A binary built with newer headers can be deployed with an older SDL.
				static const bool preciseWheel = []() {
					SDL_version version;
					SDL_GetVersion(&version);
					return SDL_VERSIONNUM(version.major, version.minor, version.patch) >= SDL_VERSIONNUM(2, 0, 18);
				}();
				if (preciseWheel)
				{
					x = sdl_event.wheel.preciseX;
					y = sdl_event.wheel.preciseY;
				}
#endif
				if (int dx = static_cast<int>(x * 120))
					OnMouseWheel(m_mouse_x, m_mouse_y, -dx, true);
				if (y != 0)
					OnMouseWheel(m_mouse_x, m_mouse_y, y * 120);
			}
			else if (sdl_event.type == SDL_KEYDOWN && !is_wps_office_app)
			{
				EKeyState state = EKeyState::PRESS;
				DWORD msgKey = (DWORD)sdl_event.key.keysym.sym;
				auto key = SDL2VirtualKeyToParaVK(msgKey);
				if (key != EVirtualKey::KEY_UNKNOWN)
					m_KeyState[(uint32_t)key] = state;
				OnKey(key, state, sdl_event.key.keysym.scancode);
				// The browser also delivers printable keypad keys through SDL_TEXTINPUT.
#ifndef __EMSCRIPTEN__
				if (bShouldAcceptText && !bShouldEnableIME && (sdl_event.key.keysym.mod & (KMOD_CTRL | KMOD_GUI | KMOD_ALT)) == 0)
				{
					const int c = GetKeyChar(msgKey);
					if (c >= 0)
					{
						OnChar(c);
					}
					else if (msgKey >= 32 && msgKey <= 126)
					{
						char ascii = (char)msgKey;
						const bool bShift = (sdl_event.key.keysym.mod & KMOD_SHIFT) != 0;
						const bool bCaps = (sdl_event.key.keysym.mod & KMOD_CAPS) != 0;
						if (ascii >= 'a' && ascii <= 'z')
						{
							if (bShift != bCaps)
								ascii = (char)(ascii - 'a' + 'A');
						}
						else if (bShift)
						{
							switch (ascii)
							{
							case '1': ascii = '!'; break;
							case '2': ascii = '@'; break;
							case '3': ascii = '#'; break;
							case '4': ascii = '$'; break;
							case '5': ascii = '%'; break;
							case '6': ascii = '^'; break;
							case '7': ascii = '&'; break;
							case '8': ascii = '*'; break;
							case '9': ascii = '('; break;
							case '0': ascii = ')'; break;
							case '-': ascii = '_'; break;
							case '=': ascii = '+'; break;
							case '[': ascii = '{'; break;
							case ']': ascii = '}'; break;
							case '\\': ascii = '|'; break;
							case ';': ascii = ':'; break;
							case '\'': ascii = '"'; break;
							case ',': ascii = '<'; break;
							case '.': ascii = '>'; break;
							case '/': ascii = '?'; break;
							case '`': ascii = '~'; break;
							default: break;
							}
						}
						OnChar((unsigned int)(unsigned char)ascii);
					}
				}
#endif
			}
			else if (sdl_event.type == SDL_KEYUP && !is_wps_office_app)
			{
#ifdef __EMSCRIPTEN__
				if (sdl_event.key.keysym.sym == SDLK_NUMLOCKCLEAR || m_isNumLockEnabled == 2)
				{
					if (JS::GetOperatingSystem() != "mac")
					{
						m_isNumLockEnabled = EM_ASM_INT({ return window.isNumLockEnabled; });
					}
				}
#endif
				EKeyState state = EKeyState::RELEASE;
				DWORD msgKey = (DWORD)sdl_event.key.keysym.sym;
				auto key = SDL2VirtualKeyToParaVK(msgKey);
				if (key != EVirtualKey::KEY_UNKNOWN)
					m_KeyState[(uint32_t)key] = state;
				OnKey(key, state, sdl_event.key.keysym.scancode);
			}
			else if (sdl_event.type == SDL_TEXTINPUT)
			{
#ifndef __EMSCRIPTEN__
				if (bShouldAcceptText)
#endif
				{
					OnChar(sdl_event.text.text);
				}
			}
			else if (sdl_event.type == SDL_DROPFILE)
			{
				if (sdl_event.drop.file)
				{
					OnDropFiles(sdl_event.drop.file);
					SDL_free(sdl_event.drop.file);
				}
			}
			else if (sdl_event.type == SDL_FINGERDOWN)
			{
				// SetTouchInputting(true);
				int mouse_x = sdl_event.tfinger.x * m_sdl_window_width;
				int mouse_y = sdl_event.tfinger.y * m_sdl_window_height;
				WindowXYToRenderXY(mouse_x, mouse_y, mouse_x, mouse_y);
				OnTouch(EH_TOUCH, TouchEvent::TouchEvent_POINTER_DOWN, sdl_event.tfinger.fingerId, mouse_x, mouse_y, sdl_event.tfinger.timestamp);
				// std::cout << "Finger Down: id=" << sdl_event.tfinger.fingerId << ", x=" << sdl_event.tfinger.x << ", y=" << sdl_event.tfinger.y << ", timestamp=" << sdl_event.tfinger.timestamp << std::endl;
			}
			else if (sdl_event.type == SDL_FINGERMOTION)
			{
				int mouse_x = sdl_event.tfinger.x * m_sdl_window_width;
				int mouse_y = sdl_event.tfinger.y * m_sdl_window_height;
				WindowXYToRenderXY(mouse_x, mouse_y, mouse_x, mouse_y);
				OnTouch(EH_TOUCH, TouchEvent::TouchEvent_POINTER_UPDATE, sdl_event.tfinger.fingerId, mouse_x, mouse_y, sdl_event.tfinger.timestamp);
				// std::cout << "Finger Motion: id=" << sdl_event.tfinger.fingerId << ", x=" << sdl_event.tfinger.x << ", y=" << sdl_event.tfinger.y << ", timestamp=" << sdl_event.tfinger.timestamp << std::endl;
			}
			else if (sdl_event.type == SDL_FINGERUP)
			{
				int mouse_x = sdl_event.tfinger.x * m_sdl_window_width;
				int mouse_y = sdl_event.tfinger.y * m_sdl_window_height;
				WindowXYToRenderXY(mouse_x, mouse_y, mouse_x, mouse_y);
				OnTouch(EH_TOUCH, TouchEvent::TouchEvent_POINTER_UP, sdl_event.tfinger.fingerId, mouse_x, mouse_y, sdl_event.tfinger.timestamp);
				// std::cout << "Finger Up: id=" << sdl_event.tfinger.fingerId << ", x=" << sdl_event.tfinger.x << ", y=" << sdl_event.tfinger.y << ", timestamp=" << sdl_event.tfinger.timestamp << std::endl;
			}
		}
	}

	bool RenderWindowSDL2::GetMonitorSize(int& width, int& height) const
	{
		if (!m_sdl2_window) return false;
		SDL_DisplayMode mode;
		int index = SDL_GetWindowDisplayIndex(m_sdl2_window);
		if (index < 0 || SDL_GetCurrentDisplayMode(index, &mode) != 0) return false;
		width = mode.w;
		height = mode.h;
		return width > 0 && height > 0;
	}

	intptr_t RenderWindowSDL2::GetNativeHandle() const
	{
		return (intptr_t)m_sdl2_window;
	}

	unsigned int RenderWindowSDL2::GetWidth() const
	{
		return m_window_width;
	}

	unsigned int RenderWindowSDL2::GetHeight() const
	{
		return m_window_height;
	}

	bool RenderWindowSDL2::IsWindowed() const
	{
		return m_Windowed;
	}

	EKeyState RenderWindowSDL2::GetMouseButtonState(EMouseButton button)
	{
		assert(button != EMouseButton::COUNT);
		return m_MouseState[(unsigned int)button];
	}

	EKeyState RenderWindowSDL2::GetKeyState(EVirtualKey key)
	{
		assert(key != EVirtualKey::COUNT && key != EVirtualKey::KEY_UNKNOWN);
		return m_KeyState[(uint32_t)key];
	}

	CVector2 RenderWindowSDL2::GetMousePos()
	{
		return m_MousePos;
	}

	void RenderWindowSDL2::ProcessInput()
	{
	}

	void RenderWindowSDL2::InitInput()
	{
		// Init mouse state
		for (uint32_t i = 0; i < (uint32_t)EMouseButton::COUNT; i++)
		{
			m_MouseState[i] = EKeyState::RELEASE;
		}
		// Init key state
		for (uint32_t i = 0; i < (uint32_t)EVirtualKey::COUNT; i++)
		{
			m_KeyState[i] = EKeyState::RELEASE;
		}
	}
} // end namespace
