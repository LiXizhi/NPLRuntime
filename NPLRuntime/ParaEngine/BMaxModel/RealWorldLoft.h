#pragma once
#include "VoxelSurfaceCage.h"
#include <sstream>
#include <locale>

namespace ParaEngine { namespace RealWorld { namespace Surface
{
    // A profile describes a few cross-sections in bind space. NPL owns the
    // drawings and paint. Workers only interpolate, shade and index the rings.
    struct Loft
    {
        struct Ring
        {
            Point center;
            float height, width;
            uint32_t upper, lower;
            int bone;
        };
        bool additive = false, coated = false, scales = false, spines = false;
        std::vector<Vertex> vertices;
        std::vector<uint16_t> indices[3];

        static float spline(float a, float b, float c, float d, float t)
        {
            return b + t*.5f*((c-a)+t*((2.f*a-5.f*b+4.f*c-d)+t*(3.f*(b-c)+d-a)));
        }
        static float mix(float a, float b, float t) { return a+(b-a)*t; }
        static uint32_t pigment(const Ring& a, const Ring& b, float t, float upper, float light, int mat)
        {
            uint32_t color = mat == 2 ? 0x74000000u : 0xff000000u;
            for (int c : {0,8,16})
            {
                float x = mix(float((a.lower>>c)&255),float((a.upper>>c)&255),upper);
                float y = mix(float((b.lower>>c)&255),float((b.upper>>c)&255),upper);
                color |= uint32_t((std::min)(255.f,mix(x,y,t)*light+.5f))<<c;
            }
            return color;
        }
        static float random01(uint32_t i)
        {
            i ^= i >> 16; i *= 0x7feb352du; i ^= i>>15; i *= 0x846ca68bu; i ^= i>>16;
            return float(i&65535u)/65535.f;
        }

        struct Coat
        {
            int first, last, sides, finish;
            struct Section { Point center; float radius; };
            std::vector<Section> sections;
        };

        // Irregular clumps on the hide itself. Wrap just the azimuthal
        // coordinate so the fleece has no meridian seam at the first vertex.
        static float fleece(int j, int k, int sides)
        {
            const int wrap = (std::max)(3,sides/4);
            const float x = j*.281f, y = float(k*wrap)/sides;
            float nearest = 1.f;
            for (int u=int(x)-1; u<=int(x)+1; ++u)
                for (int v=int(y)-1; v<=int(y)+1; ++v)
                {
                    unsigned seed = 97u*unsigned(u+1) + 2u*unsigned((v+wrap)%wrap);
                    float dx = x-u-.09f-.82f*random01(seed);
                    float dy = y-v-.09f-.82f*random01(seed+1);
                    nearest = (std::min)(nearest,dx*dx+dy*dy);
                }
            return 1.f/(1.f+3.6f*nearest);
        }

        static uint32_t tint(uint32_t color, float light)
        {
            uint32_t result = color & 0xff000000u;
            for (int shift : {0,8,16})
                result |= uint32_t((std::min)(255.f,float((color>>shift)&255u)*light+.5f)) << shift;
            return result;
        }

        static void dye(Vertex& v, uint32_t rgb, float amount)
        {
            float w = (std::min)(1.f,(std::max)(0.f,amount));
            w=w*w*(3.f-2.f*w);
            uint32_t color=v.color&0xff000000u;
            for (int k : {0,8,16})
                color|=uint32_t(mix(float((v.color>>k)&255),float((rgb>>k)&255),w)+.5f)<<k;
            v.color=color;
        }

        // Difference of nearest two distances in a jittered 3D lattice.
        // Local coordinates keep the edge continuous around the spine and
        // across overlapping parts without UVs, texture atlases or seams.
        static float cellMargin(Point p)
        {
            int x=int(std::floor(p.x)), y=int(std::floor(p.y)), z=int(std::floor(p.z));
            float a=8.f,b=8.f;
            for (int i=x-1; i<=x+1; ++i) for (int j=y-1; j<=y+1; ++j) for (int k=z-1; k<=z+1; ++k)
            {
                unsigned seed=unsigned(i)*73856093u ^ unsigned(j)*19349663u ^ unsigned(k)*83492791u;
                Point d{p.x-i-.18f-.64f*random01(seed),p.y-j-.18f-.64f*random01(seed+1),
                    p.z-k-.18f-.64f*random01(seed+2)};
                float distance=d.dot(d);
                if (distance<a) { b=a; a=distance; }
                else if (distance<b) b=distance;
            }
            return std::sqrt(b)-std::sqrt(a);
        }

