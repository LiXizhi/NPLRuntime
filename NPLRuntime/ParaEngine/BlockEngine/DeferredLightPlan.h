#pragma once
#include <algorithm>
#include <cmath>
#include <vector>
#include "LightObject.h"
#include "LightParam.h"
#include "VertexDeclaration.h"
#include "DeferredPointGrid.h"

namespace ParaEngine
{
	// Render-only copies: never change authored positions, colors or attenuation.
	// Keep original sources for post-composite highlights, even when the
	// overlapping footprints in the MRT pass are approximated together.
	struct DeferredLightSample
	{
		CLightObject* source;
		Vector3 position, color, direction;
		float range, importance, copies;
		float yaw, strength, theta, phi;
	};

	struct DeferredLightPlan
	{
		using Sample = DeferredLightSample;
		using List = std::vector<Sample>;
		// Stencil volumes are more expensive to submit than road quads. Keep
		// small source highlights separate so distant lamps still read as lamps.
		enum : unsigned { VolumeLimit = 32, RoadLimit = 64, SourceLimit = 512 };
		List volumes, roads, streaks, beams, shafts;
		List points, spots, directional;
		DeferredPointGrid grid;
		VertexDeclarationPtr beamLayout = nullptr;

		DeferredLightPlan() = default;
		DeferredLightPlan(const DeferredLightPlan&) = delete;
		DeferredLightPlan& operator=(const DeferredLightPlan&) = delete;
		~DeferredLightPlan() { SAFE_RELEASE(beamLayout); }

		void Clear()
		{
			volumes.clear();
			roads.clear();
			streaks.clear();
			beams.clear();
			shafts.clear();
			directional.clear();
			points.clear();
			spots.clear();
		}

		// Split the largest projected groups first, using world axes so rotating
		// the camera doesn't shuffle a row of lamps. A cone's aim matters as well
		// as its location (multiple lights may share a mast).
		struct Group
		{
			size_t first, last;
			int axis;
			float priority;
			bool operator<(const Group& b) const { return priority < b.priority; }
		};

		static float Coordinate(const Sample& s, int axis)
		{
			if (axis < 3) return s.position[axis];
			if (axis < 6) return s.direction[axis - 3] * s.range * 0.5f;
			return s.range;
		}

		static Group Measure(const List& lights, size_t first, size_t last)
		{
			Group g{first, last, 0, -1.f};
			if (last - first < 2) return g;
			float lo[7], hi[7];
			for (int d = 0; d < 7; ++d) lo[d] = hi[d] = Coordinate(lights[first], d);
			float importance = 0.f;
			for (size_t i = first; i < last; ++i)
			{
				const auto& s = lights[i];
				importance = (std::max)(importance, s.importance / (s.range * s.range));
				for (int d = 0; d < 7; ++d)
				{
					const float v = Coordinate(s, d);
					lo[d] = (std::min)(lo[d], v);
					hi[d] = (std::max)(hi[d], v);
				}
			}
			for (int d = 1; d < 7; ++d)
				if (hi[d] - lo[d] > hi[g.axis] - lo[g.axis]) g.axis = d;
			const float extent = hi[g.axis] - lo[g.axis];
			g.priority = extent * extent * importance;
			return g;
		}

		static Sample Combine(const List& lights, const Group& g)
		{
			Sample result = lights[g.first];
			if (g.last == g.first + 1) return result;
			Vector3 center(0,0,0), sum(0,0,0);
			float total = 0;
			for (size_t i = g.first; i < g.last; ++i)
			{
				const auto& s = lights[i];
				if (s.importance > result.importance) result = s;
				center += s.position * s.importance;
				total += s.importance;
				sum += s.color;
			}
			center *= 1.f / total;
			// Never invent a light in the empty space between distant fixtures,
			// or combine cones shining in opposite directions.
			for (size_t i = g.first; i < g.last; ++i)
			{
				const auto& s = lights[i];
				if ((s.position - center).squaredLength() > 0.25f * result.range * result.range ||
					s.range < 0.67f * result.range || s.range > 1.5f * result.range ||
					(s.direction - result.direction).squaredLength() > 0.12f)
					return result;
			}
			result.copies = float(g.last - g.first);
			result.position = center;
			result.color = sum * (1.f / result.copies);
			return result;
		}

