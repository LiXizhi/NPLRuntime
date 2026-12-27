#pragma once
#include "VoxelSurfaceCage.h"

namespace ParaEngine { namespace RealWorld { namespace Surface
{
    // A surface hint attaches to a cell, never adds to the solid volume.
    struct FiberMark
    {
        Point p, normal;
        uint32_t color;
        bool feather;
        static bool wool(int id)
        {
            switch (id)
            {
            case 133: case 94: case 25: case 21: case 27: case 93: case 96: case 134:
            case 135: case 20: case 24: case 19: case 136: case 137: case 23: case 71:
                return true;
            default: return false;
            }
        }
        static int carpetSide(int id,int data)
        {
            // Single plate orientations in BlockCarpet.GetSideByBlockData,
            // mapped to the outward normal of the supporting solid.
            const int side[]={3,5,2,1,0,4};
            return id>=234 && id<=249 && (data&255)<6 ? side[data&255] : -1;
        }
    };

    // A temporary medial graph, independent of the authored animation rig.
    // Sections across the body give a trunk. Components of horizontal cuts
    // give distal branches and the levels at which they merge into a mass.
    struct AnimalAnatomy
    {
        enum Part { Torso, Head, Tail, Leg, Foot, Ear, Wing };
        struct Branch { Point root, middle, tip; float width; Part part; };
        std::vector<Point> spine;
        std::vector<Branch> limbs;
        int side, along, length, height, width;
        Point forward{}, across{}, up{0,1,0}, eye{};
        bool hasEyes=false, winged=false;
        float direction, hip=0, neck=0;
        static float clamp(float x) { return (std::max)(0.f,(std::min)(1.f,x)); }
        static float square(float x) { return x*x; }
        static float distance2(Point a,Point b) { auto d=a-b; return d.dot(d); }
        static uint32_t tint(uint32_t c,float light)
        {
            uint32_t out=0xff000000u;
            for (int s : {0,8,16}) out|=uint32_t((std::min)(255.f,light*((c>>s)&255)))<<s;
            return out;
        }
        static uint32_t palette(Part part)
        {
            const uint32_t colors[]={0xff31a9adu,0xffffb443u,0xff986cdbu,0xff547aeeu,
                                     0xffecc888u,0xffed7899u,0xff87cc53u};
            return colors[part];
        }
        Point point(float x,float y,float z) const
        {
            Point p{};
            p[along]=x; p.y=y; p[side]=z;
            return p;
        }
        float x(Point p) const { return p[along]; }
        float z(Point p) const { return p[side]; }
        int slice(float a) const
        {
            // Keep the index by value. Optimized MSVC can miscompile the
            // nested min/max references when inlining the wing offsets.
            int i=int(a);
            if (i<0) return 0;
            return i<length ? i : length-1;
        }