        // Repeated stripes or patches sampled once in the original drawing
        // coordinates. Cap both shape count and total work for custom input.
        bool patterns(std::istream& in, const std::vector<int>& offsets, Point origin, float unit)
        {
            int count;
            if (!(in>>count) || count<1 || count>32 || unit<1.e-6f) return false;
            int budget=32768;
            for (int i=0; i<count; ++i)
            {
                int target,kind;
                unsigned rgb;
                Point freq;
                float width,bend,phase,low,high;
                if (!(in>>target>>rgb>>kind>>freq.x>>freq.y>>freq.z>>width>>bend>>phase>>low>>high) ||
                    target<1 || target>=int(offsets.size()) || rgb>0xffffffu || (kind!=1 && kind!=2) ||
                    !(freq.dot(freq)>0 && freq.dot(freq)<=256.f && width>0 && width<1.f && bend>=0 && bend<=1.f &&
                    std::abs(phase)<=1024.f && low<high && low>=-10000.f && high<=10000.f)) return false;
                budget -= offsets[target]-offsets[target-1];
                if (budget<0) return false;
                for (int j=offsets[target-1]; j<offsets[target]; ++j)
                {
                    auto& v=vertices[j];
                    Point p=v.p*(1.f/unit)+origin;
                    if (!(p.dot(p)<1.e10f)) return false;
                    float mask=(std::min)(p.y-low,high-p.y);
                    if (mask<=0) continue;
                    float w;
                    if (kind==1)
                    {
                        // A mirrored transverse term lets a tapered band
                        // run down both cheeks or fork across a shoulder.
                        p.z=std::abs(p.z);
                        float curl=.56f*std::sin(1.04f*p.y+.692f*p.x) + .32f*std::sin(1.738f*p.x-.538f*p.z)
                            + .137f*std::sin(2.64f*p.y-.42f*p.x+.93f*p.z);
                        float t=p.dot(freq)+bend*curl+phase;
                        w=.5f+6.7f*(width*.5f-std::abs(t-std::floor(t+.5f)));
                    }
                    else
                    {
                        Point q{p.x*freq.x+bend*std::sin(p.y)+phase,p.y*freq.y+bend*std::sin(p.z),
                            p.z*freq.z+bend*std::sin(p.x)};
                        w=.5f+9.f*(cellMargin(q)-width);
                    }
                    dye(v,tint(rgb,.965f+.07f*random01(j*59u)),w*(std::min)(1.f,mask*1.33f));
                }
            }
            return true;
        }

        // Project the original drawing's coloured volumes onto a specific
        // surface before grooming. Thin stripes no longer need extra geometry
        // and the paint moves with blended skin weights, including on fins.
        bool paint(std::istream& in, const std::vector<int>& offsets, Point origin, float unit, bool optional)
        {
            int count;
            if (!(in>>count) || count<(optional ? 0 : 1) || count>128 || unit<1.e-6f) return false;
            for (int i=0; i<count; ++i)
            {
                int target;
                unsigned rgb;
                Point center, radius;
                float square;
                if (!(in>>target>>rgb>>center.x>>center.y>>center.z>>radius.x>>radius.y>>radius.z>>square)
                    || target<1 || target>=int(offsets.size()) || rgb>0xffffffu
                    || !(center.dot(center)<1.e8f) || !(square>=0 && square<=1)) return false;
                for (int d=0; d<3; ++d)
                {
                    if (!(radius[d]>=.001f && radius[d]<=1024.f)) return false;
                    radius[d]=1.f/(unit*radius[d]);
                }
                center=(center-origin)*unit;
                for (int j=offsets[target-1]; j<offsets[target]; ++j)
                {
                    Vertex& v=vertices[j];
                    Point d=v.p-center;
                    d.x*=radius.x; d.y*=radius.y; d.z*=radius.z;
                    float largest=(std::max)({d.x*d.x,d.y*d.y,d.z*d.z});
                    if (largest>=1.36f) continue;
                    float distance=mix(d.dot(d),largest,square);
                    const uint32_t pigment=tint(rgb,.95f+.1f*random01(j*31u+17u));
                    dye(v,pigment,(1.36f-distance)*1.52f);
                }
            }
            return true;
        }