		// Median splits keep the scan bounded by the budget, without sorting
		// the entire scene. Compact only after reading all input groups.
		template<unsigned limit> static void Reduce(List& lights)
		{
			static_assert(limit > 0 && limit <= RoadLimit, "Invalid light budget");
			if (lights.size() <= limit) return;
			Group groups[limit];
			Sample output[limit];
			groups[0] = Measure(lights, 0, lights.size());
			unsigned count = 1;
			while (count < limit && groups[0].priority > 0)
			{
				std::pop_heap(groups, groups + count);
				const Group g = groups[--count];
				const size_t mid = g.first + (g.last - g.first) / 2;
				std::nth_element(lights.begin() + g.first, lights.begin() + mid, lights.begin() + g.last,
					[&](const Sample& a, const Sample& b) {
						for (int i = 0; i < 7; ++i)
						{
							const int d = (g.axis + i) % 7;
							float x = Coordinate(a, d), y = Coordinate(b, d);
							if (x != y) return x < y;
						}
						return a.importance > b.importance;
					});
				groups[count++] = Measure(lights, g.first, mid);
				std::push_heap(groups, groups + count);
				groups[count++] = Measure(lights, mid, g.last);
				std::push_heap(groups, groups + count);
			}
			for (unsigned i = 0; i < count; ++i) output[i] = Combine(lights, groups[i]);
			lights.assign(output, output + count);
		}

		static void LimitSources(List& lamps)
		{
			if (lamps.size() <= SourceLimit) return;
			std::nth_element(lamps.begin(), lamps.begin() + SourceLimit, lamps.end(),
				[](const Sample& a, const Sample& b) { return a.importance > b.importance; });
			lamps.resize(SourceLimit);
		}

		void Build(const std::vector<CLightObject*>& lights, float night, const Matrix4& view, const Matrix4& proj, bool tiledPoints = false)
		{
			for (auto* object : lights)
			{
				if (!object || !object->IsVisible() || (object->IsStreetLight() && night <= 0)) continue;
				const auto* light = object->GetLightParams();
				if (!light) continue;
				const auto& c = light->Diffuse;
				const float peak = (std::max)(c.r, (std::max)(c.g, c.b));
				if (peak <= 1e-4f) continue;
				const float r = light->Range;
				Sample s{object, light->Position, Vector3(c.r,c.g,c.b), Vector3(0,0,0), r, peak, 1.f,
					object->GetYaw(), object->GetBeamStrength(), light->Theta, light->Phi};
				if (light->Type == ELightType::Directional)
				{
					directional.push_back(s);
					continue;
				}
				if (r <= 0.001f) continue;
				Vector3 p;
				ParaVec3TransformCoord(&p, &s.position, &view);
				// A shaft's far rim can extend outside its surface light sphere.
				// Cull before ranking so off-screen lamps cannot exhaust the budget.
				float bound = r;
				if (object->IsBeam() && s.strength > 0 && s.phi > 0.001f)
				{
					const float angle = (std::min)(s.phi * 0.5f, 1.562f);
					bound = r / cosf(angle) + (std::max)(0.375f, r * 0.075f);
				}
				const float z = p.z + bound;
				if (proj._34 != 0 && (z <= 0 ||
					(fabsf(p.x) - bound) * fabsf(proj._11) > z * (1 + fabsf(proj._31)) ||
					(fabsf(p.y) - bound) * fabsf(proj._22) > z * (1 + fabsf(proj._32)))) continue;
				s.importance = peak * r * r / (p.squaredLength() + r * r);
				if (object->IsStreetLight())
				{
					// Road orientation is periodic over 180 degrees.
					const float yaw = s.yaw * 2;
					s.direction = Vector3(sinf(yaw), 0, cosf(yaw));
					roads.push_back(s);
					if (p.z > 0.1f && s.strength > 0 && fabsf(p.x * proj._11 + p.z * proj._31) <= p.z &&
						fabsf(p.y * proj._22 + p.z * proj._32) <= p.z)
					{
						s.importance *= s.strength;
						streaks.push_back(s);
					}
				}
				else if (light->Type == ELightType::Spot)
				{
					s.direction = object->GetLightingDirection();
					if (object->IsBeam())
					{
						beams.push_back(s);
						if (s.strength > 0 && s.phi > 0.001f)
						{
							s.importance *= s.strength;
							shafts.push_back(s);
						}
					}
					else spots.push_back(s);
				}
				else points.push_back(s);
			}
			if (!tiledPoints) Reduce<VolumeLimit>(points);
			Reduce<VolumeLimit>(spots);
			Reduce<VolumeLimit>(beams);
			Reduce<RoadLimit>(roads);
			LimitSources(streaks);
			LimitSources(shafts);
			if (shafts.size() > 8)
				std::sort(shafts.begin(), shafts.end(), [](const Sample& a, const Sample& b) {
					return a.importance > b.importance;
				});
			if (!tiledPoints) volumes.insert(volumes.end(), points.begin(), points.end());
			volumes.insert(volumes.end(), spots.begin(), spots.end());
			volumes.insert(volumes.end(), directional.begin(), directional.end());
			volumes.insert(volumes.end(), beams.begin(), beams.end());
		}
	};
}
