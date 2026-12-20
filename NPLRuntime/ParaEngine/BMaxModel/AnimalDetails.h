#pragma once
#include "AnimalAnatomy.h"

namespace ParaEngine { namespace RealWorld { namespace Surface
{
    // Closed swept patches, generated only on the reconstruction worker.
    // Each patch follows the same joint weights as its attachment.
    template<class Quad>
    class AnimalDetails
    {
        using Graph=AnimalAnatomy;
        const Graph& g;
        std::vector<Vertex>& mesh;
        std::vector<Quad>& quads;
        int body,limit;
        enum Shape { Bone, Joint, Claw, Feather, Tuft };

        int closest(Point p,Point normal,float range) const
        {
            int ix=-1;
            float best=range*range;
            for (int i=0;i<body;++i)
            {
                if (normal.dot(mesh[i].n)<.3f && normal.dot(normal)>.01f) continue;
                float d=Graph::distance2(p,mesh[i].p);
                if (d<best) { best=d; ix=i; }
            }
            return ix;
        }

        void sweep(Vertex seed,Point a,Point b,Point outward,float radius,float thick,
                   float arch,Shape shape,uint32_t paint)
        {
            int steps=shape==Bone ? 2 : shape==Tuft ? 3 : shape==Feather ? 7 : 5;
            if (int(quads.size())+steps*4+2>limit || Graph::distance2(a,b)<.0001f) return;
            int start=int(mesh.size());
            Point t=(b-a).unit(g.forward);
            Point u=outward.cross(t).unit({});
            if (u.dot(u)<.1f) u=(std::abs(t.x)<.7f ? Point{1,0,0} : Point{0,0,1}).cross(t).unit(g.up);
            Point n=t.cross(u);
            for (int j=0;j<=steps;++j)
            {
                float f=float(j)/steps, y=4.f*f*(1-f);
                float w=1.f,light=1.f;
                if (shape==Joint) w=std::sqrt(.08f+y);
                if (shape==Claw) { w=1.02f-.95f*f; light=.68f+.5f*f; }
                if (shape==Tuft) { w=1.04f-f; light=.76f+.50f*f; }
                if (shape==Feather)
                {
                    w=(.10f+.9f*std::sqrt(y))*(1.16f-.34f*f);
                    light=.64f+.42f*f;
                }
                Point centre=a+(b-a)*f+n*(arch*y);
                for (int k=0;k<4;++k)
                {
                    Point axis=k==0 ? u : k==1 ? n : k==2 ? u*(-1.f) : n*(-1.f);
                    Vertex v=seed;
                    v.p=centre+axis*((k%2 ? thick : radius)*w);
                    v.n=(axis+t*(j==0 ? -.6f : j==steps ? .6f : 0.f)).unit(axis);
                    float shade=light;
                    if (shape==Feather)
                    {
                        shade*=k==1 ? 1.26f : k==0 ? .88f : .66f;
                        if (j==steps-1) shade*=1.14f;
                        v.n=(axis+t*(j==0 ? -.5f : j==steps ? .5f : 0.f)).unit(axis);
                    }
                    v.color=Graph::tint(paint,shade);
                    mesh.push_back(v);
                }
                if (!j) continue;
                int o=start+(j-1)*4;
                for (int k=0;k<4;++k)
                {
                    int l=(k+1)%4;
                    quads.push_back({{o+k,o+l,o+l+4,o+k+4}});
                }
            }
            int end=start+4*steps;
            quads.push_back({{start+3,start+2,start+1,start}});
            quads.push_back({{end,end+1,end+2,end+3}});
        }

        void line(Point a,Point b,uint32_t color,float scale)
        {
            Vertex base{};
            base.weights[0]=255;
            sweep(base,a,b,g.up,scale,scale,0,Bone,color);
            sweep(base,b-g.up*(1.8f*scale),b+g.up*(1.8f*scale),g.forward,
                1.8f*scale,1.8f*scale,0,Joint,0xfffff4ccu);
        }

        void plumage(Vertex seed,float size,uint32_t color,bool longVane)
        {
            // Fan out the flight feathers away from the main axis. Root
            // positions, direction and colour stay in the drawing's frame.
            float level=Graph::clamp(seed.p.y/g.height);
            Point t=g.forward*(-1.f)-g.up*((longVane ? .66f : .38f)-level*.43f);
            t=(t-seed.n*t.dot(seed.n)*.83f).unit(g.forward*(-1.f));
            Point start=seed.p-seed.n*(.13f*size);
            Point tip=seed.p+t*(size*(longVane ? 4.05f : 2.28f))+seed.n*(.14f*size);
            sweep(seed,start,tip,seed.n,.58f*size,.105f*size,.21f*size,Feather,color);
        }