        // Blend coat normals at overlapping shoulders and necks in bind pose.
        // The original animation still owns the joint, including its full range.
        void comb(const std::vector<Coat>& coats, int total)
        {
            float size = 0;
            for (const auto& coat : coats)
                for (const auto& r : coat.sections) size = (std::max)(size,r.radius);
            if (size<1.e-5f) return;
            for (const auto& coat : coats)
            {
                for (int i=coat.first; i<coat.last; ++i)
                {
                    auto& v = vertices[i];
                    Point n = v.n;
                    float shadow = 0;
                    for (const auto& other : coats)
                    {
                        if (&other==&coat) continue;
                        float closest = 3.f;
                        Point offset{};
                        for (const auto& r : other.sections)
                        {
                            const auto d = v.p-r.center;
                            float d2 = d.dot(d);
                            if (d2 >= closest*r.radius*r.radius) continue;
                            closest = d2/(r.radius*r.radius);
                            offset = d;
                        }
                        if (closest>=3.f) continue;
                        Point away = offset.unit(v.n);
                        float facing = v.n.dot(away);
                        float proximity = (3.f-closest)*.5f;
                        shadow = (std::max)(shadow,-facing*proximity);
                        if (facing>-.25f) n = n + away*(proximity*.72f);
                    }
                    v.n = n.unit(v.n);
                    v.color = tint(v.color,1.f-.18f*shadow);
                }
            }

            // Seed tapered locks by surface area. Root and tip follow the
            // same bone. Avoid bridging a hinge or putting hair on glass.
            for (const auto& coat : coats) spines |= coat.finish==6;
            // A quill has three facets. Reserve its full index cost even
            // for mixed coats so an arbitrary stream cannot overflow.
            int remaining = spines ? (std::min)(2200,(65532-total)/9)
                                   : (std::min)(900,(65532-total)/3);
            if (remaining<=0) return;
            float area=0;
            auto scatter = [&](bool emit) {
                float acc = 0, step = area/remaining;
                for (const auto& coat : coats)
                    for (int i=coat.first; i<coat.last-coat.sides; ++i)
                    {
                        int next = i+1-(((i-coat.first+1)%coat.sides)==0 ? coat.sides : 0);
                        const Vertex a=vertices[i], b=vertices[next], c=vertices[i+coat.sides], d=vertices[next+coat.sides];
                        if (a.weights[0]!=255 || b.weights[0]!=255 || c.weights[0]!=255 || d.weights[0]!=255 ||
                            a.bones[0]!=b.bones[0] || a.bones[0]!=c.bones[0] || a.bones[0]!=d.bones[0]) continue;
                        Point across=b.p-a.p, along=c.p-a.p;
                        Point cross=across.cross(along);
                        float weight=std::sqrt(cross.dot(cross));
                        if (coat.finish==6) weight*=a.n.y<-.37f ? 0.f : 4.f;
                        if (!emit) { area+=weight; continue; }
                        acc+=weight;
                        while (acc>=step && remaining>0)
                        {
                            acc-=step;
                            uint32_t seed=uint32_t(remaining--)*7;
                            float x=random01(seed), y=random01(seed+1);
                            float diag = (std::min)(x,y);
                            Point root=a.p+across*(x-diag)+along*(y-diag)+(d.p-a.p)*diag;
                            Point n=(a.n+(b.n-a.n)*(x-diag)+(c.n-a.n)*(y-diag)+(d.n-a.n)*diag).unit(a.n);
                            Point flow={-.8f,-.54f+random01(seed+2)*.36f,(random01(seed+3)-.5f)*.44f};
                            Point side=n.cross(flow).unit(across.unit({1,0,0}));
                            Point sweep=side.cross(n);
                            float length=(.052f+.053f*random01(seed+4))*size;
                            Point tip=root+(sweep+n*.42f)*length;
                            Vertex lock=a;
                            lock.n=n;
                            lock.color=tint(a.color,.86f+.27f*random01(seed+5));
                            if (coat.finish==6)
                            {
                                // Quills grow from actual triangles, so both
                                // the density and orientation track the back.
                                float len = size*(.183f+.196f*random01(seed+6));
                                auto index = (uint16_t)vertices.size();
                                Point mid = root-n*(len*.061f);
                                for (Point p : {mid+side*(len*.111f),mid-side*(len*.111f),mid+sweep*(len*.148f)})
                                {
                                    lock.p=p;
                                    vertices.push_back(lock);
                                }
                                lock.p=root+(sweep*.772f+n*.684f)*len;
                                lock.color=tint(a.color,1.67f+random01(seed+2)*.91f);
                                vertices.push_back(lock);
                                for (int id : {0,1,3,1,2,3,2,0,3})
                                    indices[0].push_back((uint16_t)(index+id));
                                if (!remaining) return;
                                continue;
                            }
                            for (Point p : {root+side*(.14f*length),root-side*(.14f*length),tip})
                            {
                                lock.p=p;
                                indices[0].push_back((uint16_t)vertices.size());
                                vertices.push_back(lock);
                            }
                            if (!remaining) return;
                        }
                    }
            };
            scatter(false);
            if (area>1.e-10f) scatter(true);
        }

