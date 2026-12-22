#if defined(__linux__) && !defined(ANDROID) && !defined(__EMSCRIPTEN__)
#include "ParaEngine.h"
#include "WebView.h"
#include "Globals.h"
#include "IParaEngineApp.h"
#include "Framework/Interface/Render/IRenderWindow.h"
#include <SDL2/SDL.h>
#include <SDL2/SDL_syswm.h>
#include "NPLRuntime.h"
#include "NPLTable.h"
#include "NPLHelper.h"
#include "INPLRuntimeState.h"
#include "json/json.h"
#include <fstream>

namespace ParaEngine
{
namespace
{
	// The desktop client can run without GTK or a browser. Resolve the GTK 3
	// ABI only on first use. Keep its module loaded for GLib's process-wide types.
	struct GtkWidget;
	struct GdkWindow;
	struct GdkDisplay;
	struct WebKitWebView;
	struct WebKitWebContext;
	struct GtkApi
	{
		int (*gtk_init_check)(int*, char***);
		void (*gtk_disable_setlocale)();
		GtkWidget* (*gtk_window_new)(int);
		void (*gtk_container_add)(void*, GtkWidget*);
		void (*gtk_widget_realize)(GtkWidget*);
		GdkWindow* (*gtk_widget_get_window)(GtkWidget*);
		void (*gtk_widget_show_all)(GtkWidget*);
		void (*gtk_widget_hide)(GtkWidget*);
		void (*gtk_widget_destroy)(GtkWidget*);
		void (*gtk_widget_set_opacity)(GtkWidget*, double);
		void (*gtk_window_resize)(void*, int, int);
		GdkDisplay* (*gdk_display_get_default)();
		size_t (*gdk_x11_display_get_type)();
		int (*g_type_check_instance_is_a)(void*, size_t);
		GdkWindow* (*gdk_x11_window_foreign_new_for_display)(GdkDisplay*, unsigned long);
		void (*gdk_window_reparent)(GdkWindow*, GdkWindow*, int, int);
		void (*gdk_window_move_resize)(GdkWindow*, int, int, int, int);
		void (*gdk_window_raise)(GdkWindow*);
		void (*g_object_unref)(void*);
		int (*g_main_context_iteration)(void*, int);
		GtkWidget* (*webkit_web_view_new)();
		void (*webkit_web_view_load_uri)(WebKitWebView*, const char*);
		void (*webkit_web_view_reload)(WebKitWebView*);
		WebKitWebContext* (*webkit_web_view_get_context)(WebKitWebView*);
		void (*webkit_web_context_clear_cache)(WebKitWebContext*);
		const char* (*webkit_web_view_get_uri)(WebKitWebView*);
		void* (*webkit_web_view_get_user_content_manager)(WebKitWebView*);
		int (*webkit_user_content_manager_register_script_message_handler)(void*, const char*);
		void (*webkit_user_content_manager_unregister_script_message_handler)(void*, const char*);
		void* (*webkit_user_script_new)(const char*, int, int, const char* const*, const char* const*);
		void (*webkit_user_script_unref)(void*);
		void (*webkit_user_content_manager_add_script)(void*, void*);
		void* (*webkit_javascript_result_get_js_value)(void*);
		int (*jsc_value_is_string)(void*);
		char* (*jsc_value_to_string)(void*);
		void (*webkit_web_view_evaluate_javascript)(WebKitWebView*, const char*, ptrdiff_t,
			const char*, const char*, void*, void*, void*);
		void (*webkit_web_view_run_javascript)(WebKitWebView*, const char*, void*, void*, void*);
		unsigned long (*g_signal_connect_data)(void*, const char*, void (*)(), void*, void*, int);
		void (*g_signal_handler_disconnect)(void*, unsigned long);
		void (*g_free)(void*);

