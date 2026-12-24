#include "ParaEngine.h"
#include "renderer/VertexDeclarationOpenGL.h"
#include "vulkan/RenderContextVulkan.h"
#include "vulkan/RenderDeviceVulkan.h"
#include "test_vulkan_window.h"
#include <cstdio>
#include <cstring>
#include <memory>

using namespace ParaEngine;

namespace
{
	// glslc -Os, SPIR-V 1.0. Keep the test independent of an installed SDK.
	// Vertex: layout(location=0) in vec2 pos; layout(location=6) in vec2 translation;
	// out gl_PerVertex { vec4 gl_Position; };
	// void main() { gl_Position = vec4(pos + translation, 0.5, 1); }
	// Fragment: layout(location=0) out vec4 color; void main() { color = vec4(1); }
	constexpr uint32_t vert[] = {
		0x07230203, 0x00010000, 0x000d000a, 0x0000001b, 0x00000000, 0x00020011, 0x00000001, 0x0006000b,
		0x00000001, 0x4c534c47, 0x6474732e, 0x3035342e, 0x00000000, 0x0003000e, 0x00000000, 0x00000001,
		0x0008000f, 0x00000000, 0x00000004, 0x6e69616d, 0x00000000, 0x0000000a, 0x0000000f, 0x00000011,
		0x00050048, 0x00000008, 0x00000000, 0x0000000b, 0x00000000, 0x00030047, 0x00000008, 0x00000002,
		0x00040047, 0x0000000f, 0x0000001e, 0x00000000, 0x00040047, 0x00000011, 0x0000001e, 0x00000006,
		0x00020013, 0x00000002, 0x00030021, 0x00000003, 0x00000002, 0x00030016, 0x00000006, 0x00000020,
		0x00040017, 0x00000007, 0x00000006, 0x00000004, 0x0003001e, 0x00000008, 0x00000007, 0x00040020,
		0x00000009, 0x00000003, 0x00000008, 0x0004003b, 0x00000009, 0x0000000a, 0x00000003, 0x00040015,
		0x0000000b, 0x00000020, 0x00000001, 0x0004002b, 0x0000000b, 0x0000000c, 0x00000000, 0x00040017,
		0x0000000d, 0x00000006, 0x00000002, 0x00040020, 0x0000000e, 0x00000001, 0x0000000d, 0x0004003b,
		0x0000000e, 0x0000000f, 0x00000001, 0x0004003b, 0x0000000e, 0x00000011, 0x00000001, 0x0004002b,
		0x00000006, 0x00000014, 0x3f000000, 0x0004002b, 0x00000006, 0x00000015, 0x3f800000, 0x00040020,
		0x00000019, 0x00000003, 0x00000007, 0x00050036, 0x00000002, 0x00000004, 0x00000000, 0x00000003,
		0x000200f8, 0x00000005, 0x0004003d, 0x0000000d, 0x00000010, 0x0000000f, 0x0004003d, 0x0000000d,
		0x00000012, 0x00000011, 0x00050081, 0x0000000d, 0x00000013, 0x00000010, 0x00000012, 0x00050051,
		0x00000006, 0x00000016, 0x00000013, 0x00000000, 0x00050051, 0x00000006, 0x00000017, 0x00000013,
		0x00000001, 0x00070050, 0x00000007, 0x00000018, 0x00000016, 0x00000017, 0x00000014, 0x00000015,
		0x00050041, 0x00000019, 0x0000001a, 0x0000000a, 0x0000000c, 0x0003003e, 0x0000001a, 0x00000018,
		0x000100fd, 0x00010038,
	};
	constexpr uint32_t frag[] = {
		0x07230203, 0x00010000, 0x000d000a, 0x0000000c, 0x00000000, 0x00020011, 0x00000001, 0x0006000b,
		0x00000001, 0x4c534c47, 0x6474732e, 0x3035342e, 0x00000000, 0x0003000e, 0x00000000, 0x00000001,
		0x0006000f, 0x00000004, 0x00000004, 0x6e69616d, 0x00000000, 0x00000009, 0x00030010, 0x00000004,
		0x00000007, 0x00040047, 0x00000009, 0x0000001e, 0x00000000, 0x00020013, 0x00000002, 0x00030021,
		0x00000003, 0x00000002, 0x00030016, 0x00000006, 0x00000020, 0x00040017, 0x00000007, 0x00000006,
		0x00000004, 0x00040020, 0x00000008, 0x00000003, 0x00000007, 0x0004003b, 0x00000008, 0x00000009,
		0x00000003, 0x0004002b, 0x00000006, 0x0000000a, 0x3f800000, 0x0007002c, 0x00000007, 0x0000000b,
		0x0000000a, 0x0000000a, 0x0000000a, 0x0000000a, 0x00050036, 0x00000002, 0x00000004, 0x00000000,
		0x00000003, 0x000200f8, 0x00000005, 0x0003003e, 0x00000009, 0x0000000b, 0x000100fd, 0x00010038,
	};