        template<class Cells>
        void trace(const Cells& cells,const int* size,const int* stride,int axis,Point eyes)
        {
            hasEyes=axis>=0;
            side=hasEyes ? axis : (size[0]>=size[2] ? 2 : 0);
            along=2-side;
            length=size[along]; height=size[1]; width=size[side];
            eye=eyes;
            auto occupied=[&](int i,int j,int k) {
                return cells[i*stride[along]+j*stride[1]+k*stride[side]].solid;
            };
            std::vector<Point> centres(length);
            std::vector<int> mass(length);
            float mean=0,total=0;
            for (int i=0;i<length;++i)
            {
                float sum=0;
                for (int j=0;j<height;++j)
                {
                    int n=0; float mid=0;
                    for (int k=0;k<width;++k) if (occupied(i,j,k)) { ++n; mid+=k+.5f; }
                    if (!n) continue;
                    // Prefer thick central runs to leg and ear tips.
                    float weight=float(n*n);
                    centres[i]=centres[i]+point(i+.5f,j+.5f,mid/n)*weight;
                    sum+=weight;
                    mass[i]+=n;
                }
                centres[i]=sum ? centres[i]*(1.f/sum) : point(i+.5f,height*.5f,width*.5f);
                mean+=mass[i]*(i+.5f); total+=mass[i];
            }
            mean/=total;
            direction=(hasEyes ? x(eye) : centres.back().y>=centres.front().y ? float(length) : 0.f)
                >=length*.5f ? 1.f : -1.f;
            forward[along]=direction; across[side]=1.f;
            for (int i=0;i<length;++i)
            {
                int a=slice(i-1.f),b=slice(i+1.f);
                Point p=(centres[a]+centres[b]+centres[i]*2.f)*.25f;
                p[along]=i+.5f;
                spine.push_back(p);
            }
            hip=mean-direction*.23f*length;
            neck=hasEyes ? x(eye)-direction*.15f*length : mean+direction*.21f*length;
            if (length<5 || width<3 || height<4) return;

            // Connected components of a cross-section, traced up from the
            // ground or down from the crown until they reach the trunk.
            struct Patch { Point p; int count; float span; };
            auto section=[&](int j) {
                std::vector<Patch> out;
                std::vector<uint8_t> open(length*width);
                for (int i=0;i<length;++i) for (int k=0;k<width;++k)
                    open[i*width+k]=occupied(i,j,k);
                for (int v=0;v<int(open.size());++v) if (open[v])
                {
                    std::vector<int> todo(1,v);
                    open[v]=0;
                    Point sum{};
                    for (size_t a=0;a<todo.size();++a)
                    {
                        int t=todo[a], i=t/width, k=t%width;
                        sum=sum+point(i+.5f,j+.5f,k+.5f);
                        for (int q : {t-1,t+1,t-width,t+width})
                            if (q>=0 && q<int(open.size()) && open[q] && std::abs(k-q%width)<=1)
                            { open[q]=0; todo.push_back(q); }
                    }
                    out.push_back({sum*(1.f/todo.size()),int(todo.size()),std::sqrt(float(todo.size()))});
                }
                return out;
            };
            auto feet=section(0);
            if (feet.size()>=2 && feet.size()<=8) for (auto& f : feet)
            {
                if (f.count>length*width*.09f || std::abs(z(f.p)-width*.5f)<.7f) continue;
                Point end=f.p;
                for (int j=1;j<height*.60f;++j)
                {
                    Point next=end;
                    float best=4.5f;
                    for (auto& p : section(j))
                    {
                        if (p.count>3*f.count+2 || (z(p.p)-width*.5f)*(z(f.p)-width*.5f)<=0) continue;
                        float d=distance2(p.p,end);
                        if (d<best) { best=d; next=p.p; }
                    }
                    if (next.y==end.y) break;
                    end=next;
                }
                Point root=spine[slice(x(end))];
                if (root.y-end.y<.4f) continue;
                root[side]=z(end)*.68f+z(root)*.32f;
                Point knee=end.y>1 ? end : (root+f.p)*.5f;
                limbs.push_back({root,knee,f.p,(std::min)(1.55f,.50f*f.span),Leg});
            }
            // Separated toes can form several islands on the ground but
            // converge on the same branch. Collapse these into one foot.
            for (size_t i=0;i<limbs.size();++i) for (size_t j=i+1;j<limbs.size();)
            {
                auto& a=limbs[i];
                auto& b=limbs[j];
                if ((z(a.tip)-width*.5f)*(z(b.tip)-width*.5f)>0 &&
                    std::abs(x(a.tip-b.tip))<.17f*length && distance2(a.tip,b.tip)<square(.34f*width))
                {
                    a.tip=(a.tip+b.tip)*.5f;
                    a.root=(a.root+b.root)*.5f;
                    a.middle=(a.middle+b.middle)*.5f;
                    limbs.erase(limbs.begin()+j);
                }
                else ++j;
            }
            int legs=int(limbs.size());
            if (hasEyes)
            {
                // Follow paired, narrow, separated islands above the eyes.
                for (int j=height-1;j>eye.y+.8f;--j)
                {
                    auto patches=section(j);
                    if (patches.size()>32) continue;
                    bool found=false;
                    for (auto& a : patches) if (z(a.p)<width*.5f-.5f &&
                        std::abs(x(a.p)-x(eye))<length*.26f && a.span<=width*.43f)
                    {
                        Point mirror=a.p;
                        mirror[side]=width-z(a.p);
                        for (auto& b : patches) if (distance2(mirror,b.p)<.75f)
                        {
                            for (auto& tip : {a,b})
                            {
                                Point base=tip.p;
                                float r=.6f;
                                for (int h=j-1;h>eye.y;--h)
                                {
                                    float best=4.1f;
                                    Point next=base;
                                    for (auto& p : section(h))
                                    {
                                        float d=distance2(p.p,base);
                                        if (d>=best || p.span>width*.47f ||
                                            (z(p.p)-width*.5f)*(z(base)-width*.5f)<=0) continue;
                                        next=p.p; best=d;
                                        r=(std::max)(r,.51f*p.span);
                                    }
                                    if (next.y==base.y) break;
                                    base=next;
                                }
                                base.y=(std::max)(eye.y+.25f,base.y-.86f);
                                if (tip.p.y-base.y<1.f) base.y=eye.y+.3f;
                                limbs.push_back({base,(base+tip.p)*.5f,tip.p,r,Ear});
                            }
                            found=true; break;
                        }
                        if (found) break;
                    }
                    if (found) break;
                }
            }
            float nose=direction>0 ? length-x(eye) : x(eye);
            winged=hasEyes && legs<=2 && int(limbs.size())==legs && eye.y>height*.62f &&
                nose>length*.18f && width>length*.34f && length>width;
            if (winged) for (int sign : {-1,1})
            {
                auto onSide=[&](float pos,float amount) {
                    Point p=spine[slice(mean-direction*length*pos)];
                    p[side]+=sign*width*amount;
                    return p;
                };
                limbs.push_back({onSide(-.01f,.27f),onSide(.13f,.43f),onSide(.32f,.28f),width*.2f,Wing});
            }
        }

