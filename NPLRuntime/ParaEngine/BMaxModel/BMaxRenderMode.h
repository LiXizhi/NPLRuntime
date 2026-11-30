#pragma once
#include <string>
#include "util/StringHelper.h"

namespace ParaEngine
{
    enum class BMaxRenderMode { FileDefault, Standard, MarchingCubes };

    // A bare BMax key always identifies the standard mesh.
    inline bool IsBMaxPath(const std::string& path, size_t end)
    {
        if (end < 5)
            return false;
        auto ext = path.substr(end - 5, 5);
        StringHelper::make_lower(ext);
        return ext == ".bmax";
    }

    BMaxRenderMode ReadBMaxFileRenderMode(const std::string& filename);

    // Only a fragment on a BMax asset selects a mesh variant.
    inline BMaxRenderMode GetBMaxRenderMode(const std::string& path)
    {
        const auto fragment = path.rfind('#');
        if (fragment == std::string::npos || !IsBMaxPath(path, fragment))
            return BMaxRenderMode::FileDefault;
        if (path.compare(fragment, std::string::npos, "#marching_cubes") == 0)
            return BMaxRenderMode::MarchingCubes;
        if (path.compare(fragment, std::string::npos, "#standard") == 0)
            return BMaxRenderMode::Standard;
        return BMaxRenderMode::FileDefault;
    }
}
