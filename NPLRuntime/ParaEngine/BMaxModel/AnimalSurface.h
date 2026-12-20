#pragma once
#include "VoxelSurfaceCage.h"
#include "AnimalDetails.h"
#include "SurfaceAppearance.h"

namespace ParaEngine { namespace RealWorld { namespace Surface
{
    // Render-only reconstruction from the exposed cells of a BMax drawing.
    // No asset identity, species, animation clip or external data is required.
    class AnimalSurface
    {
    public:
        enum Mode { Detect, Field, Adaptive, Skeleton, Parts };
    private:
        struct Cell
        {
            uint32_t paint = 0;
            uint8_t mask = 0, bone = 0;
            bool solid = false, eye = false;
        };
        struct Eye { Point target; float radius; Point outward{}; };
        struct Quad { int v[4]; };
        int size[3], stride[3], dim[3], delta[3], rate;
        Point origin;
        std::vector<Cell> cells;
        std::vector<float> density;
        std::vector<Vertex> mesh;
        std::vector<Quad> quads;
        Eye eyes[2];
        int lateral = -1;
        bool pairedLegs = false;
        const Appearance* plan = nullptr;

        int index(int x,int y,int z) const { return x+stride[1]*y+stride[2]*z; }

        // Require a complete boundary. A missing cap must not fill the
        // remainder of a column, or leave a synthetic skin on an open cut.
        bool unpack(const std::vector<Face>& faces)
        {
            if (faces.size()<6 || faces.size()>4608) return false;
            int lo[]={65536,65536,65536}, hi[]={0,0,0};
            for (auto& f : faces)
            {
                if (f.side>5 || f.material) return false;
                for (int a=0;a<3;++a)
                {
                    if (unsigned(f.cell[a])>65535) return false;
                    lo[a]=(std::min)(lo[a],f.cell[a]);
                    hi[a]=(std::max)(hi[a],f.cell[a]);
                }
            }
            for (int a=0;a<3;++a)
            {
                if (hi[a]-lo[a]>=64) return false;
                size[a]=hi[a]-lo[a]+1;
                origin[a]=float(lo[a]);
                stride[a]=a ? stride[a-1]*size[a-1] : 1;
            }
            cells.resize(size[2]*stride[2]);
            for (auto& f : faces)
            {
                auto& c=cells[index(f.cell[0]-lo[0],f.cell[1]-lo[1],f.cell[2]-lo[2])];
                if (c.mask & (1<<f.side)) return false;
                c.mask|=1<<f.side;
                c.paint=f.color;
                c.bone=f.bone;
            }
            for (int i=0;i<int(cells.size());i+=size[0])
            {
                bool inside=false;
                for (int x=0;x<size[0];++x)
                {
                    auto& c=cells[i+x];
                    if (c.mask&1) { if (inside) return false; inside=true; }
                    c.solid=inside;
                    if (!inside && c.mask) return false;
                    if (c.mask&2) inside=false;
                }
                if (inside) return false;
            }
            for (int i=0;i<int(cells.size());++i) if (cells[i].solid)
                for (int a=0;a<3;++a)
                {
                    const int x=(i/stride[a])%size[a];
                    if (bool(cells[i].mask & (1<<(2*a))) != (x==0 || !cells[i-stride[a]].solid) ||
                        bool(cells[i].mask & (2<<(2*a))) != (x==size[a]-1 || !cells[i+stride[a]].solid))
                        return false;
                }
            return true;
        }

        static int brightness(uint32_t c)
        {
            return int((c&255)+((c>>8)&255)+((c>>16)&255))/3;
        }

