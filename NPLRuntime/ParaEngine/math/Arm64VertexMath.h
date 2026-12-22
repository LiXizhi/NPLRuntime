#pragma once

#if defined(__linux__) && defined(__aarch64__) && defined(__ARM_NEON) && !defined(ANDROID)
#include <arm_neon.h>
#define PARA_LINUX_ARM64_VERTEX_MATH 1

namespace ParaEngine
{
	namespace Arm64VertexMath
	{
		// Helper and attachment bones can extend a skeleton beyond the
		// vertex shader palette. Rigid passes also read the primary index
		// when its weight is zero. Never truncate an active influence.
		template<class Vertex>
		inline bool FitsSkinPalette(const Vertex* vertices, unsigned count, unsigned limit)
		{
			if (!vertices || !count || !limit) return false;
			for (unsigned i = 0; i < count; ++i)
			{
				const auto& v = vertices[i];
				if (v.bones[0] >= limit) return false;
				for (unsigned j = 1; j < 4; ++j)
					if (v.weights[j] && v.bones[j] >= limit) return false;
			}
			return true;
		}

		// The engine uses row vectors. Only read complete matrix rows, never
		// four floats from a packed three-component vertex.
		inline float32x4_t Direction(const float m[4][4], float x, float y, float z)
		{
			const auto xy = vfmaq_n_f32(vmulq_n_f32(vld1q_f32(m[0]), x), vld1q_f32(m[1]), y);
			return vfmaq_n_f32(xy, vld1q_f32(m[2]), z);
		}

		inline float32x4_t Point(const float m[4][4], float x, float y, float z)
		{
			return vaddq_f32(Direction(m, x, y, z), vld1q_f32(m[3]));
		}

		inline float32x4_t Project(const float m[4][4], float x, float y, float z)
		{
			const auto p = Point(m, x, y, z);
			return vdivq_f32(p, vdupq_laneq_f32(p, 3));
		}

		inline float TileMax(const float* first, int stride)
		{
			const auto a = vmaxq_f32(vld1q_f32(first), vld1q_f32(first + stride));
			const auto b = vmaxq_f32(vld1q_f32(first + 2 * stride), vld1q_f32(first + 3 * stride));
			return vmaxvq_f32(vmaxq_f32(a, b));
		}
	}
}
#endif
