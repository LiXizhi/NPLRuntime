#pragma once
#include "Framework/Interface/Render/IRenderDevice.h"
#include "../shader_compiler/FxCompiler.h"
#include <memory>

namespace ParaEngine
{
	enum class StartupProbeResult { Inconclusive, Passed, PixelMismatch };

	// Only run on a fresh device, before any application state has been installed.
	// A failed probe setup/readback is not evidence that a driver renders black.
	inline StartupProbeResult ProbeStartupDraw(IRenderDevice& device, bool drawGeometry = true)
	{
		const auto& caps = device.GetCaps();
		if (caps.backend != ERHIBackend::D3D12 && caps.backend != ERHIBackend::D3D11)
			return StartupProbeResult::Inconclusive;
		const EShaderTarget target = caps.backend == ERHIBackend::D3D12 ? EShaderTarget::DXIL_SM60 :
			caps.featureLevel >= 0xb000 ? EShaderTarget::DXBC_SM50 :
			caps.featureLevel >= 0xa000 ? EShaderTarget::DXBC_SM40 : EShaderTarget::DXBC_SM40_93;
		const char source[] =
			"float4 VS(float3 p : POSITION) : SV_Position { return float4(p,1); }"
			"float4 PS() : SV_Target { return float4(1,1,1,1); }"
			"\ntechnique Probe { pass P0 { VertexShader = compile vs_3_0 VS(); PixelShader = compile ps_3_0 PS(); } }";
		FxCompiledEffect effect;
		std::string error;
		if (!CFxCompiler::Compile(source, "startup_probe.fx", target, effect, error) ||
			effect.techniques.empty() || effect.techniques.front().passes.empty())
			return StartupProbeResult::Inconclusive;
		const auto& pass = effect.techniques.front().passes.front();
		if (!pass.vs.valid || !pass.ps.valid) return StartupProbeResult::Inconclusive;
		RHIShaderProgramDesc desc = {};
		desc.vsBytecode = pass.vs.bytecode.data();
		desc.vsBytecodeSize = static_cast<uint32_t>(pass.vs.bytecode.size());
		desc.psBytecode = pass.ps.bytecode.data();
		desc.psBytecodeSize = static_cast<uint32_t>(pass.ps.bytecode.size());
		constexpr unsigned side = 64;
		const float vertices[] = {-.8f,-.8f,.5f, 0,.8f,.5f, .8f,-.8f,.5f};
		std::unique_ptr<IRHIShaderProgram> program(device.CompileShaderProgram(desc));
		std::unique_ptr<IRHIRenderTarget> rt(device.CreateRenderTarget(side, side, PixelFormat::A8R8G8B8, PixelFormat::Unknown));
		std::unique_ptr<IRHIBuffer> vb(device.CreateBuffer(sizeof(vertices), false, ERHIBufferUsage::Static, vertices));
		if (!program || !rt || !rt->GetColorTexture() || !vb) return StartupProbeResult::Inconclusive;
		const auto oldView = device.GetViewport();
		const auto oldCull = device.GetRenderState(ERenderState::CULLMODE);
		const auto oldZ = device.GetRenderState(ERenderState::ZENABLE);
		uint32_t pixels[side * side] = {};
		const bool read = device.SetRenderTarget(0, rt.get()) &&
			device.SetViewport(ParaViewport(0, 0, side, side)) &&
			device.SetRenderState(ERenderState::CULLMODE, D3DCULL_NONE) &&
			device.SetRenderState(ERenderState::ZENABLE, 0) &&
			device.SetClearColor(Color4f(0, 0, 0, 1)) && device.Clear(true, false, false) &&
			device.BindShaderProgram(program.get()) && device.SetFVF(D3DFVF_XYZ) &&
			device.SetStreamSource(0, vb.get(), 0, 12) &&
			(!drawGeometry || device.DrawPrimitive(EPrimitiveType::TRIANGLELIST, 0, 1)) &&
			device.ReadTexturePixels(rt->GetColorTexture(), pixels);
		device.SetStreamSource(0, nullptr, 0, 0);
		device.BindShaderProgram(nullptr);
		device.SetRenderTarget(0, nullptr);
		device.SetViewport(oldView);
		device.SetRenderState(ERenderState::CULLMODE, oldCull);
		device.SetRenderState(ERenderState::ZENABLE, oldZ);
		device.Flush();
		if (!read) return StartupProbeResult::Inconclusive;
		return pixels[32 * side + 32] == 0xffffffff && pixels[3 * side + 3] == 0xff000000 ?
			StartupProbeResult::Passed : StartupProbeResult::PixelMismatch;
	}
}
