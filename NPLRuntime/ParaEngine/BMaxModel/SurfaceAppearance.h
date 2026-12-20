#pragma once
#include "ModelAppearance.h"
#include "VoxelSurfaceCage.h"

namespace ParaEngine { namespace RealWorld { namespace Surface
{
    // Retain the drawing's pigment. Bake a weak, object-space variation for
    // ordinary block shaders, which have no coat/scale passes. No texture,
    // time-dependent noise, UV atlas or global shader change is required.
    inline void finishVertex(Vertex& vertex,int finish,int detail)
    {
        if (!detail || finish==Appearance::Inherit || finish==Appearance::Plain) return;
        const Point& p=vertex.p;
        const Point& n=vertex.n;
        float variation=0;
        if (finish==Appearance::Coat)
        {
            float grain=std::sin(13.7f*p.x+6.1f*p.y+16.9f*p.z+1.7f*std::sin(p.y*3.f));
            variation=.065f*grain+.04f*std::sin(22.4f*p.z-8.3f*p.x+3.2f*p.y);
        }
        else if (finish==Appearance::Scales)
        {
            float y=p.y*.83f;
            float x=((std::abs(n.x)>std::abs(n.z) ? p.z : p.x)+.7f*p.y)*.82f;
            float u=std::cos(6.2831853f*x);
            float arc=std::cos(6.2831853f*y+1.3f*u);
            variation=.13f*arc+.06f*u;
        }
        else if (finish==Appearance::Paint)
            variation=.04f*n.y+.035f*std::sin(p.y*1.4f+n.y);
        const float gain=1.f+variation*(detail*.01f);
        uint32_t paint=vertex.color&0xff000000u;
        for (int b=0;b<24;b+=8)
            paint|=(std::min)(255u,uint32_t(((vertex.color>>b)&255)*gain+.5f))<<b;
        vertex.color=paint;
    }

    template<class Emit>
    int buildCage(const std::vector<Face>& faces,Style style,Emit emit,int budget,const Appearance* plan)
    {
        if (!plan || !plan->finish || !plan->detail || plan->finish==Appearance::Plain)
            return Cage(faces).build(style,emit,budget);
        return Cage(faces).build(style,[&](Vertex a,Vertex b,Vertex c,Vertex d,int material) {
            if (!material) for (auto* v : {&a,&b,&c,&d}) finishVertex(*v,plan->finish,plan->detail);
            emit(a,b,c,d,material);
        },budget);
    }
}}}