	constexpr uint32_t Width = 96, Height = 64;
	constexpr uint32_t Indexed = 0x40000000u, PerInstance = 0x80000001u;
	constexpr auto Triangle = EPrimitiveType::TRIANGLELIST;
	struct Vec2 { float x, y; };

	// Count actual driver pipeline creations, including those caused by changes
	// of input rate. Use VKAPI_CALL for the Win32 dispatch ABI.
	decltype(VulkanDispatch::vkCreateGraphicsPipelines) createPipelines;
	unsigned pipelines = 0;
	VkResult VKAPI_CALL CountPipelines(VkDevice device, VkPipelineCache cache, uint32_t count,
		const VkGraphicsPipelineCreateInfo* info, const void* allocator, VkPipeline* result)
	{
		pipelines += count;
		return createPipelines(device, cache, count, info, allocator, result);
	}

	bool Write(IRHIBuffer& buffer, uint32_t offset, const void* data, uint32_t bytes, ERHIMapMode mode)
	{
		void* ptr = buffer.Map(offset, bytes, mode);
		if (!ptr) return false;
		std::memcpy(ptr, data, bytes);
		buffer.Unmap();
		return true;
	}

	bool CheckMapping(RenderDeviceVulkan& device, ERHIBufferUsage usage)
	{
		const uint32_t initial[] = { 11, 12, 13, 14 }, replacement = 15, expected[] = { 11, 15, 13, 14 };
		std::unique_ptr<IRHIBuffer> buffer(device.CreateBuffer(sizeof(initial), false, usage, initial));
		if (!buffer || !Write(*buffer, 4, &replacement, 4, ERHIMapMode::WriteNoOverwrite) ||
			buffer->UpdateData(14, 4, &replacement) || buffer->UpdateData(UINT32_MAX - 1, 4, &replacement) ||
			buffer->Map(14, 4, ERHIMapMode::Write) || buffer->Map(1, UINT32_MAX, ERHIMapMode::Write) ||
			buffer->Map(sizeof(initial), 1, ERHIMapMode::Write))
			return false;

		const void* src = buffer->Map(0, 0, ERHIMapMode::Read);
		if (!src) return false;
		const bool ok = !buffer->Map(0, 4, ERHIMapMode::Write) && !std::memcmp(src, expected, sizeof(expected));
		buffer->Unmap();
		return ok;
	}

	bool CheckPixels(RenderDeviceVulkan& device, IRHIRenderTarget& target, const char* test, unsigned expected)
	{
		uint32_t pixels[Width * Height] = {};
		if (!device.ReadTexturePixels(target.GetColorTexture(), pixels))
			return false;
		const auto* row = pixels + Width * (Height / 2);
		std::printf("Vulkan %s left=%08x center=%08x right=%08x pipelines=%u\n",
			test, row[18], row[48], row[78], pipelines);
		for (unsigned i = 0; i < 3; ++i)
		{
			if (row[18 + 30 * i] != ((expected & (1u << i)) ? 0xffffffffu : 0xff000000u))
				return false;
		}
		return row[33] == 0xff000000u && row[63] == 0xff000000u && device.CheckDeviceError();
	}

