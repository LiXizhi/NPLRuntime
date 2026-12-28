#include "ParaEngine.h"
#include "Framework/Interface/Render/IRenderDevice.h"
#include "RHIBackendRegistry.h"
#include "test_hidden_window.h"
#ifdef TEST_D3D11
#include "RenderContextD3D11.h"
#endif
#ifdef TEST_D3D12
#include "RenderContextD3D12.h"
#endif
#ifdef TEST_VULKAN
#include "RenderContextVulkan.h"
#include "VulkanLoader.h"
#endif
#ifdef TEST_WEBGPU
#include "RenderContextWebGPU.h"
#include "WebGPULoader.h"
#endif
#ifdef TEST_OPENGL
#include "RenderContextWGL.h"
#include "OpenGLWrapper/GLType.h"
#include <glad/glad.h>
#endif
#include <cstdio>
#include <memory>

using namespace ParaEngine;

#ifdef TEST_OPENGL
namespace
{
	// The inbox GDI Generic driver only exposes OpenGL 1.1. Confirm this
	// independently before treating a failed WGL initialization as unavailable.
	bool HasOnlyLegacyGL()
	{
		HiddenTestWindow probe;
		if (!probe.hwnd) return false;
		HDC dc = GetDC(probe.hwnd);
		if (!dc) return false;
		PIXELFORMATDESCRIPTOR format = {};
		format.nSize = sizeof(format);
		format.nVersion = 1;
		format.dwFlags = PFD_DRAW_TO_WINDOW | PFD_SUPPORT_OPENGL | PFD_DOUBLEBUFFER;
		format.iPixelType = PFD_TYPE_RGBA;
		format.cColorBits = 32;
		const int index = ChoosePixelFormat(dc, &format);
		const bool legacy = index && DescribePixelFormat(dc, index, sizeof(format), &format) &&
			(format.dwFlags & PFD_GENERIC_FORMAT) && !(format.dwFlags & PFD_GENERIC_ACCELERATED);
		ReleaseDC(probe.hwnd, dc);
		return legacy;
	}

