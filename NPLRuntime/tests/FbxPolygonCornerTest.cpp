#include <assimp/Importer.hpp>
#include <assimp/scene.h>
#include <array>
#include <cstdio>
#include <string>

// Two triangles with a loose edge and a point between them. UVs are indexed,
// while the direct normals contain entries for the triangles only.
static bool CheckImport(const char* uvIndices, const std::array<int, 9>& expectedU) {
    std::string fbx = R"(; FBX 7.4.0 project file
FBXHeaderExtension: { FBXVersion: 7400 }
Objects: {
    Geometry: 1, "Geometry::Mesh", "Mesh" {
        Vertices: *12 { a: 0,0,0, 1,0,0, 0,1,0, 1,1,0 }
        PolygonVertexIndex: *9 { a: 0,1,-3, 2,-4, -1, 1,3,-3 }
        LayerElementNormal: 0 {
            MappingInformationType: "ByPolygonVertex"
            ReferenceInformationType: "Direct"
            Normals: *18 { a: 0,0,1, 0,0,1, 0,0,1, 0,1,0, 0,1,0, 0,1,0 }
        }
        LayerElementUV: 0 {
            MappingInformationType: "ByPolygonVertex"
            ReferenceInformationType: "IndexToDirect"
            UV: *8 { a: 1,0, 2,0, 3,0, 4,0 }
            UVIndex: )";
    fbx += uvIndices;
    fbx += R"(
        }
        Layer: 0 {
            LayerElement: { Type: "LayerElementNormal" TypedIndex: 0 }
            LayerElement: { Type: "LayerElementUV" TypedIndex: 0 }
        }
    }
    Model: 2, "Model::Mesh", "Mesh" { Version: 232 }
}
Connections: {
    C: "OO",1,2
    C: "OO",2,0
}
)";
    Assimp::Importer importer;
    const aiScene* scene = importer.ReadFileFromMemory(fbx.data(), fbx.size(), 0, "fbx");
    if (!scene || scene->mNumMeshes != 1) {
        std::fprintf(stderr, "FBX import failed: %s\n", importer.GetErrorString());
        return false;
    }
    const aiMesh& mesh = *scene->mMeshes[0];
    if (mesh.mNumVertices != expectedU.size() || mesh.mNumFaces != 4 ||
            !mesh.HasTextureCoords(0) || !mesh.HasNormals()) {
        return false;
    }
    for (unsigned int i = 0; i < mesh.mNumVertices; ++i) {
        const aiVector3D normal(0, i >= 6 ? 1 : 0, i < 3 ? 1 : 0);
        if (mesh.mTextureCoords[0][i].x != expectedU[i] || mesh.mNormals[i] != normal) {
            std::fprintf(stderr, "Incorrect attributes at corner %u for UVIndex %s\n", i, uvIndices);
            return false;
        }
    }
    return true;
}

int main() {
    const bool compact = CheckImport("*6 { a: 0,1,2, 1,-1,3 }", {{1,2,3, 0,0, 0, 2,0,4}});
    const bool complete = CheckImport("*9 { a: 0,1,2, 2,3, 0, 1,-1,3 }", {{1,2,3, 3,4, 1, 2,0,4}});
    const bool unexpected = CheckImport("*5 { a: 0,1,2,1,3 }", {{0,0,0, 0,0, 0, 0,0,0}});
    return compact && complete && unexpected ? 0 : 1;
}