        // Scatter folded leaf pairs around the supplied twig. The two radii
        // are blade length and cluster spread. Both sides share vertices.
        void foliage(const std::vector<Ring>& path, int sides, int steps, Point origin, float unit)
        {
            auto& ib=indices[0];
            for (size_t i=1; i<path.size(); ++i)
            {
                const auto& a=path[i-1];
                const auto& b=path[i];
                Point dir=(b.center-a.center).unit({0,1,0});
                Point u=dir.cross(std::abs(dir.x)>.9f ? Point{0,1,0} : Point{1,0,0}).unit({1,0,0});
                Point v=dir.cross(u);
                for (int j=0; j<sides*steps; ++j)
                {
                    uint32_t seed=uint32_t(vertices.size()*7+19);
                    float t=(j+random01(seed))/float(sides*steps);
                    float angle=j*2.39996323f+random01(seed+1);
                    Point radial=u*std::cos(angle)+v*std::sin(angle);
                    float reach=mix(a.width,b.width,t)*std::sqrt(random01(seed+2));
                    Point center=a.center+(b.center-a.center)*t+radial*reach;
                    float length=mix(a.height,b.height,t)*(.6f+random01(seed+3)*.57f);
                    Point outward=(radial+dir*(.54f+random01(seed+4)*.91f)+Point{0,-.34f,0}).unit(radial);
                    Point side=outward.cross({0,1,0}).unit(u);
                    Point normal=side.cross(outward).unit({0,1,0});
                    side=side*(.17f+.219f*random01(seed+5))+normal*((random01(seed+6)-.5f)*.29f);
                    float light=.72f+random01(seed+7)*.46f;
                    int base=(int)vertices.size();
                    auto append=[&](Point p, float shade, float roll) {
                        Vertex leaf{};
                        leaf.p=(center-origin+p*length)*unit;
                        leaf.n=(normal+side*roll+radial*.48f).unit(normal);
                        leaf.color=pigment(a,b,t,shade,light,0);
                        leaf.bones[0]=(uint8_t)a.bone;
                        leaf.weights[0]=255;
                        vertices.push_back(leaf);
                    };
                    append(outward*(-.43f),.09f,0);
                    append(side,.66f,-1.f);
                    append(outward*.57f,.99f,0);
                    append(side*(-1.f)+normal*.16f,.51f,1.f);
                    for (int k : {0,1,2,0,2,3,2,1,0,3,2,0}) ib.push_back((uint16_t)(base+k));
                }
            }
        }

