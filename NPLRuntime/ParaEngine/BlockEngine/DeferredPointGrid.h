#pragma once
#include <algorithm>
#include <vector>
#include "Framework/Interface/Render/IRenderDevice.h"
#include "ParaWorldAsset.h"

namespace ParaEngine
{
	// View-local data for the opaque deferred pass. No geometry or per-light draws.
	// Layout shared with composite.fx: sun, lights (3 texels each), tile headers,
	// layered finishes (4 texels each), then light indices packed four per texel.
	struct DeferredPointGrid
	{
		enum : unsigned { Width = 256, MaxRows = 4096, TileSize = 32 };
		struct Rect { unsigned x0, x1, y0, y1; };
		std::vector<Rect> bounds;
		std::vector<unsigned> offsets;
		std::vector<Vector4> data;
		unsigned columns = 0, rows = 0, references = 0, peak = 0;

		// Metal uploads replace texture contents directly. Rotate the backing
		// storage so in-flight draws keep their own copy.
		struct Page
		{
			IRHITexture* texture = nullptr;
			unsigned height = 0;
			~Page() { ReleaseRHIResource(texture); }
		};
		Page pages[3];
		unsigned nextPage = 0;
		asset_ptr<TextureEntity> asset;
		~DeferredPointGrid()
		{
			if (asset) asset->AttachRHITexture(nullptr, 0, 0);
		}

		// Project the enclosing view-space box. If a light intersects the
		// eye plane the full viewport is a conservative bound.
		static bool Project(Vector3 p, float r, const Matrix4& proj, unsigned nx, unsigned ny, Rect& rect)
		{
			rect = {0,nx,0,ny};
			if (p.z + r <= 0) return false;
			if (p.z <= r) return true;
			auto span = [&](float center, float scale, float shift, unsigned size, unsigned& lo, unsigned& hi) {
				const float a = center * scale - r * fabsf(scale);
				const float b = center * scale + r * fabsf(scale);
				const float left = a / (a < 0 ? p.z-r : p.z+r) + shift;
				const float right = b / (b < 0 ? p.z-r : p.z+r) + shift;
				if (left > 1 || right < -1) return false;
				lo = unsigned((std::max)(0.f, (left + 1) * .5f * size - .001f));
				hi = unsigned((std::min)(float(size), (right + 1) * .5f * size + 1.001f));
				return true;
			};
			return span(p.x, proj._11, proj._31, nx, rect.x0, rect.x1) &&
				span(p.y, -proj._22, -proj._32, ny, rect.y0, rect.y1);
		}

		template<typename Lights>
		bool Build(const Lights& lights, const Matrix4& view, const Matrix4& proj,
			unsigned width, unsigned height, unsigned materials)
		{
			// The composite reconstructs view coordinates from perspective depth.
			if (proj._34 == 0) return false;
			columns = (width + TileSize - 1) / TileSize;
			rows = (height + TileSize - 1) / TileSize;
			references = peak = 0;
			bounds.clear();
			data.clear();
			data.emplace_back(0,0,0,0);
			size_t total = 0;
			const size_t limit = Width * MaxRows;
			for (const auto& light : lights)
			{
				Vector3 p;
				ParaVec3TransformCoord(&p, &light.position, &view);
				Rect b;
				if (!Project(p, light.range, proj, columns, rows, b)) continue;
				if (data.size() + 3 + materials*4 > limit) return false;
				bounds.push_back(b);
				total += size_t(b.x1-b.x0) * (b.y1-b.y0);
				data.emplace_back(light.position, light.range);
				data.emplace_back(light.color, light.source ? 1.f : 0.f);
				if (light.source)
				{
					const auto* l = light.source->GetLightParams();
					data.emplace_back(l->Attenuation0, l->Attenuation1, l->Attenuation2, 0);
				}
				else data.emplace_back(0,0,0,0);
			}
			const size_t base = data.size(), tiles = size_t(columns) * rows;
			// Avoid an index fetch for a short list. Bound storage for very
			// large overlapping lights by scanning the complete list instead.
			if (bounds.size() <= 4 || !tiles || base + materials*4 + tiles + (total+3)/4 > limit)
			{
				columns = rows = 0;
				peak = references = unsigned(bounds.size());
				data.resize(base + materials*4);
				return true;
			}
			references = unsigned(total);
			offsets.assign(tiles, 0);
			auto visit = [&](auto fn) {
				for (unsigned i = 0; i < bounds.size(); ++i)
				{
					const auto& b = bounds[i];
					for (unsigned y = b.y0; y < b.y1; ++y)
						for (unsigned x = b.x0; x < b.x1; ++x)
							fn(y * columns + x, i);
				}
			};
			visit([&](unsigned tile, unsigned) { ++offsets[tile]; });
			unsigned first = unsigned(base + tiles + materials*4) * 4;
			data.resize(first/4 + (total+3)/4, Vector4(0,0,0,0));
			for (unsigned i = 0; i < tiles; ++i)
			{
				const unsigned n = offsets[i];
				peak = (std::max)(peak,n);
				data[base+i] = Vector4(float(first),float(n),0,0);
				offsets[i] = first;
				first += n;
			}
			visit([&](unsigned tile, unsigned index) {
				const unsigned j = offsets[tile]++;
				data[j/4][j%4] = float(index);
			});
			return true;
		}

		bool Upload(IRenderDevice* device, Vector4& grid)
		{
			const unsigned used = unsigned(data.size() + Width - 1) / Width;
			auto& page = pages[nextPage];
			nextPage = device->GetBackendType() == ERHIBackend::Metal ? (nextPage + 1) % 3 : 0;
			if (!asset)
			{
				asset = CGlobals::GetAssetManager()->LoadTexture("_DeferredPoints", "_DeferredPoints", TextureEntity::StaticTexture);
				if (!asset) return false;
				asset->SetState(AssetEntity::ASSET_STATE_CACHE);
				asset->SetLocalFileName("");
				asset->SetSamplerStateBlocky(true);
			}
			if (!page.texture || page.height < used)
			{
				asset->AttachRHITexture(nullptr,0,0);
				ReleaseRHIResource(page.texture);
				page.height = 1;
				while (page.height < used) page.height *= 2;
				page.texture = device->CreateTexture(Width,page.height,PixelFormat::A32B32G32R32F,1);
				if (!page.texture) return false;
			}
			data.resize(used * Width, Vector4(0,0,0,0));
			if (!page.texture->UpdateSubresource(0,0,0,0,Width,used,data.data(),Width*sizeof(Vector4))) return false;
			asset->AttachRHITexture(page.texture,Width,page.height);
			grid = Vector4(float(columns),float(rows),float(bounds.size()),1.f/page.height);
			return true;
		}
	};
}
