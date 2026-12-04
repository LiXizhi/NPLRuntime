#include "ParaEngine.h"
#include "d3d12/RenderContextD3D12.h"
#include "d3d12/RenderDeviceD3D12.h"
#include "Framework/Interface/Render/IRenderDevice.h"
#include "renderer/VertexDeclarationOpenGL.h"
#include <d3dcompiler.h>
#include <wrl/client.h>
#include <cstdio>
#include <cstring>
#include <memory>

using namespace ParaEngine;
using Microsoft::WRL::ComPtr;

namespace
{
	constexpr unsigned Side = 64;

	class TestWindow final : public IRenderWindow
	{
	public:
		HWND hwnd = CreateWindowW(L"STATIC", L"D3D12 buffer test", WS_POPUP, 0, 0, Side, Side,
			nullptr, nullptr, GetModuleHandle(nullptr), nullptr);
		~TestWindow() { DestroyWindow(hwnd); }
		unsigned GetWidth() const override { return Side; }
		unsigned GetHeight() const override { return Side; }
		float GetScaleX() const override { return 1; }
		float GetScaleY() const override { return 1; }
		intptr_t GetNativeHandle() const override { return reinterpret_cast<intptr_t>(hwnd); }
	};

	bool WriteMapped(IRHIBuffer& buffer, unsigned offset, const void* data, unsigned size, ERHIMapMode mode)
	{
		void* dst = buffer.Map(offset, size, mode);
		if (!dst) return false;
		std::memcpy(dst, data, size);
		buffer.Unmap();
		return true;
	}

	int TestDeviceRemoval(IRenderDevice& device)
	{
		if (!device.GetCaps().isSoftwareAdapter)
		{
			std::fprintf(stderr, "Device removal test requires --d3d12-warp.\n");
			return 1;
		}
		auto* native = static_cast<RenderDeviceD3D12&>(device).GetD3D12Device();
		ComPtr<ID3D12Device5> device5;
		const HRESULT hr = native->QueryInterface(IID_PPV_ARGS(&device5));
		if (hr == E_NOINTERFACE) return 77;
		if (FAILED(hr) || !device.Present() || RenderContextD3D12::IsDeviceLost(&device))
		{
			std::fprintf(stderr, "Could not present a healthy WARP frame.\n");
			return 1;
		}

		device5->RemoveDevice();
		if (SUCCEEDED(native->GetDeviceRemovedReason()) || device.Present() || !RenderContextD3D12::IsDeviceLost(&device))
		{
			std::fprintf(stderr, "The first frame after removal did not report the lost device.\n");
			return 1;
		}
		std::unique_ptr<IRHITexture> texture(device.CreateTexture(Side, Side, PixelFormat::A8R8G8B8));
		if (texture || device.BeginScene() || device.Present())
		{
			std::fprintf(stderr, "The removed device still accepted rendering work.\n");
			return 1;
		}
		device.Flush();
		return 0;
	}