        // Only an explicit, validated edit can bypass the automatic shape
        // test. Snap both boxes to real exposed voxels, including front-facing
        // pairs. An empty, overlapping or oversized pair is never guessed.
        bool markedEyes()
        {
            int count=0;
            for (auto& r : plan->regions) if (r.role==Appearance::Eye)
            {
                if (count>=2) return false;
                Point centre{}, outward{};
                int n=0, exposed=0;
                for (int z=0;z<size[2];++z) for (int y=0;y<size[1];++y) for (int x=0;x<size[0];++x)
                {
                    auto& c=cells[index(x,y,z)];
                    if (!c.mask || !r.contains(x,y,z,size)) continue;
                    if (c.eye || ++n>24) return false;
                    c.eye=true;
                    centre=centre+Point{x+.5f,y+.5f,z+.5f};
                    for (int a=0;a<3;++a)
                    {
                        int plus=(c.mask>>(a*2+1))&1, minus=(c.mask>>(a*2))&1;
                        outward[a]+=plus-minus;
                        exposed+=plus+minus;
                    }
                }
                if (!n) return false;
                // On a pedestal or a thin tip the sum of normals measures
                // the missing contact face, which is often straight down.
                float side=outward.x*outward.x+outward.z*outward.z;
                outward=side>.035f*exposed*exposed && side>.28f*outward.y*outward.y ?
                    outward.unit({}) : Point{};
                eyes[count++]={centre*(1.f/n)+outward*.5f,(std::min)(1.8f,.57f*std::sqrt(float(n))),outward};
            }
            if (count!=2) return false;
            Point span=eyes[1].target-eyes[0].target;
            lateral=std::abs(span.x)>std::abs(span.z) ? 0 : 2;
            if (std::abs(span[lateral])<1.f) return false;
            if (span[lateral]<0) std::swap(eyes[0],eyes[1]);
            if (eyes[0].outward.dot(eyes[0].outward)<.01f || eyes[1].outward.dot(eyes[1].outward)<.01f)
            {
                // No reliable local normal. Look away from the mass of the
                // body, with the eye pair defining the left/right axis.
                int along=2-lateral;
                float sum=0, mass=0;
                for (size_t i=0;i<cells.size();++i) if (cells[i].solid)
                {
                    sum+=float(i/stride[along]%size[along])+.5f;
                    mass+=1;
                }
                float offset=.5f*(eyes[0].target[along]+eyes[1].target[along])-sum/mass;
                for (int k=0;k<2;++k)
                {
                    auto& eye=eyes[k];
                    if (eye.outward.dot(eye.outward)>.01f) continue;
                    eye.outward[lateral]=k ? .75f : -.75f;
                    eye.outward[along]=(std::max)(-1.f,(std::min)(1.f,offset*4.f/size[along]));
                    eye.outward=eye.outward.unit({});
                    eye.radius*=.82f;
                    eye.target=eye.target+eye.outward*eye.radius;
                }
            }
            return true;
        }

        void applyRegions(const std::vector<Face>& faces,std::vector<FiberMark>& marks) const
        {
            for (auto& r : plan->regions) if (r.role==Appearance::Fur || r.role==Appearance::Feather)
            {
                std::vector<const Face*> selection;
                for (auto& f : faces)
                    if (r.contains(f.cell[0]-int(origin.x),f.cell[1]-int(origin.y),f.cell[2]-int(origin.z),size))
                        selection.push_back(&f);
                if (selection.empty()) continue;
                std::sort(selection.begin(),selection.end(),[](const Face* a,const Face* b){
                    for (int i=0;i<3;++i) if (a->cell[i]!=b->cell[i]) return a->cell[i]<b->cell[i];
                    return a->side<b->side;
                });
                int n=(std::min)(int(selection.size()),1+plan->detail/2);
                for (int k=0;k<n && marks.size()<300;++k)
                {
                    const Face& f=*selection[k*selection.size()/n];
                    marks.push_back({(f.corner(0)+f.corner(2))*.5f,f.normal(),f.color,r.role==Appearance::Feather});
                }
            }
        }

        void finish(Vertex& v) const
        {
            int surface=plan->finish ? plan->finish : Appearance::Coat;
            Point p=v.p-v.n*.35f;
            for (auto& r : plan->regions)
            {
                if (r.role==Appearance::Eye || !r.contains(int(p.x),int(p.y),int(p.z),size)) continue;
                surface=r.role==Appearance::Skin ? Appearance::Plain :
                    r.role==Appearance::Scale ? Appearance::Scales : Appearance::Coat;
                break;
            }
            finishVertex(v,surface,plan->detail);
            // The normalized drawing shader reads 254 as an uncovered
            // patch. Do not run the global coat over a local skin/scale.
            if (surface==Appearance::Plain ||
                (surface==Appearance::Scales && plan->finish!=Appearance::Scales) ||
                (surface==Appearance::Coat && plan->finish==Appearance::Scales))
                v.color=(v.color&0xffffffu)|0xfe000000u;
        }

