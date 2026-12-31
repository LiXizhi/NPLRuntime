#include "ParaEngine.h"
#ifndef __EMSCRIPTEN__
#include <glad/glad.h>
#endif
#include "RenderContextSDL2.h"
#include "RenderWindowSDL2.h"
#ifdef __EMSCRIPTEN__
#include "emscripten.h"
#include "ViewportManager.h"
#include "Globals.h"
#include "IParaWebXR.h"
#endif
#if defined(__linux__) && !defined(ANDROID) && !defined(__EMSCRIPTEN__)
#include "LinuxDesktop.h"
#include "Core/FrameStageTrace.h"
#include <chrono>
#include <cstdlib>
#include <thread>
#endif
#ifdef PARA_VULKAN_BLOCK_TRACING
#include "VulkanBlockTracer.h"
#endif
#include "RenderSystem/rhi_core/RHIBackendRegistry.h"
#ifdef PARA_RHI_HAS_WEBGPU
#include "RenderSystem/webgpu/RenderContextWebGPU.h"
#endif

namespace ParaEngine
{
	IRenderContext* CreateRenderContextSDL2()
	{
		return new RenderContextSDL2();
	}

	namespace
	{
		struct SDLBackendAutoRegistrar
		{
			SDLBackendAutoRegistrar()
			{
#ifdef PARA_RHI_HAS_WEBGPU
#ifdef __EMSCRIPTEN__
				RHIBackendRegistry::GetInstance().RegisterBackend(ERHIBackend::WebGPU, "WebGPU", &CreateRenderContextWebGPU, 100);
#else
				RHIBackendRegistry::GetInstance().RegisterBackend(ERHIBackend::WebGPU, "WebGPU", &CreateRenderContextWebGPU, 60);
#endif
#endif
				RHIBackendRegistry::GetInstance().RegisterBackend(ERHIBackend::OpenGL, "OpenGL", &CreateRenderContextSDL2, 50);
			}
		} s_sdlBackendRegistrar;
	}

#ifndef PARA_RHI_MULTI_BACKEND
	IRenderContext* IRenderContext::Create()
	{
		return CreateRenderContextSDL2();
	}
#endif

	IRenderDevice* RenderContextSDL2::CreateDevice(const RenderConfiguration& cfg)
	{
		if (!cfg.renderWindow)
			return nullptr;
		auto* renderWin = static_cast<RenderWindowSDL2*>(cfg.renderWindow);
		if (!renderWin->EnsureGLContext())
			return nullptr;
#ifdef PARA_VULKAN_BLOCK_TRACING
		struct RayQueryDevice final : RenderDeviceSDL2, VulkanBlockTracer
		{
			using RenderDeviceSDL2::RenderDeviceSDL2;
		};
#else
		using RayQueryDevice = RenderDeviceSDL2;
#endif
		return new RayQueryDevice(reinterpret_cast<SDL_Window*>(renderWin->GetNativeHandle()));
	}

	bool RenderContextSDL2::ResetDevice(IRenderDevice* /*device*/, const RenderConfiguration& /*cfg*/)
	{
		return true;
	}

	RenderDeviceSDL2::RenderDeviceSDL2(SDL_Window* window)
		: m_window(window)
	{
#ifdef __EMSCRIPTEN__
		m_bufferedPresent = EM_ASM_INT({
			const attrs = GLctx.getContextAttributes();
			return attrs && attrs.desynchronized && typeof GLctx.blitFramebuffer === 'function' ? 1 : 0;
		}) != 0;
#endif
	}