	// Simulate the error after the real allocation, without exhausting GPU memory.
	PFNGLGETERRORPROC getError;
	PFNGLBUFFERDATAPROC bufferData;
	PFNGLTEXIMAGE2DPROC texImage;
	GLenum pendingError = GL_NO_ERROR;
	unsigned repeatedErrors = 0;
	void APIENTRY RejectBinding(GLenum, GLuint)
	{
		pendingError = GL_OUT_OF_MEMORY;
	}
	unsigned writesAfterFailure = 0;
	void APIENTRY CountImage(GLenum, GLint, GLint, GLsizei, GLsizei, GLint, GLenum, GLenum, const void*)
	{
		++writesAfterFailure;
	}
	void APIENTRY CountClear(GLbitfield) { ++writesAfterFailure; }
	GLenum APIENTRY ReadError()
	{
		if (repeatedErrors) { --repeatedErrors; return GL_INVALID_OPERATION; }
		const auto error = pendingError;
		pendingError = GL_NO_ERROR;
		return error ? error : getError();
	}
	void APIENTRY AllocateBuffer(GLenum target, GLsizeiptr bytes, const void* data, GLenum usage)
	{
		bufferData(target, bytes, data, usage);
		pendingError = GL_OUT_OF_MEMORY;
	}
	void APIENTRY AllocateTexture(GLenum target, GLint level, GLint internal, GLsizei w, GLsizei h,
		GLint border, GLenum format, GLenum type, const void* data)
	{
		texImage(target, level, internal, w, h, border, format, type, data);
		pendingError = GL_OUT_OF_MEMORY;
	}
	bool CheckAllocations(IRenderDevice& device)
	{
		struct DeviceScope
		{
			IRenderDevice* previous = CGlobals::GetRenderDevice();
			~DeviceScope() { CGlobals::SetRenderDevice(previous); }
		} scope;
		CGlobals::SetRenderDevice(&device);
		getError = glGetError;
		bufferData = glBufferData;
		texImage = glTexImage2D;
		glGetError = ReadError;
		glBufferData = AllocateBuffer;
		glTexImage2D = AllocateTexture;
		const auto rgba = PixelFormat::A8R8G8B8;
		std::unique_ptr<IRHIBuffer> buffer(device.CreateBuffer(64, false));
		std::unique_ptr<IRHITexture> texture(device.CreateTexture(4, 4, rgba, 2));
		std::unique_ptr<IRHIRenderTarget> target(device.CreateRenderTarget(4, 4, rgba, PixelFormat::Unknown));
		glBufferData = bufferData;
		glTexImage2D = texImage;
		// If binding fails, GL still points at the previous resource. Do
		// not resize its storage or clear the last working framebuffer.
		GLint oldBuffer = 0, size = 0;
		glGetIntegerv(GL_ARRAY_BUFFER_BINDING, &oldBuffer);
		GLuint live = 0;
		glGenBuffers(1, &live);
		glBindBuffer(GL_ARRAY_BUFFER, live);
		glBufferData(GL_ARRAY_BUFFER, 32, nullptr, GL_STATIC_DRAW);
		const auto bindBuffer = glBindBuffer;
		glBindBuffer = RejectBinding;
		std::unique_ptr<IRHIBuffer> unbound(device.CreateBuffer(64, false));
		glBindBuffer = bindBuffer;
		glGetBufferParameteriv(GL_ARRAY_BUFFER, GL_BUFFER_SIZE, &size);
		glBindBuffer(GL_ARRAY_BUFFER, oldBuffer);
		glDeleteBuffers(1, &live);
		GLuint liveTexture = 0;
		glGenTextures(1, &liveTexture);
		GL::bindTexture2D(liveTexture);
		const auto bindTexture = glBindTexture;
		const auto bindTarget = glBindFramebuffer;
		const auto clear = glClear;
		glBindTexture = RejectBinding;
		glTexImage2D = CountImage;
		std::unique_ptr<IRHITexture> unboundTexture(device.CreateTexture(4, 4, rgba, 1));
		glBindTexture = bindTexture;
		const GLuint displaced = GL::bindTexture2DN(0, 0);
		GL::deleteTexture(liveTexture);
		glBindFramebuffer = RejectBinding;
		glClear = CountClear;
		std::unique_ptr<IRHIRenderTarget> unboundTarget(device.CreateRenderTarget(4, 4, rgba, PixelFormat::Unknown));
		glClear = clear;
		glBindFramebuffer = bindTarget;
		glTexImage2D = texImage;
		repeatedErrors = 100;
		std::unique_ptr<IRHIBuffer> lost(device.CreateBuffer(64, false));
		const bool stopped = repeatedErrors > 0;
		repeatedErrors = 0;
		// An earlier operation's error must not poison a valid allocation.
		pendingError = GL_INVALID_OPERATION;
		std::unique_ptr<IRHIBuffer> retry(device.CreateBuffer(64, true));
		glGetError = getError;
		std::unique_ptr<IRHITexture> textureRetry(device.CreateTexture(4, 4, rgba, 2));
		std::unique_ptr<IRHIRenderTarget> targetRetry(device.CreateRenderTarget(4, 4, rgba, PixelFormat::Unknown));
		if (size != 32 || writesAfterFailure || !stopped || displaced != liveTexture)
			std::fprintf(stderr, "binding failure: buffer size %d, writes %u, bounded %d, texture %u expected %u\n",
				size, writesAfterFailure, stopped, displaced, liveTexture);
		return !unbound && !unboundTexture && !unboundTarget && !lost && size == 32 && displaced == liveTexture &&
			!writesAfterFailure && stopped &&
			!buffer && !texture && !target && retry && textureRetry && targetRetry &&
			!pendingError && glGetError() == GL_NO_ERROR;
	}
}
#endif

