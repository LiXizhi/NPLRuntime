#pragma once
#include <cstdint>
#include <string>
#include <vector>

namespace ParaEngine { namespace RealWorld
{
    // Small data-only contract between the appearance editor and a meshing
    // worker. Positions are half-open boxes in the occupied bounds, so they
    // survive octree compression, BMax pivots and instance scaling.
    struct Appearance
    {
        enum Kind { Original, Automatic, Rigid, Smooth, Creature };
        enum Finish { Inherit, Coat, Scales, Paint, Plain };
        enum Eyes { None, Detect, Marked };
        enum Role { Eye=1, Fur, Feather, Skin, Scale };
        struct Region
        {
            int role, low[3], high[3];
            bool contains(int x,int y,int z,const int size[3]) const
            {
                int cell[3]={x,y,z};
                for (int a=0;a<3;++a)
                {
                    int p=512*(2*cell[a]+1);
                    if (p<low[a]*size[a] || p>=high[a]*size[a]) return false;
                }
                return true;
            }
        };
        int kind=Automatic, finish=Inherit, eyes=Detect, eyeSize=100, iris=0xac7136;
        int relief=70, detail=60;
        std::vector<Region> regions;

        // R1 kind finish eyes eyeSize iris relief detail count [role x0 y0 z0 x1 y1 z1]...
        // Reject malformed/truncated input as a whole. No model paths, code,
        // arbitrary material names or unbounded AI output cross this boundary.
        static bool parse(const std::string& text,Appearance& out)
        {
            if (text.size()>1536 || text.compare(0,3,"R1 ")!=0) return false;
            size_t i=2;
            auto number=[&](int& dst,int lo,int hi) {
                if (i>=text.size() || text[i++]!=' ') return false;
                size_t start=i;
                int n=0;
                while (i<text.size() && text[i]>='0' && text[i]<='9')
                {
                    n=n*10+(text[i++]-'0');
                    if (n>hi || i-start>8) return false;
                }
                if (i==start || n<lo) return false;
                dst=n; return true;
            };
            Appearance a;
            int count=0, anchors=0;
            if (!number(a.kind,0,Creature) || !number(a.finish,0,Plain) || !number(a.eyes,0,Marked) ||
                !number(a.eyeSize,40,160) || !number(a.iris,0,0xffffff) ||
                !number(a.relief,0,100) || !number(a.detail,0,100) || !number(count,0,32)) return false;
            for (int k=0;k<count;++k)
            {
                Region r{};
                if (!number(r.role,Eye,Scale)) return false;
                for (int& v : r.low) if (!number(v,0,1023)) return false;
                for (int axis=0;axis<3;++axis)
                    if (!number(r.high[axis],r.low[axis]+1,1024)) return false;
                if (r.role==Eye) ++anchors;
                a.regions.push_back(r);
            }
            if (i!=text.size() || (a.eyes==Marked ? anchors!=2 : anchors!=0) ||
                ((count || a.eyes==Marked) && a.kind!=Creature)) return false;
            out=a;
            return true;
        }
    };
}}