    public:
        AnimalDetails(const Graph& graph,std::vector<Vertex>& vertices,std::vector<Quad>& faces,int maxQuads,int count=0)
            : g(graph),mesh(vertices),quads(faces),body(count),limit(maxQuads) {}

        void skeleton()
        {
            mesh.clear();
            quads.clear();
            float r=(std::max)(.13f,.011f*g.length);
            int last=0;
            for (int i=1;i<g.length;++i)
            {
                bool anchor=false;
                for (const auto& b : g.limbs) anchor|=i==g.slice(g.x(b.root));
                if (!anchor && i-last<g.length/10 && i+1<g.length) continue;
                line(g.spine[last],g.spine[i],Graph::palette(g.region(g.spine[i])),r);
                last=i;
            }
            for (const auto& b : g.limbs)
            {
                uint32_t c=Graph::palette(b.part);
                line(g.spine[g.slice(g.x(b.root))],b.root,c,r);
                line(b.root,b.middle,c,r);
                line(b.middle,b.tip,c,r);
                if (b.part==Graph::Leg) line(b.tip,b.tip+g.forward*b.width,Graph::palette(Graph::Foot),r);
            }
        }

        void decorate(const std::vector<FiberMark>& marks,Point origin,int detail=60)
        {
            const float fullness=.7f+.005f*detail;
            for (auto& b : g.limbs) if (b.part==Graph::Leg && g.hasEyes)
            {
                Point to=b.tip+g.forward*(b.width*.8f);
                int k=closest(to,g.forward,b.width+1.6f);
                if (k<0) continue;
                Vertex seed=mesh[k];
                float s=(std::min)(1.25f,b.width+.28f);
                if (seed.p.y>s*.84f) continue;
                for (int j=-1;j<=1;++j)
                {
                    Point p=seed.p-g.forward*(.34f*s)+g.across*(j*.25f*s);
                    p.y=(std::max)(.22f*s,(std::min)(p.y,.42f*s));
                    Point tip=p+g.forward*((1.f-.11f*std::abs(j))*s)+g.across*(j*.12f*s);
                    tip.y=.045f*s;
                    sweep(seed,p,tip,g.up,.16f*s,.16f*s,.075f*s,Claw,0xffead8adu);
                }
            }
            // Pin explicit marks before distributing inferred wing coverts.
            // A carpet is a placement cue. Its normal comes from the plate.
            int feathers=0,tufts=0,scans=0;
            for (const auto& m : marks)
            {
                if (m.feather ? feathers>=180 : tufts>=150) continue;
                if (++scans>600) break;
                int k=closest(m.p-origin,m.normal,1.45f);
                if (k<0) continue;
                Vertex v=mesh[k];
                if (m.feather)
                {
                    plumage(v,1.06f*fullness,m.color,true);
                    ++feathers;
                }
                else
                {
                    Point t=(g.forward-v.n*g.forward.dot(v.n)).unit(g.up);
                    Point base=v.p-v.n*.12f;
                    sweep(v,base,base+(v.n*.48f-t*.58f-g.up*.21f)*fullness,v.n,.28f,.17f,.08f,Tuft,v.color);
                    ++tufts;
                }
            }
            if (!g.winged || feathers) return;
            float pitch=(std::max)(.84f,g.width*.073f);
            // Take one exposed surface sample per staggered projected bin.
            // Deterministic ordering is independent of the hash table of blocks.
            int cols=int(g.length/pitch)+3,rows=int(g.height/pitch)+3;
            std::vector<int> bins(cols*rows*2,-1);
            for (int k=0;k<body;++k)
            {
                auto& v=mesh[k];
                if (std::abs(g.z(v.n))<.50f || g.region(v.p)!=Graph::Wing) continue;
                int j=int(v.p.y/pitch)+1;
                int i=int(g.x(v.p)/pitch+.5f*(j&1))+1;
                if (i<0 || j<0 || i>=cols || j>=rows) continue;
                int& hit=bins[(j*cols+i)*2+(g.z(v.n)>0)];
                if (hit<0 || std::abs(g.z(v.n))>std::abs(g.z(mesh[hit].n))) hit=k;
            }
            for (int ix : bins) if (ix>=0 && feathers<180)
            {
                Vertex seed=mesh[ix];
                float t=(g.x(seed.p)-g.hip)*g.direction/g.length;
                plumage(seed,pitch*fullness,seed.color,t<.14f);
                ++feathers;
            }
        }
    };
}}}