int main()
{
	using Backend = ERHIBackend;
	auto& registry = RHIBackendRegistry::GetInstance();
#ifdef TEST_D3D11
	registry.RegisterBackend(Backend::D3D11, "D3D11", CreateRenderContextD3D11, 100);
#endif
#ifdef TEST_D3D12
	registry.RegisterBackend(Backend::D3D12, "D3D12", CreateRenderContextD3D12, 90);
#endif
#ifdef TEST_VULKAN
	registry.RegisterBackend(Backend::Vulkan, "Vulkan", CreateRenderContextVulkan, 80);
#endif
#ifdef TEST_WEBGPU
	registry.RegisterBackend(Backend::WebGPU, "WebGPU", CreateRenderContextWebGPU, 70);
#endif
#ifdef TEST_OPENGL
	registry.RegisterBackend(Backend::OpenGL, "OpenGL", CreateRenderContextWGL, 60);
#endif

	// Keep the HWND and dispatcher alive. Release each device and its swap
	// chain before the dispatcher binds the next backend to the same HWND.
	HiddenTestWindow window;
	std::unique_ptr<IRenderContext> context(registry.CreateBackendContext());
	if (!window.hwnd || !context) return 1;
	RenderConfiguration cfg;
	cfg.renderWindow = &window;
	cfg.screenWidth = window.width;
	cfg.screenHeight = window.height;
	cfg.allowBackendFallback = false;
	int tested = 0;
	for (const auto& entry : registry.GetEntries())
	{
		if (entry.backend == Backend::Null) continue;
#ifdef TEST_VULKAN
		if (entry.backend == Backend::Vulkan)
		{
			VulkanDispatch runtime;
			if (!runtime.LoadGlobal())
			{
				std::puts("Vulkan runtime unavailable");
				continue;
			}
		}
#endif
		std::printf("Switching to %s\n", entry.name);
		cfg.preferredBackend = entry.backend;
		std::unique_ptr<IRenderDevice> device(context->CreateDevice(cfg));
#ifdef TEST_WEBGPU
		if (!device && entry.backend == Backend::WebGPU)
		{
			WebGPUDispatch runtime;
			if (!runtime.Load())
			{
				std::puts("WebGPU runtime unavailable");
				continue;
			}
			runtime.Unload();
		}
#endif
#ifdef TEST_OPENGL
		if (!device && entry.backend == Backend::OpenGL && HasOnlyLegacyGL())
		{
			std::puts("Only GDI Generic OpenGL is available");
			continue;
		}
#endif
		if (!device || context->GetBackendType() != entry.backend || device->GetBackendType() != entry.backend)
		{
			std::fprintf(stderr, "%s initialization or backend identity failed\n", entry.name);
			return 1;
		}
		if (entry.backend == Backend::OpenGL && !device->ImportExternalFramebuffer(0, window.width, window.height))
			return 1;
#ifdef TEST_OPENGL
		if (entry.backend == Backend::OpenGL && !CheckAllocations(*device))
		{
			std::fputs("OpenGL allocation failure handling failed\n", stderr);
			return 1;
		}
#endif
		// Alternate colors so a stale back buffer cannot pass the next check.
		const bool green = tested % 2;
		const Color4f color = green ? Color4f(0, 1, 0, 1) : Color4f(1, 0, 0, 1);
		unsigned char pixel[4] = {};
		if (!device->BeginScene() || !device->SetClearColor(color) || !device->Clear(true, false, false) ||
			!device->EndScene() || !device->ReadPixels(window.width / 2, window.height / 2, 1, 1, pixel) ||
			!device->Present() || !device->CheckDeviceError() ||
			pixel[0] != (green ? 0 : 255) || pixel[1] != (green ? 255 : 0) || pixel[2] != 0)
		{
			std::fprintf(stderr, "%s frame failed, RGB %u %u %u\n", entry.name, pixel[0], pixel[1], pixel[2]);
			return 1;
		}
		++tested;
	}
	return tested >= 2 ? 0 : 77;
}
