#pragma once

namespace ParaEngine
{
	class CFaceGroup;
	class CFaceGroupInstance;
	struct ModelVertex;
	struct mesh_vertex_normal;

	// Sorted faces are built once per model, but transformed for each draw.
	namespace SoftwareSkinning
	{
		void AppendFaceVertex(CFaceGroup& group, const ModelVertex& vertex, unsigned boneCount);
		void FillFaceVertices(const CFaceGroupInstance& instance, int first, int count, mesh_vertex_normal* output);
	}
}