        Part region(Point p) const
        {
            for (const auto& b : limbs)
            {
                auto d=p-b.root;
                if (b.part==Ear && p.y>b.root.y &&
                    square(x(d))+square(z(d))<square(b.width*2.f+1.f) && (z(p)-width*.5f)*(z(b.tip)-width*.5f)>0)
                    return Ear;
                if (b.part==Leg && p.y<b.root.y &&
                    square(x(p-b.tip))+square(z(p-b.tip))<square(b.width*1.7f+.8f))
                    return p.y<1.f ? Foot : Leg;
                if (b.part==Wing && distance2(p,b.middle)<square(b.width*1.63f)) return Wing;
            }
            if ((x(p)-neck)*direction>0 && (!hasEyes || p.y>eye.y*.63f)) return Head;
            return (x(p)-hip)*direction<0 ? Tail : Torso;
        }

        // Displacement is evaluated in the inferred limb frame. Widen the
        // proximal muscle belly and narrow the ankle. Ears flare away from
        // the median plane and taper towards their paired distal landmarks.
        Point sculpt(Point p,Point n) const
        {
            Point delta{};
            for (auto& b : limbs)
            {
                if (b.part==Leg)
                {
                    float h=b.root.y;
                    Point d=p-b.root;
                    float r=1.45f+b.width*.85f;
                    float bulge=clamp(1.f-(square(x(d))+square(z(d))*.48f)/square(r)
                        -square((d.y+.18f*h)/(.53f*h+.35f)));
                    float joint=clamp(1.f-distance2(p,b.middle)/square(b.width+1.f));
                    delta=delta+n*((.27f+.26f*b.width)*bulge*bulge+.12f*joint);
                }
                if (b.part==Ear && p.y>b.root.y && (z(p)-width*.5f)*(z(b.tip)-width*.5f)>0)
                {
                    float h=b.tip.y-b.root.y;
                    float t=clamp((p.y-b.root.y)/(h+.45f));
                    Point d=p-(b.root+(b.tip-b.root)*t);
                    float f=clamp(1.f-(square(x(d))+square(z(d)))/square(2.7f*b.width+1.f));
                    float sign=z(b.tip)>width*.5f ? 1.f : -1.f;
                    float curl=4.f*t*(1.f-t);
                    // Cup the front of the pinna. The outer rim stays raised.
                    float bowl=clamp(1.f-square(z(d)/b.width))*clamp(n.dot(forward)*2.f);
                    delta=delta+(up*(.55f+.09f*h)+across*(sign*(.38f+.10f*h))-
                         forward*(.14f*h)-point(x(d)*.30f,0,z(d)*.30f))*(t*f)
                         -forward*(.28f*b.width*curl*bowl*f);
                }
            }
            return p+delta;
        }
    };
}}}