	RenderDeviceSDL2::~RenderDeviceSDL2()
	{
#ifdef __EMSCRIPTEN__
		if (m_webFrame)
			m_webFrame->ReleaseRHIResource();
#endif
	}

#ifdef __EMSCRIPTEN__
	bool RenderDeviceSDL2::BeginScene()
	{
		if (!RenderDeviceOpenGL::BeginScene())
			return false;
		if (!m_bufferedPresent)
			return true;
		auto* xr = static_cast<IParaWebXR*>(CGlobals::GetViewportManager()->GetChildAttributeObject("WebXR"));
		if (xr && xr->GetIsXR())
			return true;

		// The canvas can be scanned out during any GL call. Redirect the
		// default target, including restores after shadow and UI passes.
		const auto w = GetBackBufferWidth(), h = GetBackBufferHeight();
		if (!w || !h)
			return false;
		if (m_webFrame && (m_webFrame->GetWidth() != w || m_webFrame->GetHeight() != h))
		{
			m_webFrame->ReleaseRHIResource();
			m_webFrame = nullptr;
		}
		if (!m_webFrame)
			m_webFrame = CreateRenderTarget(w, h);
		if (!m_webFrame)
		{
			OUTPUT_LOG("Cannot allocate WebGL presentation target, using direct rendering.\n");
			m_bufferedPresent = false;
			return true;
		}
		return ImportExternalFramebuffer(reinterpret_cast<uintptr_t>(m_webFrame->GetNativeHandle()), w, h);
	}
#endif

#if defined(__linux__) && !defined(ANDROID) && !defined(__EMSCRIPTEN__)
	// Compare the three intervals on the same slow frames. Per-stage peaks
	// from an entire window may have come from unrelated presentations.
	struct LinuxPresentTrace
	{
		using Clock = std::chrono::steady_clock;
		Clock::time_point previous{};
		int frames = 0, slow = 0, lateWake = 0, longWork = 0, longSwap = 0;
		double sumWork = 0, sumWait = 0, sumSwap = 0, worst = 0, worstWork = 0, worstWait = 0, worstSwap = 0;
		void Record(Clock::time_point ready, double requested, Clock::time_point beforeSwap)
		{
			const auto end = Clock::now();
			const auto last = previous;
			previous = end;
			if (last == Clock::time_point{}) return;
			using Ms = std::chrono::duration<double, std::milli>;
			const double elapsed = Ms(end - last).count();
			if (elapsed > 40)
			{
				const double work = Ms(ready - last).count();
				const double wait = Ms(beforeSwap - ready).count();
				const double swap = Ms(end - beforeSwap).count();
				++slow;
				lateWake += wait - requested > 4;
				longWork += work > 30;
				longSwap += swap > 8;
				sumWork += work;
				sumWait += wait;
				sumSwap += swap;
				if (elapsed > worst)
				{
					worst = elapsed;
					worstWork = work;
					worstWait = wait;
					worstSwap = swap;
				}
			}
			if (++frames == 120)
			{
				const double divisor = slow ? slow : 1;
				OUTPUT_LOG("LinuxPresent slow=%d workOver30=%d waitLate4=%d swapOver8=%d slowMeanMs=%.2f/%.2f/%.2f worstMs=%.2f/%.2f/%.2f\n",
					slow, longWork, lateWake, longSwap, sumWork / divisor, sumWait / divisor, sumSwap / divisor,
					worstWork, worstWait, worstSwap);
				*this = {};
				previous = end;
			}
		}
	};
#endif

	bool RenderDeviceSDL2::Present()
	{
#ifdef __EMSCRIPTEN__
		if (m_webFrame)
		{
			ImportExternalFramebuffer(0, m_webFrame->GetWidth(), m_webFrame->GetHeight());
			const auto scissor = GetRenderState(ERenderState::SCISSORTESTENABLE);
			if (scissor)
				SetRenderState(ERenderState::SCISSORTESTENABLE, 0);
			const bool presented = BlitRenderTarget(m_webFrame, nullptr, nullptr, nullptr, false);
			if (scissor)
				SetRenderState(ERenderState::SCISSORTESTENABLE, scissor);
			if (!presented)
				return false;
		}
#endif
#if defined(__linux__) && !defined(ANDROID) && !defined(__EMSCRIPTEN__)
		auto& pacer = LinuxSwapPacer::Current();
		FrameStageTrace::Mark("drawEnd");
		static const bool tracing = [] {
			const char* value = std::getenv("PE_LINUX_FRAME_TRACE");
			return value && value[0] == '1';
		}();
		std::chrono::steady_clock::time_point ready, beforeSwap;
		double wait = 0;
		if (pacer.Enabled())
		{
			ready = std::chrono::steady_clock::now();
			wait = pacer.BeforeSwap(std::chrono::duration<double, std::milli>(ready.time_since_epoch()).count());
			if (wait > 0)
			{
				// Keep the same swap deadline even if submitting the GL queue
				// takes time. Measure timer lateness separately from glFlush.
				if (wait > 1) glFlush();
				using Clock = std::chrono::steady_clock;
				using Us = std::chrono::microseconds;
				const auto deadline = ready + Us(static_cast<long long>(wait * 1000));
				const auto wake = deadline - Us(static_cast<long long>(pacer.YieldBudgetMs() * 1000));
				if (Clock::now() < wake)
				{
					std::this_thread::sleep_until(wake);
					pacer.ObserveSleep(std::chrono::duration<double, std::milli>(Clock::now() - wake).count());
				}
				else
					pacer.SkippedSleep();
				while (Clock::now() < deadline)
					std::this_thread::yield();
			}
		}
		FrameStageTrace::Mark("swapWait");
		if (tracing) beforeSwap = std::chrono::steady_clock::now();
#endif
		SDL_GL_SwapWindow(m_window);
#if defined(__linux__) && !defined(ANDROID) && !defined(__EMSCRIPTEN__)
		if (tracing)
		{
			static thread_local LinuxPresentTrace trace;
			if (pacer.Enabled()) trace.Record(ready, wait, beforeSwap);
			else trace = {};
		}
#endif
		return true;
	}
}