        // Project from each side. Match compact islands of dark paint across
        // the symmetry plane. Reject low wheels, terminal tips, stripes,
        // multiple candidates and flat-sided drawings.
        bool landmarks(int axis,bool conservative)
        {
            const int along=2-axis, w=size[along], h=size[1], d=size[axis];
            if (w<6 || d<3 || h<5) return false;
            std::vector<int> depth(w*h,-1);
            auto at=[&](int i,int z) { return (i%w)*stride[along]+(i/w)*stride[1]+z*stride[axis]; };
            int matched=0, volume=0, planar=0, visible=0;
            int mass[64]={}, moment[64]={}, top[64]={};
            int totalMoment=0, upward=0;
            for (int i=0;i<w*h;++i)
            {
                for (int z=0;z<d;++z) if (cells[at(i,z)].solid)
                {
                    ++volume;
                    if (conservative)
                    {
                        ++mass[i%w];
                        moment[i%w]+=i/w;
                        totalMoment+=i/w;
                        if (cells[at(i,z)].mask&8) { ++upward; ++top[i/w]; }
                    }
                    matched+=cells[at(i,d-1-z)].solid;
                    depth[i]=z;
                }
                if (depth[i]>=0) { ++visible; planar+=depth[i]==d-1; }
            }
            if (volume<36 || matched<.78f*volume || planar>.76f*visible) return false;
            // A flat deck on narrow supports is common in furniture and
            // vehicles. Reject it before fitting eyes or building a field.
            if (conservative && *std::max_element(top,top+h)>.60f*upward) return false;
            // Require a second signal independent of the paint. Look for
            // two substantial elevated sections in the same end as the
            // head, or a thin, forked appendage at the opposite end.
            auto raised=[&](int first,int last) {
                int consecutive=0;
                for (int x=(std::max)(0,first);x<=(std::min)(last,w-1);++x)
                {
                    if (mass[x]>=4 && moment[x]>(float(totalMoment)/volume+.085f*h)*mass[x])
                    {
                        if (++consecutive>=2) return true;
                    }
                    else consecutive=0;
                }
                return false;
            };
            auto forked=[&](bool reverse) {
                int split=0;
                for (int k=0;k<w/5;++k)
                {
                    int x=reverse ? w-1-k : k;
                    if (mass[x]>h*2) continue;
                    int first=h,last=-1,bands=0;
                    for (int y=0;y<h;++y) if (depth[x+y*w]>=0)
                    {
                        if (y>last+1 || last<0) ++bands;
                        first=(std::min)(first,y); last=y;
                    }
                    if (bands==2 && last-first>h*.45f && ++split>=2) return true;
                }
                return false;
            };
            // Another signal for unmarked drawings: mirrored narrow legs
            // under a raised, curved body extending beyond the feet.
            int pairs=0, low=w, high=0, plane=-1;
            for (int x=0;x<w;++x)
            {
                int first=-1,last=-1,count=0;
                for (int z=0;z<d;++z)
                {
                    if (!cells[at(x,z)].solid) continue;
                    ++count;
                    if ((cells[at(x,z)].mask&51)!=51 || !cells[at(x+w,z)].solid ||
                        !cells[at(x+2*w,z)].solid) continue;
                    if (first<0) first=z;
                    last=z;
                }
                // A tail or antler may offset the bounding box by a cell.
                if (count==2 && first>=0 && last-first>=2 && std::abs(first+last+1-d)<=1 &&
                    (plane<0 || first+last==plane))
                {
                    plane=first+last;
                    ++pairs;
                    low=(std::min)(low,x); high=(std::max)(high,x);
                }
            }
            if (pairs==2 && high-low>=3 && (low>=3 || high<w-3) &&
                h>=7 && planar<.60f*visible && matched>.8f*volume &&
                (!conservative || raised(0,low) || raised(high,w-1)))
                pairedLegs=true;
            std::vector<bool> dark(w*h);
            for (int i=0;i<w*h;++i)
            {
                const int z=depth[i];
                if (z*2<d) continue;
                auto& a=cells[at(i,z)];
                auto& b=cells[at(i,d-1-z)];
                dark[i]=(b.mask&(1<<(axis*2))) && brightness(a.paint)<=36 && brightness(b.paint)<=36;
            }
            std::vector<int> found;
            for (int i=0;i<w*h;++i) if (dark[i])
            {
                std::vector<int> group(1,i);
                dark[i]=false;
                int xmin=w,xmax=0,ymin=h,ymax=0,contrast=0;
                for (size_t j=0;j<group.size();++j)
                {
                    int k=group[j],x=k%w,y=k/w;
                    xmin=(std::min)(x,xmin); xmax=(std::max)(x,xmax);
                    ymin=(std::min)(y,ymin); ymax=(std::max)(y,ymax);
                    for (int n : {k-1,k+1,k-w,k+w})
                    {
                        if (n<0 || n>=w*h || std::abs(n%w-x)>1 || depth[n]<0) continue;
                        if (dark[n]) { dark[n]=false; group.push_back(n); }
                        contrast+=brightness(cells[at(n,depth[n])].paint)>brightness(cells[at(k,depth[k])].paint)+25;
                    }
                }
                if (xmin==0 || xmax==w-1 || ymin<.30f*h || ymax==h-1 ||
                    group.size()>16 || group.size()>.045f*w*h || contrast<3 ||
                    std::abs(xmax-xmin-ymax+ymin)>1 || std::abs(xmax+xmin+1-w)<.12f*w)
                    continue;
                if (!found.empty()) return false;
                found=group;
            }
            if (found.empty()) return false;
            if (conservative)
            {
                int x=found.front()%w, radius=(std::max)(2,(w+7)/8);
                if (!raised(x-radius,x+radius) && !forked(x*2<w)) return false;
            }
            for (int side=0;side<2;++side)
            {
                Point p{};
                for (int i : found)
                {
                    int z=side ? depth[i] : d-1-depth[i];
                    cells[at(i,z)].eye=true;
                    p[along]+=i%w+.5f; p.y+=i/w+.5f; p[axis]+=z+side;
                }
                eyes[side]={p*(1.f/found.size()),.57f*std::sqrt(float(found.size()))};
            }
            lateral=axis;
            return true;
        }