	bool TestDraws(IRenderDevice& device)
	{
		const char shader[] =
			"float4 VS(float3 p : POSITION) : SV_Position { return float4(p,1); }"
			"float4 PS() : SV_Target { return float4(1,1,1,1); }";
		ComPtr<ID3DBlob> vs, ps;
		if (FAILED(D3DCompile(shader, sizeof(shader)-1, nullptr, nullptr, nullptr, "VS", "vs_5_0", 0, 0, &vs, nullptr)) ||
			FAILED(D3DCompile(shader, sizeof(shader)-1, nullptr, nullptr, nullptr, "PS", "ps_5_0", 0, 0, &ps, nullptr)))
			return false;
		RHIShaderProgramDesc desc = {};
		desc.vsBytecode = vs->GetBufferPointer();
		desc.vsBytecodeSize = static_cast<uint32_t>(vs->GetBufferSize());
		desc.psBytecode = ps->GetBufferPointer();
		desc.psBytecodeSize = static_cast<uint32_t>(ps->GetBufferSize());
		std::unique_ptr<IRHIShaderProgram> program(device.CompileShaderProgram(desc));
		std::unique_ptr<IRHIRenderTarget> rt(device.CreateRenderTarget(Side, Side, PixelFormat::A8R8G8B8, PixelFormat::Unknown));
		const float left[] = {-.8f,-.6f,.5f, -.5f,.6f,.5f, -.2f,-.6f,.5f};
		const float right[] = {.2f,-.6f,.5f, .5f,.6f,.5f, .8f,-.6f,.5f};
		const uint16_t first[] = {0,1,2}, second[] = {3,4,5};
		const auto usage = ERHIBufferUsage::Dynamic | ERHIBufferUsage::WriteOnly;
		std::unique_ptr<IRHIBuffer> vertices(device.CreateBuffer(sizeof(left)+sizeof(right), false, usage));
		std::unique_ptr<IRHIBuffer> indices(device.CreateBuffer(sizeof(first), true, usage));
		const uint8_t zeros[256] = {};
		std::unique_ptr<IRHIBuffer> other(device.CreateBuffer(sizeof(zeros), false, usage));
		if (!program || !rt || !vertices || !indices || !other) return false;

		device.Flush();
		if (!WriteMapped(*vertices, 0, left, sizeof(left), ERHIMapMode::WriteDiscard) ||
			!WriteMapped(*indices, 0, first, sizeof(first), ERHIMapMode::WriteDiscard))
			return false;
		// Reuse every frame slot with unrelated data while both triangle buffers stay live.
		for (int frame = 0; frame < 6; ++frame)
		{
			if (!device.Present() || !other->UpdateData(0, sizeof(zeros), zeros)) return false;
		}
		if (!WriteMapped(*vertices, sizeof(left), right, sizeof(right), ERHIMapMode::WriteNoOverwrite))
			return false;

		device.SetRenderTarget(0, rt.get());
		device.SetRenderState(ERenderState::CULLMODE, D3DCULL_NONE);
		device.SetRenderState(ERenderState::ZENABLE, 0);
		device.SetClearColor(Color4f(0, 0, 0, 1));
		device.Clear(true, false, false);
		device.BindShaderProgram(program.get());
		device.SetFVF(D3DFVF_XYZ);
		device.SetStreamSource(0, vertices.get(), 0, sizeof(float)*3);
		device.SetIndices(indices.get());
		// Rewriting the same index buffer before submission must preserve the first draw.
		auto draw = [&]() { return device.DrawIndexedPrimitive(EPrimitiveType::TRIANGLELIST, 0, 0, 6, 0, 1); };
		if (!draw() || !indices->UpdateData(0, sizeof(second), second) || !draw()) return false;
		uint32_t pixels[Side*Side] = {};
		if (!device.ReadTexturePixels(rt->GetColorTexture(), pixels)) return false;
		const uint32_t* row = pixels + (Side/2)*Side;
		std::printf("Left, center, right: %08x %08x %08x\n", row[16], row[32], row[48]);
		if (row[16] != 0xffffffff || row[32] != 0xff000000 || row[48] != 0xffffffff)
			return false;

		// Observe stream 1 alone. A per-instance position collapses the triangle
		// to a point. Resetting the frequency must restore three distinct vertices.
		VertexElement elements[] = {
			{1, 0, D3DDECLTYPE_FLOAT3, D3DDECLMETHOD_DEFAULT, D3DDECLUSAGE_POSITION, 0},
			D3DDECL_END()
		};
		CVertexDeclaration declaration(elements);
		device.SetVertexDeclaration(&declaration);
		device.SetStreamSource(1, vertices.get(), 0, sizeof(float)*3);
		device.Clear(true, false, false);
		device.SetStreamSourceFreq(0, 0x40000002u);
		device.SetStreamSourceFreq(1, 0x80000001u);
		if (!draw() || !device.ReadTexturePixels(rt->GetColorTexture(), pixels) || row[48] != 0xff000000)
			return false;
		device.SetStreamSourceFreq(0, 1);
		device.SetStreamSourceFreq(1, 1);
		bool restored = draw() && device.ReadTexturePixels(rt->GetColorTexture(), pixels) && row[48] == 0xffffffff;
		device.SetVertexDeclaration(nullptr);
		std::printf("Per-vertex positions after instancing reset: %s\n", restored ? "pass" : "fail");
		return restored;
	}
}

int main(int argc, char** argv)
{
	TestWindow window;
	RenderConfiguration config;
	config.renderWindow = &window;
	config.screenWidth = config.screenHeight = Side;
	RenderContextD3D12 context;
	std::unique_ptr<IRenderDevice> device(context.CreateDevice(config));
	if (!device) return 77;
	std::printf("D3D12 adapter: %s\n", device->GetCaps().adapterName);
	if (argc > 1 && std::strcmp(argv[1], "--test-device-removed") == 0)
		return TestDeviceRemoval(*device);
	return TestDraws(*device) ? 0 : 1;
}
