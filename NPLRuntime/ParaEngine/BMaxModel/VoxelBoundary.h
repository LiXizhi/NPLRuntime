#pragma once
#include "VoxelSurfaceCage.h"

namespace ParaEngine { namespace RealWorld { namespace Surface
{
    // The editor coalesces same-colour runs. A coarse leaf can be only
    // partly covered by its neighbours. Recompute its exposed unit faces
    // from the occupied children, independent of the draw-time face masks.
    // Larger grids retain the sparse renderer.
    template<class Chunks>
    bool voxelBoundary(Chunks& chunks,std::vector<Face>& out,int& depth)
    {
        struct Leaf { int x,y,z,level; uint32_t color; };
        std::vector<Leaf> leaves;
        int visited=0,level=0;
        auto collect=[&](auto& visit,auto& node,int x,int y,int z,int d)->bool {
            if (d>6 || ++visited>32768 || leaves.size()>65536) return false;
            uint32_t color=node.GetColor32()|0xff000000u;
            if (node.IsLeaf() && node.IsSolid())
            {
                leaves.push_back({x,y,z,d,color});
                return true;
            }
            for (int i=0;i<8;++i)
            {
                int a=2*x+(i&1),b=2*y+((i>>1)&1),c=2*z+(i>>2);
                if (node.IsChildAt(i))
                {
                    size_t k=node.GetBaseChunkOffset(),j=node.childOffsets[i];
                    if (k>=chunks.size() || j>=chunks[k].size() ||
                        !visit(visit,chunks[k][j],a,b,c,d+1)) return false;
                }
                else if (node.IsBlockAt(i)) leaves.push_back({a,b,c,d+1,color});
            }
            return true;
        };
        if (chunks.empty() || chunks[0].empty() || !collect(collect,chunks[0][0],0,0,0,0)) return false;
        for (auto& l : leaves) level=(std::max)(level,l.level);
        if (level>6 || leaves.empty()) return false;
        int n=1<<level, row=n+2, layer=row*row;
        const int step[]={-1,1,-row,row,-layer,layer};
        std::vector<uint32_t> grid(row*layer);
        auto index=[&](int x,int y,int z){ return x+1+(y+1)*row+(z+1)*layer; };
        for (auto& l : leaves)
        {
            int w=1<<(level-l.level);
            for (int z=l.z*w;z<(l.z+1)*w;++z) for (int y=l.y*w;y<(l.y+1)*w;++y)
                std::fill_n(grid.begin()+index(l.x*w,y,z),w,l.color);
        }
        std::vector<Face> faces;
        for (int z=0;z<n;++z) for (int y=0;y<n;++y) for (int x=0;x<n;++x)
        {
            int i=index(x,y,z);
            if (!grid[i]) continue;
            for (int side=0;side<6;++side) if (!grid[i+step[side]])
            {
                if (faces.size()>=MaxFaces) return false;
                faces.push_back({{x,y,z},grid[i],uint8_t(side),0,0});
            }
        }
        out.swap(faces);
        depth=level;
        return true;
    }
}}}