        // Compact radial splats. Sample at half-integer cell centres even at
        // odd rates so that a one-cell stroke cannot fall between samples.
        bool field(int faces,bool adaptive,int limit)
        {
            int count=0;
            const int minimum=limit<MaxQuads ? 1 : 2;
            for (rate=4;rate>=minimum;--rate)
            {
                count=1;
                for (int a=0;a<3;++a)
                {
                    dim[a]=(size[a]+3)*rate+1;
                    delta[a]=count;
                    count*=dim[a];
                }
                if (count<=600000 && (rate==minimum ||
                    faces*rate*rate<=(std::min)(9500,limit-2400))) break;
            }
            if (rate<minimum) return false;
            const int offset=2*rate;
            struct Tap { int step; float weight; };
            std::vector<Tap> taps;
            for (int z=-offset;z<=offset;++z) for (int y=-offset;y<=offset;++y)
                for (int x=-offset;x<=offset;++x)
                {
                    float f=1.f-(x*x+y*y+z*z)/(2.6244f*rate*rate);
                    if (f>0) taps.push_back({x+y*delta[1]+z*delta[2],f*f*f});
                }
            density.assign(count,0);
            for (int z=0;z<size[2];++z) for (int y=0;y<size[1];++y) for (int x=0;x<size[0];++x)
                if (cells[index(x,y,z)].solid)
                {
                    int base=rate*((x+2)+(y+2)*delta[1]+(z+2)*delta[2]);
                    for (auto t : taps) density[base+t.step]+=t.weight;
                }
            if (adaptive)
            {
                // Two separable box passes approximate a wider tent kernel.
                // Let broad volumes follow that envelope but retain thin
                // shafts and isolated strokes where the envelope disappears.
                auto broad=density;
                std::vector<float> tmp(count);
                int radius=(rate+1)/2;
                for (int pass=0;pass<2;++pass) for (int a=0;a<3;++a)
                {
                    int s=delta[a], n=dim[a];
                    for (int start=0;start<count;start+=s*n) for (int k=start;k<start+s;++k)
                    {
                        float sum=0;
                        for (int i=-radius;i<n;++i)
                        {
                            if (i+radius<n) sum+=broad[k+(i+radius)*s];
                            if (i>radius) sum-=broad[k+(i-radius-1)*s];
                            if (i>=0) tmp[k+i*s]=sum/(2*radius+1);
                        }
                    }
                    tmp.swap(broad);
                }
                for (int i=0;i<count;++i)
                {
                    float t=(std::min)(1.f,(std::max)(0.f,(broad[i]-.46f)*2.f));
                    density[i]=density[i]*(1.f-.66f*t)+broad[i]*(.57f*t);
                }
                contacts();
            }
            for (float& f : density) f-=.94f;
            return true;
        }