		bool Load()
		{
			void* library = SDL_LoadObject("libwebkit2gtk-4.1.so.0");
			if (!library)
				library = SDL_LoadObject("libwebkit2gtk-4.0.so.37");
			if (!library)
			{
				SDL_LogWarn(SDL_LOG_CATEGORY_APPLICATION, "Linux WebView unavailable: %s", SDL_GetError());
				return false;
			}
#define BIND(name) do { \
			name = reinterpret_cast<decltype(name)>(SDL_LoadFunction(library, #name)); \
			if (!name) { SDL_LogWarn(SDL_LOG_CATEGORY_APPLICATION, "Missing GTK symbol %s", #name); return false; } \
		} while (false)
			BIND(gtk_init_check);
			BIND(gtk_disable_setlocale);
			BIND(gtk_window_new);
			BIND(gtk_container_add);
			BIND(gtk_widget_realize);
			BIND(gtk_widget_get_window);
			BIND(gtk_widget_show_all);
			BIND(gtk_widget_hide);
			BIND(gtk_widget_destroy);
			BIND(gtk_widget_set_opacity);
			BIND(gtk_window_resize);
			BIND(gdk_display_get_default);
			BIND(gdk_x11_display_get_type);
			BIND(g_type_check_instance_is_a);
			BIND(gdk_x11_window_foreign_new_for_display);
			BIND(gdk_window_reparent);
			BIND(gdk_window_move_resize);
			BIND(gdk_window_raise);
			BIND(g_object_unref);
			BIND(g_main_context_iteration);
			BIND(webkit_web_view_new);
			BIND(webkit_web_view_load_uri);
			BIND(webkit_web_view_reload);
			BIND(webkit_web_view_get_context);
			BIND(webkit_web_context_clear_cache);
			BIND(webkit_web_view_get_uri);
			BIND(webkit_web_view_get_user_content_manager);
			BIND(webkit_user_content_manager_register_script_message_handler);
			BIND(webkit_user_content_manager_unregister_script_message_handler);
			BIND(webkit_user_script_new);
			BIND(webkit_user_script_unref);
			BIND(webkit_user_content_manager_add_script);
			BIND(webkit_javascript_result_get_js_value);
			BIND(jsc_value_is_string);
			BIND(jsc_value_to_string);
			// Kylin V10 has WebKitGTK 2.28. Its GTK 3 API predates evaluate_javascript.
			webkit_web_view_evaluate_javascript = reinterpret_cast<decltype(webkit_web_view_evaluate_javascript)>(
				SDL_LoadFunction(library, "webkit_web_view_evaluate_javascript"));
			if (!webkit_web_view_evaluate_javascript)
				BIND(webkit_web_view_run_javascript);
			BIND(g_signal_connect_data);
			BIND(g_signal_handler_disconnect);
			BIND(g_free);
#undef BIND
			gtk_disable_setlocale();
			return gtk_init_check(nullptr, nullptr) &&
				g_type_check_instance_is_a(gdk_display_get_default(), gdk_x11_display_get_type());
		}
	};
	GtkApi gtk{};
	SDL_threadID uiThread = 0;
	bool initialized = false;

	class LinuxWebView final : public IParaWebView
	{
	public:
		LinuxWebView(GdkWindow* parent, int x, int y, int w, int h)
			: parent(parent), x(x), y(y), width(w), height(h) {}
		~LinuxWebView() override
		{
			if (listener)
			{
				gtk.g_signal_handler_disconnect(manager, listener);
				gtk.webkit_user_content_manager_unregister_script_message_handler(manager, "paracraft");
			}
			if (window)
				gtk.gtk_widget_destroy(window);
			gtk.g_object_unref(parent);
		}

		void loadUrl(const std::string& url, bool clean) override
		{
			// Do not expose local files or a scripting channel to arbitrary web pages.
			if (url.compare(0, 7, "http://") && url.compare(0, 8, "https://") && url != "about:blank")
				return;
			if (!window)
			{
				window = gtk.gtk_window_new(1); // GTK_WINDOW_POPUP, child of the SDL X11 window.
				GtkWidget* widget = gtk.webkit_web_view_new();
				view = reinterpret_cast<WebKitWebView*>(widget);
				if (!origin.empty()) InstallBridge();
				gtk.gtk_container_add(window, widget);
				gtk.gtk_widget_realize(window);
				child = gtk.gtk_widget_get_window(window);
				gtk.gdk_window_reparent(child, parent, x, y);
				setAlpha(alpha);
				updateGeometry();
			}
			if (clean)
				gtk.webkit_web_context_clear_cache(gtk.webkit_web_view_get_context(view));
			gtk.webkit_web_view_load_uri(view, url.c_str());
		}
		void setAlpha(float a) override
		{
			alpha = a;
			if (window) gtk.gtk_widget_set_opacity(window, a);
		}
		void setVisible(bool show) override { visible = show; updateGeometry(); }
		void move(int left, int top) override { x = left; y = top; updateGeometry(); }
		void resize(int w, int h) override { width = w; height = h; updateGeometry(); }
		void Refresh() override { if (view) gtk.webkit_web_view_reload(view); }
		void bringToTop() override { if (child) gtk.gdk_window_raise(child); }
		void SetHideViewWhenClickBack(bool) override {}
		void SetIgnoreCloseWhenClickBack(bool) override {}
		void SetCloseWhenClickBackground(bool) override {}
		void hideCloseButton(bool) override {}
		void addCloseListener(onCloseFunc) override {}
		ATTRIBUTE_METHOD1(LinuxWebView, Configure_s, const char*) { cls->Configure(p1); return S_OK; }
		ATTRIBUTE_METHOD1(LinuxWebView, GetBridge_s, const char**)
		{
			*p1 = !cls->view || (cls->listener && cls->TrustedPage()) ? cls->bridgeId.c_str() : "";
			return S_OK;
		}
		int InstallFields(CAttributeClass* fields, bool overrideFields) override
		{
			IParaWebView::InstallFields(fields, overrideFields);
			fields->AddField("LinuxBridge", FieldType_String, (void*)Configure_s, (void*)GetBridge_s,
				nullptr, nullptr, overrideFields);
			return S_OK;
		}

		void activate(const std::string& file, const std::string& msg) override
		{
			if (!listener || !TrustedPage() || file.size() > 256 || msg.size() > 65536) return;
			// Quote the JSON text itself. Page arguments never become executable source.
			const std::string js = "if (location.origin===" + Quote(origin) +
				" && window.NPL && typeof window.NPL.receive==='function')"
				"window.NPL.receive(" + Quote(file) + ", JSON.parse(" + Quote(msg) + "));";
			if (gtk.webkit_web_view_evaluate_javascript)
				gtk.webkit_web_view_evaluate_javascript(view, js.c_str(), js.size(), nullptr, nullptr, nullptr, nullptr, nullptr);
			else
				gtk.webkit_web_view_run_javascript(view, js.c_str(), nullptr, nullptr, nullptr);
		}

	private:
		static std::string Quote(const std::string& text)
		{
			return Json::FastWriter().write(Json::Value(text));
		}

		// Explicit opt-in before loading a page. Only allow cleartext for local content.
		void Configure(const char* options)
		{
			if (window || !bridgeId.empty() || !options) return;
			std::string config(options);
			const auto split = config.find('|');
			if (!split || split > 20 || config.find_first_not_of("0123456789") != split) return;
			const auto host = config.substr(split + 1);
			const bool local = host == "http://127.0.0.1" || host.compare(0, 17, "http://127.0.0.1:") == 0;
			if ((!local && host.compare(0, 8, "https://")) || host.size() <= 8 || host.size() > 320 ||
				host.find_first_not_of("abcdefghijklmnopqrstuvwxyz0123456789.-:", host.find("://") + 3) != std::string::npos)
				return;
			// A handler is visible to subframes too. Only the injected top-frame
			// closure gets the capability, and only for the configured origin.
			unsigned char random[16];
			if (!std::ifstream("/dev/urandom", std::ios::binary).read(reinterpret_cast<char*>(random), sizeof random)) return;
			for (unsigned char b : random)
			{
				capability += "0123456789abcdef"[b >> 4];
				capability += "0123456789abcdef"[b & 15];
			}
			bridgeId = config.substr(0, split);
			origin = host;
		}

		bool TrustedPage() const
		{
			const char* url = gtk.webkit_web_view_get_uri(view);
			if (!url || origin.empty()) return false;
			std::string uri(url);
			return uri.substr(0, uri.find_first_of("/?#", origin.find("://") + 3)) == origin;
		}

		static void OnMessage(void*, void* result, LinuxWebView* self)
		{
			if (!self->listener || !self->TrustedPage()) return;
			auto value = gtk.webkit_javascript_result_get_js_value(result);
			if (!value || !gtk.jsc_value_is_string(value)) return;
			char* raw = gtk.jsc_value_to_string(value);
			if (!raw) return;
			const size_t length = strnlen(raw, 65537);
			if (length <= 65536 && length > self->capability.size() &&
				!memcmp(raw, self->capability.data(), self->capability.size()))
			{
				auto main = NPL::CNPLRuntime::GetInstance()->GetMainRuntimeState();
				if (main)
				{
					NPL::NPLObjectProxy event;
					event["bridge"] = self->bridgeId;
					event["json"] = std::string(raw + self->capability.size());
					std::string reply;
					NPL::NPLHelper::NPLTableToString("msg", event, reply);
					main->Activate_async("script/ide/System/os/WebView.lua", reply.c_str(), (int)reply.size());
				}
			}
			gtk.g_free(raw);
		}

		void InstallBridge()
		{
			manager = gtk.webkit_web_view_get_user_content_manager(view);
			listener = gtk.g_signal_connect_data(manager, "script-message-received::paracraft",
				reinterpret_cast<void (*)()>(OnMessage), this, nullptr, 0);
			if (!listener || !gtk.webkit_user_content_manager_register_script_message_handler(manager, "paracraft"))
			{
				if (listener) gtk.g_signal_handler_disconnect(manager, listener);
				listener = 0;
				bridgeId.clear();
				return;
			}
			const std::string js = "(()=>{if(window!==top||location.origin!==" + Quote(origin) + ")return;"
				"const h=window.webkit.messageHandlers.paracraft,post=h.postMessage.bind(h),encode=JSON.stringify,"
				"handlers=Object.create(null),prefix=" + Quote(capability) + ";"
				"const activate=(filename,msg)=>{if(typeof filename!=='string'||filename.length>256)return false;"
				"const json=encode({filename,msg});if(json.length+prefix.length>65536)return false;"
				"post(prefix+json);return true;};"
				"window.NPL={activate,this:(cb,p)=>{if(p&&typeof cb==='function')handlers[p.filename]=cb;},"
				"receive:(f,m)=>{if(handlers[f])handlers[f](m);}};"
				"window.paracraftLinuxActivate=activate;})();";
			// WEBKIT_USER_CONTENT_INJECT_TOP_FRAME, WEBKIT_USER_SCRIPT_INJECT_AT_DOCUMENT_START
			auto script = gtk.webkit_user_script_new(js.c_str(), 1, 0, nullptr, nullptr);
			gtk.webkit_user_content_manager_add_script(manager, script);
			gtk.webkit_user_script_unref(script);
		}

		std::string origin, bridgeId, capability;
		void* manager = nullptr;
		unsigned long listener = 0;
		void updateGeometry()
		{
			if (!window) return;
			if (!visible || width <= 0 || height <= 0)
			{
				gtk.gtk_widget_hide(window);
				return;
			}
			gtk.gtk_window_resize(window, width, height);
			gtk.gtk_widget_show_all(window);
			gtk.gdk_window_move_resize(child, x, y, width, height);
		}

		GdkWindow* parent;
		GdkWindow* child = nullptr;
		GtkWidget* window = nullptr;
		WebKitWebView* view = nullptr;
		int x, y, width, height;
		float alpha = 1;
		bool visible = true;
	};
}

void PumpLinuxWebViews()
{
	if (!uiThread) uiThread = SDL_ThreadID();
	if (!initialized) return;
	// Bound event processing even if the page continuously schedules more work.
	for (int i = 0; i < 8 && gtk.g_main_context_iteration(nullptr, 0); ++i) {}
}

IParaWebView* IParaWebView::createWebView(int x, int y, int w, int h)
{
#ifdef SDL_VIDEO_DRIVER_X11
	if (uiThread != SDL_ThreadID() || !CGlobals::GetApp()) return nullptr;
	auto render = CGlobals::GetApp()->GetRenderWindow();
	if (!render || !render->GetNativeHandle()) return nullptr;
	SDL_SysWMinfo info{};
	SDL_VERSION(&info.version);
	if (!SDL_GetWindowWMInfo(reinterpret_cast<SDL_Window*>(render->GetNativeHandle()), &info)
		|| info.subsystem != SDL_SYSWM_X11) return nullptr;
	static const bool available = gtk.Load();
	if (!available) return nullptr;
	initialized = true;
	auto parent = gtk.gdk_x11_window_foreign_new_for_display(gtk.gdk_display_get_default(), info.info.x11.window);
	if (parent) return new LinuxWebView(parent, x, y, w, h);
#endif
	return nullptr;
}

IParaWebView* IParaWebView::createSubViewView(int x, int y, int w, int h)
{
	return createWebView(x, y, w, h);
}
}
#endif
