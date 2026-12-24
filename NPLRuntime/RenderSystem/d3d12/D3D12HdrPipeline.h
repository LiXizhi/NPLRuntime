#pragma once
#include "Framework/Interface/Render/RHITypes.h"
#include <d3d12.h>
#include <cstring>

namespace ParaEngine
{
	// Speculative single-sample variants only. Draw-time state is authoritative.
	// All vertex layouts have static storage so copies can be used by workers.
	struct D3D12HdrPipeline
	{
		D3D12_GRAPHICS_PIPELINE_STATE_DESC desc = {};
		// These two programs are also loaded in ordinary forward-only worlds.
		enum class Shared { None, Sky, Mesh };
		Shared shared = Shared::None;

		bool Configure(const RHIShaderProgramDesc& shader)
		{
			if (!shader.debugName || !shader.vsEntryPoint || !shader.psEntryPoint)
				return false;
			const auto entry = [&](const char* vs, const char* ps) {
				return !std::strcmp(shader.vsEntryPoint, vs) && !std::strcmp(shader.psEntryPoint, ps);
			};
			const auto effect = [&](const char* name) { return !_stricmp(shader.debugName, name); };
			const bool composite = effect("script/apps/Aries/Creator/Game/Shaders/composite.fx");
			const bool blocks = effect(":IDR_FX_MRT_BLOCKS");
			const bool mesh = effect(":IDR_FX_MRT_MESH_NORMAL");
			const bool model = effect(":IDR_FX_MRT_BMAX_MODEL");
			const bool light = effect(":IDR_FX_DEFERRED_POINT_LIGHTING");
			const bool sky = effect(":IDR_FX_SKYDOME") && entry("Transform", "AdvancedSkyPS");
			const bool forward = effect(":IDR_FX_SIMPLE_MESH_NORMAL") && entry("vertexShader", "pixelShader");
			if (!composite && !blocks && !mesh && !model && !light && !sky && !forward)
				return false;

			static const D3D12_INPUT_ELEMENT_DESC position = {"POSITION", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 0};
			static const D3D12_INPUT_ELEMENT_DESC normal = {"NORMAL", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 12};
			static const D3D12_INPUT_ELEMENT_DESC quad[] = {
				position, {"TEXCOORD", 0, DXGI_FORMAT_R32G32_FLOAT, 0, 12}
			};
			static const D3D12_INPUT_ELEMENT_DESC block[] = {
				position, normal, {"COLOR", 0, DXGI_FORMAT_B8G8R8A8_UNORM, 0, 24},
				{"COLOR", 1, DXGI_FORMAT_B8G8R8A8_UNORM, 0, 28}, {"TEXCOORD", 0, DXGI_FORMAT_R32G32_FLOAT, 0, 32}
			};
			static const D3D12_INPUT_ELEMENT_DESC textured[] = {
				position, normal, {"TEXCOORD", 0, DXGI_FORMAT_R32G32_FLOAT, 0, 24}
			};

			desc.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
			desc.SampleMask = UINT_MAX;
			desc.SampleDesc.Count = 1;
			desc.DSVFormat = DXGI_FORMAT_D24_UNORM_S8_UINT;
			auto& raster = desc.RasterizerState;
			raster.FillMode = D3D12_FILL_MODE_SOLID;
			raster.CullMode = D3D12_CULL_MODE_NONE;
			raster.DepthClipEnable = TRUE;
			auto& ds = desc.DepthStencilState;
			ds.DepthFunc = D3D12_COMPARISON_FUNC_LESS_EQUAL;
			ds.StencilReadMask = ds.StencilWriteMask = 0xff;
			ds.FrontFace = {D3D12_STENCIL_OP_KEEP, D3D12_STENCIL_OP_KEEP, D3D12_STENCIL_OP_ZERO, D3D12_COMPARISON_FUNC_LESS_EQUAL};
			bool blend = false, stencilOnly = false;
			auto src = D3D12_BLEND_SRC_ALPHA, dst = D3D12_BLEND_INV_SRC_ALPHA;

			if (composite)
			{
				const bool first = entry("CompositeQuadVS", "CompositePS0");
				blend = first || entry("CompositeQuadVS", "CompositePS1") || entry("CompositeQuadVS", "CompositePS2");
				if (!blend && !entry("CompositeQuadVS", "FinalPS") && !entry("CompositeQuadVS", "CompositeFXAA"))
					return false;
				desc.InputLayout = {quad, 2};
				desc.NumRenderTargets = first ? 2 : 1;
				desc.RTVFormats[0] = blend ? DXGI_FORMAT_R16G16B16A16_FLOAT : DXGI_FORMAT_R8G8B8A8_UNORM;
				if (first) desc.RTVFormats[1] = DXGI_FORMAT_R8G8B8A8_UNORM;
			}
			else if (sky || forward)
			{
				// Sky preserves destination alpha. The transparent forward mesh
				// pass adds to the floating-point scene after the G-buffer pass.
				shared = sky ? Shared::Sky : Shared::Mesh;
				desc.InputLayout = {sky ? quad : textured, sky ? 2u : 3u};
				desc.NumRenderTargets = 1;
				desc.RTVFormats[0] = sky ? DXGI_FORMAT_R8G8B8A8_UNORM : DXGI_FORMAT_R16G16B16A16_FLOAT;
				ds.DepthEnable = TRUE;
				desc.BlendState.IndependentBlendEnable = sky;
				blend = true;
				if (forward) dst = D3D12_BLEND_ONE;
			}
			else if (light)
			{
				// DeferredShadingPointLighting.fx first marks the stencil volume,
				// then adds light to the two colour buffers from the opposite face.
				stencilOnly = entry("VS1", "PS1");
				if (!stencilOnly && !entry("MainVS", "MainPS")) return false;
				desc.InputLayout = {&position, 1};
				desc.NumRenderTargets = 2;
				desc.RTVFormats[0] = desc.RTVFormats[1] = DXGI_FORMAT_R8G8B8A8_UNORM;
				raster.CullMode = stencilOnly ? D3D12_CULL_MODE_BACK : D3D12_CULL_MODE_FRONT;
				ds.DepthEnable = ds.StencilEnable = TRUE;
				ds.DepthFunc = stencilOnly ? D3D12_COMPARISON_FUNC_LESS : D3D12_COMPARISON_FUNC_GREATER_EQUAL;
				ds.FrontFace.StencilDepthFailOp = stencilOnly ? D3D12_STENCIL_OP_REPLACE : D3D12_STENCIL_OP_KEEP;
				ds.FrontFace.StencilPassOp = D3D12_STENCIL_OP_KEEP;
				ds.FrontFace.StencilFunc = stencilOnly ? D3D12_COMPARISON_FUNC_ALWAYS : D3D12_COMPARISON_FUNC_EQUAL;
				desc.BlendState.IndependentBlendEnable = stencilOnly;
				blend = true;
				src = dst = D3D12_BLEND_ONE;
			}
			else
			{
				const bool shadow = entry("VertShadow", "__ParaRHI_LinkPS_0");
				const bool water = blocks && entry("WaterVS", "WaterPS");
				if (!shadow && !water && !(mesh && entry("vertexShader", "pixelShader")) &&
					!(model && entry("MainVS", "MainPS")) && !(blocks && (entry("BasicBlockVS", "BasicBlockPS") ||
					entry("BumpBlockVS", "BumpBlockPS") || entry("TransparentEntityVS", "TransparentEntityPS"))))
					return false;
				// BMax uses the first three elements of the block layout.
				desc.InputLayout = {mesh ? textured : block, blocks ? 5u : 3u};
				ds.DepthEnable = TRUE;
				ds.DepthWriteMask = D3D12_DEPTH_WRITE_MASK_ALL;
				if (shadow)
				{
					desc.NumRenderTargets = 1;
					desc.RTVFormats[0] = DXGI_FORMAT_R32_FLOAT;
				}
				else
				{
					raster.CullMode = D3D12_CULL_MODE_BACK;
					desc.NumRenderTargets = 4;
					desc.RTVFormats[0] = desc.RTVFormats[2] = desc.RTVFormats[3] = DXGI_FORMAT_R8G8B8A8_UNORM;
					desc.RTVFormats[1] = DXGI_FORMAT_R32_FLOAT;
					blend = mesh || water;
				}
				if (shadow || (blocks && !water))
				{
					src = D3D12_BLEND_ONE;
					dst = D3D12_BLEND_ZERO;
				}
			}

			ds.BackFace = ds.FrontFace;
			for (unsigned i = 0; i < 8; ++i)
			{
				auto& rt = desc.BlendState.RenderTarget[i];
				rt.BlendEnable = blend && ((!stencilOnly && !sky) || i == 0);
				rt.SrcBlend = rt.SrcBlendAlpha = src;
				rt.DestBlend = rt.DestBlendAlpha = dst;
				rt.BlendOp = rt.BlendOpAlpha = D3D12_BLEND_OP_ADD;
				rt.LogicOp = D3D12_LOGIC_OP_NOOP;
				rt.RenderTargetWriteMask = stencilOnly ? 0 : sky ? (i == 0 ? 0x7 : 0) : D3D12_COLOR_WRITE_ENABLE_ALL;
			}
			return true;
		}

		bool Matches(D3D12_GRAPHICS_PIPELINE_STATE_DESC actual) const
		{
			if (!desc.InputLayout.NumElements || !actual.InputLayout.pInputElementDescs ||
				actual.InputLayout.NumElements != desc.InputLayout.NumElements)
				return false;
			for (UINT i = 0; i < actual.InputLayout.NumElements; ++i)
			{
				auto item = actual.InputLayout.pInputElementDescs[i];
				const auto& expected = desc.InputLayout.pInputElementDescs[i];
				if (!item.SemanticName || _stricmp(item.SemanticName, expected.SemanticName))
					return false;
				item.SemanticName = expected.SemanticName;
				if (std::memcmp(&item, &expected, sizeof(item)) != 0)
					return false;
			}
			// Only the transient input array can have a different address. Shader
			// bytecode and root signature refer to the original program and device.
			actual.InputLayout = desc.InputLayout;
			return std::memcmp(&actual, &desc, sizeof(actual)) == 0;
		}
	};
}
