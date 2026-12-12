#pragma once
#include <memory>
#include <string>
namespace ParaEngine
{
class CAttributeClass;
class CMultiFrameBlockWorldRenderer;
class CBaseCamera;
class CEffectFile;
class CParaXModel;
class DistantImpostorRenderer
{
  public:
    DistantImpostorRenderer();
    ~DistantImpostorRenderer();
    static void InstallFields(CAttributeClass *fields, bool overrideFields);
    static bool PublishPackedRegion(const char *header, const std::string &records);
    static bool Supports(CParaXModel *model);
    void Reset();
    void ReleaseTextures();
    int EffectiveDistance(int requested) const;
    bool ReducedDetail() const;
    void Draw(CBaseCamera &camera, CEffectFile &fx, const Matrix4 &view, const Matrix4 &projection, float radius,
              bool layered);
    struct State;
    std::unique_ptr<State> state;
};
} // namespace ParaEngine