        // Bounded numeric stream, with no executable expressions or filenames.
        // Header: version, overlay, bone count, unit scale, origin, shape count.
        // Each shape: rings, sides, samples/section, material, axis, finish, power.
        // Each ring: x y z, two radii, top and underside RGB, zero-based bone.
        bool build(const std::string& text, int bones)
        {
            if (text.empty() || text.size()>98304 || bones<0 || bones>256) return false;
            std::istringstream in(text);
            in.imbue(std::locale::classic());
            int version, overlay, expected, shapes;
            float unit;
            Point origin;
            if (!(in>>version>>overlay>>expected>>unit>>origin.x>>origin.y>>origin.z>>shapes) ||
                version<1 || version>3 || unsigned(overlay)>1 || expected!=bones || !(unit>0 && unit<=16) ||
                !(origin.dot(origin)<1.e8f) || shapes<=0 || shapes>256) return false;
            additive = overlay != 0;
            std::vector<Coat> coats;
            std::vector<int> offsets;
            if (version>=2) offsets.reserve(shapes+1);
            int total = 0;
            for (int s = 0; s < shapes; ++s)
            {
                if (version>=2) offsets.push_back((int)vertices.size());
                int count, sides, steps, mat, axis, finish;
                float power;
                if (!(in>>count>>sides>>steps>>mat>>axis>>finish>>power) || count<2 || count>64 ||
                    sides<3 || sides>64 || steps<1 || steps>8 || unsigned(mat)>2 || unsigned(axis)>3 ||
                    unsigned(finish)>6 || !(power>=.12f && power<=2.f)) return false;
                // Three-sided sections are only used for plain, single-step
                // crowd silhouettes. Other profiles keep the usual minimum.
                if (sides==3 && (bones!=18 || steps!=1 || finish || mat)) return false;
                if (finish==4)
                {
                    if (mat!=0 || !bones) return false;
                    scales=true;
                }
                int sections = (count-1)*steps;
                total += finish==3 ? sections*sides*12 : (sections+1)*sides*6;
                if (total>65532) return false;
                std::vector<Ring> rings(count);
                for (auto& r : rings)
                {
                    if (!(in>>r.center.x>>r.center.y>>r.center.z>>r.height>>r.width>>r.upper>>r.lower>>r.bone) ||
                        !(r.center.dot(r.center)<1.e8f) || !(r.height>0 && r.height<1024 && r.width>0 && r.width<1024) ||
                        r.upper>0xffffffu || r.lower>0xffffffu ||
                        r.bone<0 || r.bone>=(std::max)(1,bones)) return false;
                }
                if (finish==3)
                {
                    if (mat!=0) return false;
                    foliage(rings,sides,steps,origin,unit);
                    continue;
                }
                int base = (int)vertices.size();
                const bool fur = finish==1 || finish==5 || finish==6;
                if (fur && mat==0 && sides>=10 && steps>=2 && coats.size()<24)
                {
                    coats.push_back({base,base+(sections+1)*sides,sides,finish,{}});
                    for (const auto& r : rings)
                        coats.back().sections.push_back({(r.center-origin)*unit,unit*(std::min)(r.height,r.width)});
                }
                auto& ib = indices[mat];
                std::vector<Point> centers(sections+1);
                for (int j=0; j<=sections; ++j)
                {
                    int i = (std::min)(count-2,j/steps);
                    float t = float(j-i*steps)/steps;
                    const Ring& a = rings[(std::max)(0,i-1)];
                    const Ring& b = rings[i];
                    const Ring& c = rings[i+1];
                    const Ring& d = rings[(std::min)(count-1,i+2)];
                    for (int k=0;k<3;++k)
                        centers[j][k] = spline(a.center[k],b.center[k],c.center[k],d.center[k],t);
                }
                Point side{0,0,1};
                for (int j=0; j<=sections; ++j)
                {
                    int i = (std::min)(count-2,j/steps);
                    float t = float(j-i*steps)/steps;
                    const Ring& a = rings[(std::max)(0,i-1)];
                    const Ring& b = rings[i];
                    const Ring& c = rings[i+1];
                    const Ring& d = rings[(std::min)(count-1,i+2)];
                    float h = (std::max)(.0001f,spline(a.height,b.height,c.height,d.height,t));
                    float w = (std::max)(.0001f,spline(a.width,b.width,c.width,d.width,t));
                    Point dir = centers[(std::min)(sections,j+1)]-centers[(std::max)(0,j-1)];
                    if (dir.dot(dir)<1.e-14f) return false;
                    if (axis)
                    {
                        float sign = dir[axis-1] < 0 ? -1.f : 1.f;
                        dir = {};
                        dir[axis-1] = sign;
                    }
                    dir = dir.unit({1,0,0});
                    // Parallel-transport the cross section around curved necks,
                    // limbs, pipes and rails without a discontinuity at vertical.
                    if (std::abs(dir.dot(side))>.98f)
                        side = std::abs(dir.x)>.9f ? Point{0,1,0} : Point{1,0,0};
                    Point up = side.cross(dir).unit({0,1,0});
                    side = dir.cross(up);
                    for (int k=0; k<sides; ++k)
                    {
                        float angle = (float(k)/sides)*6.283185307f;
                        auto profile = [power](float x) {
                            if (std::abs(x)<1.e-6f) return 0.f;
                            return power==1.f ? x : std::copysign(std::pow(std::abs(x),power),x);
                        };
                        float u = profile(std::cos(angle)), v = profile(std::sin(angle));
                        float grain = random01(uint32_t(vertices.size()+471))*2.f-1.f;
                        float relief = fur ? grain*.014f : finish==2 ? .024f*float(k&1) : 0.f;
                        float light = fur ? 1.f+grain*.089f : finish==2 ? .89f+.11f*(k&1) : 1.f;
                        if (finish==5)
                        {
                            float tuft=fleece(j,k,sides);
                            relief+=tuft*.108f;
                            light*=.87f+.168f*tuft;
                        }
                        float upper = (std::max)(0.f,(std::min)(1.f,1.28f+1.61f*u));
                        upper = upper*upper*(3.f-2.f*upper);
                        Vertex out{};
                        out.p = (centers[j]+(up*(h*u)+side*(w*v))*(1+relief)-origin)*unit;
                        out.n = (up*(u*w)+side*(v*h)).unit(up);
                        out.color = pigment(b,c,t,upper,light,mat);
                        // Opaque BMax opacity is per object. The high byte
                        // carries the grooming direction only in the coat pass.
                        if (fur && mat==0)
                        {
                            unsigned upright = (unsigned)(8.f*std::abs(dir.y)+.5f);
                            out.color = (out.color&0xffffffu) | ((254u-upright)<<24);
                        }
                        if (finish==4) out.color=(out.color&0xffffffu)|0xfe000000u;
                        out.bones[0] = (uint8_t)b.bone;
                        out.weights[0] = 255;
                        if (b.bone!=c.bone && t>0.f)
                        {
                            if (t==1.f) out.bones[0] = (uint8_t)c.bone;
                            else
                            {
                                out.bones[1] = (uint8_t)c.bone;
                                out.weights[1] = (uint8_t)(255.f*t+.5f);
                                out.weights[0] -= out.weights[1];
                            }
                        }
                        vertices.push_back(out);
                    }
                }
                for (int j=0; j<=sections; ++j) for (int k=0; k<sides; ++k)
                {
                    int row = base+j*sides, a = row+k, b = row+(k+1)%sides;
                    Point ring = vertices[b].p - vertices[row+(k+sides-1)%sides].p;
                    Point along = vertices[j<sections?a+sides:a].p - vertices[j?a-sides:a].p;
                    auto& v = vertices[a];
                    Point normal = ring.cross(along).unit(v.n);
                    v.n = normal.dot(v.n) < 0.f ? normal*(-1.f) : normal;
                    if (j<sections)
                        for (int idx : {a,b,b+sides,a,b+sides,a+sides}) ib.push_back((uint16_t)idx);
                }
                for (int end : {0,1})
                {
                    int j = end*sections, row = base+j*sides, cap = (int)vertices.size();
                    if (sides==3)
                    {
                        // A triangular end is already a single face.
                        ib.push_back(uint16_t(row));
                        ib.push_back(uint16_t(row+(end ? 1 : 2)));
                        ib.push_back(uint16_t(row+(end ? 2 : 1)));
                        continue;
                    }
                    Vertex center = vertices[row];
                    center.p = (centers[j]-origin)*unit;
                    center.n = (centers[j]-centers[end?j-1:1]).unit(center.n);
                    vertices.push_back(center);
                    for (int k=0; k<sides; ++k)
                    {
                        int a = row+k, b = row+(k+1)%sides;
                        if (!end) std::swap(a,b);
                        for (int idx : {a,b,cap}) ib.push_back((uint16_t)idx);
                    }
                }
            }
            if (version>=2)
            {
                offsets.push_back((int)vertices.size());
                if (version==3 && !patterns(in,offsets,origin,unit)) return false;
                if (!paint(in,offsets,origin,unit,version==3)) return false;
            }
            if (!(in>>std::ws).eof()) return false;
            coated = !coats.empty();
            if (coated && scales) return false;
            if (coated) comb(coats,total);
            return true;
        }
    };
}}}