	bool CheckDraws(RenderDeviceVulkan& device)
	{
		RHIShaderProgramDesc desc = {};
		desc.vsBytecode = vert;
		desc.vsBytecodeSize = sizeof(vert);
		desc.psBytecode = frag;
		desc.psBytecodeSize = sizeof(frag);
		std::unique_ptr<IRHIShaderProgram> program(device.CompileShaderProgram(desc));
		std::unique_ptr<IRHIRenderTarget> target(device.CreateRenderTarget(Width, Height, PixelFormat::A8R8G8B8, PixelFormat::Unknown));
		const VertexElement elements[] = {
			{0, 0, D3DDECLTYPE_FLOAT2, 0, D3DDECLUSAGE_POSITION, 0},
			{1, 0, D3DDECLTYPE_FLOAT2, 0, D3DDECLUSAGE_TEXCOORD, 0},
			D3DDECL_END()
		};
		CVertexDeclaration declaration(elements);
		const Vec2 center[] = {{-.22f,-.6f}, {0,.6f}, {.22f,-.6f}};
		const Vec2 positions[] = {{9,9}, {-.625f,0}, {.625f,0}, {0,0}};
		const uint16_t first[] = {0,1,2}, second[] = {3,4,5};
		const auto dynamic = ERHIBufferUsage::Dynamic | ERHIBufferUsage::WriteOnly;
		std::unique_ptr<IRHIBuffer> vertices(device.CreateBuffer(2 * sizeof(center), false, dynamic));
		std::unique_ptr<IRHIBuffer> offsets(device.CreateBuffer(sizeof(positions), false, ERHIBufferUsage::Stream));
		std::unique_ptr<IRHIBuffer> indices(device.CreateBuffer(sizeof(first), true, dynamic));
		if (!program || !program->IsValid() || !target || !vertices || !offsets || !indices)
			return false;

		// Write once, then recycle and deliberately overwrite every frame's
		// upload page twice. No Map or UpdateData is allowed before the draw.
		if (!Write(*vertices, 0, center, sizeof(center), ERHIMapMode::WriteDiscard) ||
			!Write(*indices, 0, first, sizeof(first), ERHIMapMode::WriteDiscard) ||
			!offsets->UpdateData(0, sizeof(positions), positions))
			return false;
		for (unsigned frame = 0; frame < 2 * RenderDeviceVulkan::FRAME_COUNT; ++frame)
		{
			void* cpu = nullptr;
			VkBuffer buffer = VK_NULL_HANDLE;
			VkDeviceSize offset = 0;
			if (!device.Present() || !device.AllocateUpload(4096, 16, cpu, buffer, offset) || !cpu)
				return false;
			std::memset(cpu, 0, 4096);
		}

		if (!device.SetRenderTarget(0, target.get()) || !device.BindShaderProgram(program.get()) ||
			!device.SetVertexDeclaration(&declaration) || !device.SetIndices(indices.get()) ||
			!device.SetStreamSource(0, vertices.get(), 0, sizeof(Vec2)) ||
			!device.SetStreamSource(1, offsets.get(), sizeof(Vec2), sizeof(Vec2)) ||
			!device.SetRenderState(ERenderState::CULLMODE, D3DCULL_NONE) ||
			!device.SetRenderState(ERenderState::ZENABLE, 0) ||
			!device.SetClearColor(Color4f(0, 0, 0, 1)))
			return false;

		auto clear = [&]() { return device.Clear(true, false, false); };
		auto draw = [&]() { return device.DrawIndexedPrimitive(Triangle, 0, 0, 6, 0, 1); };
		auto pixels = [&](const char* test, unsigned mask) { return CheckPixels(device, *target, test, mask); };
		if (!device.SetStreamSourceFreq(0, Indexed | 2) || !device.SetStreamSourceFreq(1, PerInstance) ||
			!clear() || !draw() || !pixels("cross-frame legacy x2", 5) || pipelines != 1)
			return false;
		// An explicit count overrides the legacy count. An invalid count, divisor
		// or range must leave the previous bindings intact.
		if (device.SetStreamSourceFreq(0, Indexed) || device.SetStreamSourceFreq(1, 0x80000002u) ||
			device.DrawIndexedInstanced(Triangle, 0, 0, 1, 0) || device.DrawIndexedInstanced(Triangle, 0, 0, 1, 4) ||
			!clear() || !device.DrawIndexedInstanced(Triangle, 0, 0, 1, 3) || !pixels("explicit x3", 7) ||
			!clear() || !device.DrawPrimitive(Triangle, 0, 1) || !pixels("non-indexed x2", 5) ||
			!device.SetStreamSourceFreq(0, Indexed | 1) || !clear() || !draw() || !pixels("legacy x1", 1) ||
			!device.SetStreamSourceFreq(0, Indexed | 3) || !clear() || !draw() || !pixels("legacy x3", 7) ||
			!device.SetStreamSourceFreq(0, 1) || !clear() || !draw() || !pixels("count reset x1", 1) ||
			pipelines != 1)
			return false;

		// Restoring per-vertex input must select another pipeline. The three
		// offsets widen the triangle, but a leaked instance rate shifts it left.
		const Vec2 widen[6] = {{-.16f,0}, {0,0}, {.16f,0}, {-.16f,0}, {0,0}, {.16f,0}};
		std::unique_ptr<IRHIBuffer> perVertex(device.CreateBuffer(sizeof(widen), false, dynamic, widen));
		if (!perVertex || !device.SetStreamSourceFreq(1, 1) ||
			!device.SetStreamSource(1, perVertex.get(), 0, sizeof(Vec2)) ||
			!clear() || !draw() || !pixels("vertex input", 2) || pipelines != 2)
			return false;

		// Within one submission, draw center, redirect the indices to the right
		// triangle, then overwrite only that triangle to draw on the left.
		Vec2 left[3], right[3];
		for (unsigned i = 0; i < 3; ++i)
		{
			left[i] = { center[i].x - .625f, center[i].y };
			right[i] = { center[i].x + .625f, center[i].y };
		}
		if (!Write(*vertices, sizeof(center), right, sizeof(right), ERHIMapMode::WriteNoOverwrite) ||
			!clear() || !draw() || !indices->UpdateData(0, sizeof(second), second) || !draw() ||
			!vertices->UpdateData(sizeof(center), sizeof(left), left) || !draw() || !pixels("same-frame rewrites", 7))
			return false;

		device.SetVertexDeclaration(nullptr);
		device.SetRenderTarget(0, nullptr);
		return true;
	}
}