        // Flatten the support of narrow, upright strokes. Broad bellies
        // and fins have no isolated footprint and keep the original field.
        void contacts()
        {
            if (size[1]<4) return;
            for (int z=0;z<size[2];++z) for (int x=0;x<size[0];++x)
            {
                const int i=index(x,0,z);
                if (!cells[i].solid || !cells[i+stride[1]].solid || !cells[i+2*stride[1]].solid) continue;
                if ((cells[i].mask&51)!=51) continue;
                int k=rate*((x+2)+2*delta[1]+(z+2)*delta[2]);
                float dir=lateral<0 ? 0.f : (eyes[0].target[2-lateral]>.5f*size[2-lateral] ? 1.f : -1.f);
                for (int a=-rate;a<=rate;++a) for (int b=-rate;b<=rate;++b)
                    for (int c=-rate;c<=rate;++c)
                    {
                        float u=(lateral==0 ? c : a)/float(rate)-dir*.16f;
                        float v=(lateral==0 ? a : c)/float(rate);
                        float h=b/float(rate)+.13f;
                        float pad=1.57f-1.6f*u*u-2.55f*v*v-4.55f*h*h;
                        auto& f=density[k+a+b*delta[1]+c*delta[2]];
                        f=(std::max)(f,pad);
                    }
            }
        }

        // Alternating signs on a square would put four quads on the same
        // dual edge. Close the shallower gap and recheck neighbouring faces.
        bool resolveSaddles()
        {
            for (int pass=0;pass<4;++pass)
            {
                bool changed=false;
                for (int z=1;z<dim[2]-1;++z) for (int y=1;y<dim[1]-1;++y)
                    for (int x=1;x<dim[0]-1;++x)
                    {
                        int i=x+y*delta[1]+z*delta[2];
                        for (int a=0;a<3;++a)
                        {
                            int j=i+delta[a],k=i+delta[(a+1)%3],l=j+k-i;
                            bool inside=density[i]>0;
                            if (inside==(density[j]>0) || inside==(density[k]>0) || inside!=(density[l]>0)) continue;
                            int u=inside ? j : i, v=inside ? k : l;
                            density[density[u]>=density[v] ? u : v]=.08f;
                            changed=true;
                        }
                    }
                if (!changed) return true;
            }
            return false;
        }

        // Dual surface nets: one shared vertex per mixed cube and one quad
        // per crossing. Build everything before touching the parser's buffers.
        bool extract()
        {
            std::vector<int> ids(density.size(),-1);
            int corners[8];
            for (int k=0;k<8;++k) corners[k]=(k&1)+((k>>1)&1)*delta[1]+(k>>2)*delta[2];
            for (int z=0;z<dim[2]-1;++z) for (int y=0;y<dim[1]-1;++y)
                for (int x=0;x<dim[0]-1;++x)
                {
                    int i=x+y*delta[1]+z*delta[2], mask=0;
                    for (int k=0;k<8;++k) if (density[i+corners[k]]>0) mask|=1<<k;
                    if (mask==0 || mask==255) continue;
                    if (mesh.size()>=MaxQuads) return false;
                    ids[i]=int(mesh.size());
                    Point p{};
                    int crossings=0;
                    for (int a=0;a<3;++a)
                    {
                        for (int k=0;k<8;++k) if (!(k&(1<<a)))
                        {
                            int j=i+corners[k];
                            float u=density[j],v=density[j+delta[a]];
                            if ((u>0)==(v>0)) continue;
                            Point cut{float(k&1),float((k>>1)&1),float(k>>2)};
                            cut[a]=u/(u-v);
                            p=p+cut;
                            ++crossings;
                            if (k) continue;
                            int b=delta[(a+1)%3],c=delta[(a+2)%3];
                            if (x==0 || y==0 || z==0 || quads.size()>=MaxQuads) return false;
                            Quad q={{ids[i-b-c],ids[i-c],ids[i],ids[i-b]}};
                            if (q.v[0]<0 || q.v[1]<0 || q.v[3]<0) return false;
                            if (u<=0) std::swap(q.v[1],q.v[3]);
                            quads.push_back(q);
                        }
                    }
                    Vertex v{};
                    v.p=(Point{float(x),float(y),float(z)}+p*(1.f/crossings))*(1.f/rate)-Point{1.5f,1.5f,1.5f};
                    mesh.push_back(v);
                }
            if (quads.empty()) return false;
            std::vector<Point> sum(mesh.size());
            std::vector<int> degree(mesh.size());
            for (auto& q : quads) for (auto v : q.v) ++degree[v];
            for (int iter=0;iter<3;++iter)
            {
                std::fill(sum.begin(),sum.end(),Point{});
                for (auto& q : quads) for (int k=0;k<4;++k)
                {
                    int v=q.v[k];
                    sum[v]=sum[v]+mesh[q.v[(k+1)%4]].p+mesh[q.v[(k+3)%4]].p;
                }
                for (size_t i=0;i<mesh.size();++i)
                {
                    if (!degree[i]) return false;
                    mesh[i].p=mesh[i].p*.5f+sum[i]*(.25f/degree[i]);
                }
            }
            for (auto& q : quads)
            {
                auto p=[&](int k){ return mesh[q.v[k]].p; };
                Point n=(p(2)-p(0)).cross(p(3)-p(1));
                for (int k : q.v) mesh[k].n=mesh[k].n+n;
            }
            for (auto& v : mesh)
            {
                if (v.n.dot(v.n)<1.e-14f) return false;
                v.n=v.n.unit({0,1,0});
                v.p=v.p+v.n*(.12f/rate);
            }
            return true;
        }

        // Transfer pigment and skin separately. An eye replaces only its
        // dark patch, never its bone. Keep the four strongest influences.
        bool transfer(Vertex& v) const
        {
            int range[3][2];
            for (int a=0;a<3;++a)
            {
                range[a][0]=(std::max)(0,int(v.p[a])-2);
                range[a][1]=(std::min)(size[a]-1,int(v.p[a])+2);
            }
            float weights[256]={}, total=0;
            uint8_t ids[125];
            int n=0;
            Point rgb{};
            uint32_t nearest=0;
            float best=0;
            for (int z=range[2][0];z<=range[2][1];++z)
                for (int y=range[1][0];y<=range[1][1];++y)
                    for (int x=range[0][0];x<=range[0][1];++x)
                    {
                        const auto& c=cells[index(x,y,z)];
                        if (!c.mask) continue;
                        Point diff=v.p-Point{x+.5f,y+.5f,z+.5f};
                        float d=diff.dot(diff);
                        if (d>=5.f) continue;
                        float w=1.f-d*.2f;
                        w*=w; w*=w;
                        if (!weights[c.bone]) ids[n++]=c.bone;
                        weights[c.bone]+=w*w;
                        if (w>best) { best=w; nearest=c.paint; }
                        if (c.eye) continue;
                        w*=w; w*=w; w*=w;
                        total+=w;
                        for (int a=0;a<3;++a) rgb[a]+=w*((c.paint>>(8*a))&255);
                    }
            if (!n) return false;
            v.color=nearest|0xff000000u;
            if (total>1.e-12f)
            {
                v.color=0xff000000u;
                for (int a=0;a<3;++a) v.color|=uint32_t(rgb[a]/total+.5f)<<(8*a);
            }
            int used=(std::min)(4,n);
            std::partial_sort(ids,ids+used,ids+n,[&](int a,int b) {
                return weights[a]!=weights[b] ? weights[a]>weights[b] : a<b;
            });
            total=0;
            for (int i=0;i<used;++i) total+=weights[ids[i]];
            int rest=255;
            for (int i=used-1;i>=0;--i)
            {
                v.bones[i]=ids[i];
                v.weights[i]=i ? uint8_t(weights[ids[i]]*255.f/total+.5f) : uint8_t(rest);
                rest-=v.weights[i];
            }
            return true;
        }