int main()
{
	std::setvbuf(stdout, nullptr, _IONBF, 0);
	VulkanDispatch runtime;
	if (!runtime.LoadGlobal())
	{
		std::puts("SKIP Vulkan runtime unavailable");
		return 77;
	}
	VulkanTestWindow window;
	if (!window.GetNativeHandle()) return 1;
	RenderConfiguration cfg;
	cfg.renderWindow = &window;
	cfg.screenWidth = window.GetWidth();
	cfg.screenHeight = window.GetHeight();
	cfg.adapterPolicy = ERHIAdapterPolicy::HardwareOnly;
	cfg.allowSoftwareFallback = false;
	cfg.allowBackendFallback = false;
	RenderContextVulkan context;
	std::unique_ptr<IRenderDevice> base(context.CreateDevice(cfg));
	if (!base || base->GetBackendType() != ERHIBackend::Vulkan || base->GetCaps().isSoftwareAdapter)
		return 1;
	std::printf("Vulkan hardware adapter=%s\n", base->GetCaps().adapterName);
	auto& device = static_cast<RenderDeviceVulkan&>(*base);
	const uint32_t constants[4] = {};
	if (device.SetShaderConstants(constants, sizeof(constants), constants, UINT32_MAX) ||
		!device.SetShaderConstants(constants, sizeof(constants), constants, sizeof(constants)))
		return 1;
	if (!CheckMapping(device, ERHIBufferUsage::Dynamic) || !CheckMapping(device, ERHIBufferUsage::Stream))
	{
		std::fprintf(stderr, "FAIL dynamic or streaming map validation\n");
		return 1;
	}
	auto& vk = const_cast<VulkanDispatch&>(device.GetVK());
	createPipelines = vk.vkCreateGraphicsPipelines;
	vk.vkCreateGraphicsPipelines = CountPipelines;
	const bool ok = CheckDraws(device);
	vk.vkCreateGraphicsPipelines = createPipelines;
	if (!ok)
	{
		std::fprintf(stderr, "FAIL Vulkan draw regression, pipelines=%u\n", pipelines);
		return 1;
	}
	std::puts("PASS Vulkan buffer lifetime, instance counts, input rates and pipeline reuse");
	return 0;
}