        // The parser always cuts 0-2. Rotate a concave quad if that
        // diagonal would fold, otherwise let the cage handle the drawing.
        bool orient()
        {
            for (auto& q : quads)
            {
                auto valid=[&](int a,int b,int c) {
                    auto& x=mesh[q.v[a]];
                    auto& y=mesh[q.v[b]];
                    auto& z=mesh[q.v[c]];
                    return (y.p-x.p).cross(z.p-x.p).dot(x.n+y.n+z.n)>1.e-9f;
                };
                if (valid(0,1,2) && valid(0,2,3)) continue;
                if (!valid(1,2,3) || !valid(1,3,0)) return false;
                std::rotate(q.v,q.v+1,q.v+4);
            }
            return true;
        }

        uint32_t eyePaint(Point p) const
        {
            // Soft limbal ring, a shaded upper lid, radial iris variation
            // and a dark pupil under a small sky reflection. Use local
            // coordinates so two eyes stay consistent through animation.
            float light=(std::max)(0.f,p.y);
            float rim=(std::min)(1.f,(std::max)(0.f,(p.z-.36f)*6.f));
            float pupil=(std::min)(1.f,(std::max)(0.f,(p.z-.71f)*12.f));
            float iris=rim*(1.f-pupil)*(.72f-.32f*p.y);
            if (plan && iris>0.f)
                iris*=.93f+.12f*std::sin(26.f*std::atan2(p.y,p.x)+p.z*4.f);
            uint32_t pigment=plan ? plan->iris : 0xac7136u;
            uint32_t result=0xfe000000u;
            for (int b=0;b<24;b+=8)
            {
                float dark=b==0 ? 17.f : b==8 ? 12.f : 9.f;
                float reflection=light*light*(b==0 ? 40.f : 27.f);
                float value=dark+reflection+iris*float((pigment>>b)&255);
                result|=uint32_t((std::min)(255.f,value))<<b;
            }
            return result;
        }

        // Fit a flattened globe to the recovered surface normal. Cube-sphere
        // patches avoid a pinched pole, and use the attachment's skin weights.
        bool globe(Eye eye,int sign,int body)
        {
            if (plan) eye.radius*=plan->eyeSize*.01f;
            Point facing=eye.outward;
            if (facing.dot(facing)<.01f) facing[lateral]=float(sign);
            int anchor=-1;
            float best=4.f;
            for (int i=0;i<body;++i)
            {
                const auto& v=mesh[i];
                if (v.n.dot(facing)<.32f) continue;
                auto d=v.p-eye.target;
                float cost=d.dot(d)+.6f*d.dot(facing)*d.dot(facing);
                if (plan && plan->eyes==Appearance::Marked) cost+=.8f*(1.f-v.n.dot(facing));
                if (cost<best) { best=cost; anchor=i; }
            }
            if (anchor<0) return false;
            Vertex base=mesh[anchor];
            Point n=base.n, u=Point{0,1,0}.cross(n).unit({1,0,0}), v=n.cross(u);
            Point centre=base.p-n*(.105f*eye.radius);
            for (int light=0;light<2;++light)
            {
                int res=plan ? (light ? 3 : 10) : (light ? 2 : 6);
                if (quads.size()+6*res*res>MaxQuads) return false;
                for (int side=0;side<6;++side)
                {
                    Face f={{0,0,0},0,uint8_t(side),0,0};
                    int start=int(mesh.size());
                    for (int j=0;j<=res;++j) for (int i=0;i<=res;++i)
                    {
                        Point p=f.corner(0)+(f.corner(1)-f.corner(0))*(float(i)/res)
                            +(f.corner(3)-f.corner(0))*(float(j)/res);
                        p=(p-Point{.5f,.5f,.5f}).unit(n);
                        Vertex a=base;
                        if (!light)
                        {
                            a.p=centre+(u*p.x+v*(p.y*.93f)+n*(p.z*.55f))*eye.radius;
                            a.n=(u*p.x+v*(p.y/.93f)+n*(p.z/.55f)).unit(n);
                            a.color=eyePaint(p);
                        }
                        else
                        {
                            a.p=centre+(u*.21f+v*.32f+n*.50f+p*.14f)*eye.radius;
                            a.n=p;
                            a.color=0xfffffff9u;
                        }
                        int k=int(mesh.size());
                        if (k>start+res && i) quads.push_back({{k-res-2,k-res-1,k,k-1}});
                        mesh.push_back(a);
                    }
                }
            }
            return true;
        }

    public:
        template<class Emit>
        static bool build(const std::vector<Face>& faces,Mode mode,Emit emit,
                          const std::vector<FiberMark>& marks={},int limit=MaxQuads,
                          const Appearance* custom=nullptr,bool stitched=false)
        {
            if (limit<1 || limit>MaxQuads) return false;
            AnimalSurface s;
            s.plan=custom;
            if (!s.unpack(faces)) return false;
            if (mode!=Field)
            {
                if (custom && custom->eyes==Appearance::Marked)
                {
                    if (!s.markedEyes()) return false;
                }
                else if (!s.landmarks(2,mode==Detect) && !s.landmarks(0,mode==Detect) && mode==Detect && !s.pairedLegs)
                    return false;
                if (custom && custom->eyes==Appearance::None)
                {
                    // Keep detected landmarks for the spine and wings. This
                    // setting only preserves paint and hides the globes.
                    for (auto& c : s.cells) c.eye=false;
                }
            }
            if (mode==Detect && s.pairedLegs && !stitched)
            {
                auto joined=faces;
                stitchLimbs(joined);
                if (joined.size()!=faces.size()) return build(joined,mode,emit,marks,limit,custom,true);
            }
            AnimalAnatomy graph;
            if (mode!=Field)
                graph.trace(s.cells,s.size,s.stride,s.lateral,s.lateral<0 ? Point{} :
                    (s.eyes[0].target+s.eyes[1].target)*.5f);
            if (mode==Skeleton)
            {
                AnimalDetails<Quad>(graph,s.mesh,s.quads,limit).skeleton();
                if (s.quads.empty()) return false;
                for (auto& v : s.mesh) v.p=v.p+s.origin;
                for (auto& q : s.quads) emit(s.mesh[q.v[0]],s.mesh[q.v[1]],s.mesh[q.v[2]],s.mesh[q.v[3]],0);
                return true;
            }
            if (!s.field(int(faces.size()),mode!=Field,limit) || !s.resolveSaddles() || !s.extract()) return false;
            for (auto& v : s.mesh)
            {
                if (mode!=Field && v.p.y<.60f)
                    v.p.y=v.p.y>0 ? v.p.y*v.p.y/.60f : v.p.y*.1f;
                if (!s.transfer(v)) return false;
            }
            if (!s.orient()) return false;
            if (mode!=Field)
            {
                auto rest=s.mesh;
                auto winding=s.quads;
                for (auto& v : s.mesh)
                {
                    Point sculpted=graph.sculpt(v.p,v.n);
                    v.p=custom ? v.p+(sculpted-v.p)*(custom->relief*.014f) : sculpted;
                    v.n={};
                }
                for (auto& q : s.quads)
                {
                    auto p=[&](int k){ return s.mesh[q.v[k]].p; };
                    Point n=(p(2)-p(0)).cross(p(3)-p(1));
                    for (int k : q.v) s.mesh[k].n=s.mesh[k].n+n;
                }
                for (size_t i=0;i<s.mesh.size();++i) s.mesh[i].n=s.mesh[i].n.unit(rest[i].n);
                if (!s.orient()) { s.mesh.swap(rest); s.quads.swap(winding); }
                if (mode==Parts)
                    for (auto& v : s.mesh) v.color=graph.palette(graph.region(v.p));
                else if (custom)
                    for (auto& v : s.mesh) s.finish(v);
            }
            int body=int(s.mesh.size());
            if (s.lateral>=0 && (!custom || custom->eyes!=Appearance::None))
            {
                if (!s.globe(s.eyes[0],-1,body) || !s.globe(s.eyes[1],1,body)) return false;
            }
            if (int(s.quads.size())>limit || !s.orient()) return false;
            if ((mode==Detect || mode==Adaptive) && (!custom || custom->detail))
            {
                AnimalDetails<Quad> details(graph,s.mesh,s.quads,limit,body);
                if (custom && !custom->regions.empty())
                {
                    std::vector<FiberMark> local;
                    s.applyRegions(faces,local);
                    local.insert(local.end(),marks.begin(),marks.end());
                    details.decorate(local,s.origin,custom->detail);
                }
                else details.decorate(marks,s.origin,custom ? custom->detail : 60);
            }
            for (auto& v : s.mesh) v.p=v.p+s.origin;
            for (auto& q : s.quads) emit(s.mesh[q.v[0]],s.mesh[q.v[1]],s.mesh[q.v[2]],s.mesh[q.v[3]],0);
            return true;
        }
    };
}}}
