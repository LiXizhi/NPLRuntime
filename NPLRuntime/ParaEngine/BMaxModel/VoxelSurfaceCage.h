#pragma once
// Render-only surface reconstruction for sparse BMax cells and editable octrees.
// Input: outward unit faces. Output: wound quads in the original grid frame.
// No scene, graphics or file dependencies, so reconstruction can run on a worker.
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <unordered_map>
#include <vector>

namespace ParaEngine { namespace RealWorld { namespace Surface
{
    enum Style { Disabled, Auto, Organic, Hard };
    constexpr int MaxFaces = 16384;
    constexpr int MaxQuads = 24576;

    struct Point
    {
        float x, y, z;
        float& operator[](int i) { return i == 0 ? x : i == 1 ? y : z; }
        float operator[](int i) const { return i == 0 ? x : i == 1 ? y : z; }
        Point operator+(Point b) const { return {x+b.x, y+b.y, z+b.z}; }
        Point operator-(Point b) const { return {x-b.x, y-b.y, z-b.z}; }
        Point operator*(float s) const { return {x*s, y*s, z*s}; }
        float dot(Point b) const { return x*b.x + y*b.y + z*b.z; }
        Point cross(Point b) const { return {y*b.z-z*b.y, z*b.x-x*b.z, x*b.y-y*b.x}; }
        Point unit(Point fallback) const
        {
            float r = dot(*this);
            return r > 1.e-12f ? *this * (1.f / std::sqrt(r)) : fallback;
        }
    };

    struct Face
    {
        int cell[3];
        uint32_t color;
        uint8_t side; // -x, +x, -y, +y, -z, +z
        uint8_t bone, material;
        Point normal() const
        {
            Point n{};
            n[side/2] = (side&1) ? 1.f : -1.f;
            return n;
        }
        Point corner(int i) const
        {
            const int axis = side/2;
            Point p = {float(cell[0]), float(cell[1]), float(cell[2])};
            p[axis] += side&1;
            p[(axis+1)%3] += (i == 1 || i == 2);
            p[(axis+2)%3] += (side&1) ? i >= 2 : i < 2;
            return p;
        }
    };

    struct Vertex
    {
        Point p, n;
        uint32_t color;
        uint8_t bones[4], weights[4];
    };

    // The fixed BMax path can index identical corners instead of uploading
    // four copies per quad. Use the complete bit pattern, including paint,
    // normals and skinning, so a seam is shared only when it is invisible.
    class VertexIndex
    {
        using Bits=std::array<uint32_t,9>;
        struct Hash
        {
            size_t operator()(const Bits& key) const
            {
                size_t h=2166136261u;
                for (auto word : key) h=(h^word)*16777619u;
                return h;
            }
        };
        std::unordered_map<Bits,uint16_t,Hash> indices;
    public:
        std::pair<uint16_t,bool> insert(const Vertex& vertex)
        {
            Bits bits;
            static_assert(sizeof(Vertex)==sizeof(bits),"all surface attributes must fit the key");
            std::memcpy(bits.data(),&vertex,sizeof(vertex));
            auto it=indices.emplace(bits,(uint16_t)indices.size());
            return {it.first->second,it.second};
        }
        void clear() { indices.clear(); }
    };

    // The animated exporter caps each rigid part. Remove *pairs* of internal
    // caps before relaxing a continuous skin. Leaving them in produces six
    // faces on one edge and a visible seam where the bones rotate.
    inline bool joinParts(std::vector<Face>& faces)
    {
        std::unordered_map<uint64_t,size_t> plane;
        plane.reserve(faces.size());
        for (size_t i = 0; i < faces.size(); ++i)
        {
            auto& f = faces[i];
            if (f.side > 5) return false;
            int axis = f.side/2;
            uint64_t key = axis;
            for (int k = 0; k < 3; ++k)
            {
                if (unsigned(f.cell[k]) > 65535) return false;
                key = (key<<17) | uint64_t(f.cell[k] + (k == axis && (f.side&1)));
            }
            auto insert = plane.emplace(key,i);
            if (insert.second) continue;
            auto& first = faces[insert.first->second];
            if ((first.side^f.side) != 1 || first.bone == f.bone) return false;
            first.side = f.side = 255;
        }
        faces.erase(std::remove_if(faces.begin(),faces.end(),
            [](const Face& f) { return f.side == 255; }),faces.end());
        return true;
    }

    // Coarse drawings can quantize the shoulder and the end of a leg
    // to different cells. Only repair a small, closed organic export with
    // at least two isolated grounded shafts pointing into the same torso.
    // Never run on interactive octrees, hard surfaces or tagged materials.
    inline void stitchLimbs(std::vector<Face>& faces)
    {
        if (faces.size()<48 || faces.size()>3072) return;
        int low[3]={65536,65536,65536}, high[3]={};
        for (const auto& f : faces)
        {
            if (f.material || f.side>5) return;
            for (int a=0;a<3;++a)
            {
                if (unsigned(f.cell[a])>65535) return;
                low[a]=(std::min)(low[a],f.cell[a]);
                high[a]=(std::max)(high[a],f.cell[a]);
                if (high[a]-low[a]>=48) return;
            }
        }
        const int width=high[0]-low[0]+3, layer=width*(high[2]-low[2]+3);
        const int height=high[1]-low[1]+3;
        const int step[]={-1,1,-layer,layer,-width,width};
        auto pos=[&](const Face& f) {
            return f.cell[0]-low[0]+1+(f.cell[1]-low[1]+1)*layer+(f.cell[2]-low[2]+1)*width;
        };
        // The padding is a guaranteed empty border. Reconstruct the
        // interior for connectivity only. Source paint stays on each face.
        struct Cell { int face=-1, group=0; uint8_t mask=0; };
        std::vector<Cell> cells(layer*height);
        for (int i=0;i<int(faces.size());++i)
        {
            auto& c=cells[pos(faces[i])];
            c.face=i;
            c.mask|=1<<faces[i].side;
        }
        for (int k=0;k<layer;++k)
        {
            bool inside=false;
            for (int i=layer+k;i<layer*(height-1);i+=layer)
            {
                auto& c=cells[i];
                if (c.mask&4) { if (inside) return; inside=true; }
                if (inside && c.face<0) c.face=-2;
                if (!inside && c.face>=0) return;
                if (c.mask&8) inside=false;
            }
            if (inside) return;
        }
        struct Part { int begin, end; };
        std::vector<int> order;
        std::vector<Part> parts;
        int main=-1,biggest=0;
        for (int i=layer;i<int(cells.size())-layer;++i)
        {
            if (cells[i].face==-1 || cells[i].group) continue;
            if (parts.size()>=32) return;
            int start=int(order.size()), id=int(parts.size())+1;
            cells[i].group=id;
            order.push_back(i);
            for (size_t j=start;j<order.size();++j)
                for (int d : step)
                {
                    int k=order[j]+d;
                    if (cells[k].face==-1 || cells[k].group) continue;
                    cells[k].group=id;
                    order.push_back(k);
                }
            parts.push_back({start,int(order.size())});
            if (int(order.size())-start>biggest) { biggest=int(order.size())-start; main=id-1; }
        }
        if (parts.size()<3 || biggest<48 || biggest<int(order.size()/2)) return;
        auto similar=[&](int a,int b) {
            if (cells[a].face<0 || cells[b].face<0) return false;
            auto x=faces[cells[a].face].color, y=faces[cells[b].face].color;
            int delta=0;
            for (int k : {0,8,16}) delta+=std::abs(int((x>>k)&255)-int((y>>k)&255));
            return delta<=112 && (x>>24)==(y>>24);
        };
        struct Link { int root, target; };
        std::vector<Link> legs;
        const auto body=parts[main];
        for (const auto& part : parts)
        {
            int base=order[part.begin], n=part.end-part.begin;
            if (n<2 || n>16 || base/layer!=1) continue;
            int top=base+(n-1)*layer;
            if (top>=int(cells.size()) || cells[base].group==main+1) continue;
            int shaft=base;
            while (shaft<=top && cells[shaft].group==cells[base].group) shaft+=layer;
            if (shaft<=top) continue;
            int best=0, score=13;
            for (int j=body.begin;j<body.end;++j)
            {
                int p=order[j], dy=p/layer-top/layer;
                if (dy<1 || dy>3) continue;
                int dx=p%width-top%width, dz=(p%layer)/width-(top%layer)/width;
                int cost=dx*dx+dz*dz+dy*dy;
                if (std::abs(dx)+std::abs(dz)>2 || cost>=score || !similar(top,p)) continue;
                best=p; score=cost;
            }
            if (best) legs.push_back({top,best});
        }
        if (legs.size()<2 || legs.size()>6) return;
        std::vector<int> added;
        auto fill=[&](int p,int donor)
        {
            if (cells[p].group) return;
            cells[p].group=-1;
            cells[p].face=cells[donor].face;
            added.push_back(p);
        };
        for (const auto& link : legs)
        {
            int a=link.root,b=link.target,p=a+layer;
            fill(p,a);
            while (p%width!=b%width)
            {
                p+=p%width<b%width ? 1 : -1;
                fill(p,a);
            }
            while ((p%layer)/width!=(b%layer)/width)
            {
                p+=(p%layer)/width<(b%layer)/width ? width : -width;
                fill(p,b);
            }
            while (p/layer<b/layer) { p+=layer; fill(p,b); }
        }
        // Restore tiny, like-painted extremities (ear and antler tips)
        // touching the upper body by an edge only. Never span open air.
        for (const auto& part : parts)
        {
            if (part.end-part.begin>2 || order[part.begin]/layer<height/2) continue;
            bool found=false;
            for (int i=part.begin;i<part.end && !found;++i)
            {
                int p=order[i];
                for (int j=body.begin;j<body.end;++j)
                {
                    int t=order[j], dx=t%width-p%width, dy=t/layer-p/layer;
                    int dz=(t%layer)/width-(p%layer)/width;
                    if (dx*dx+dy*dy+dz*dz!=2 || !similar(p,t)) continue;
                    fill(p+(dy ? layer*dy : dx),p);
                    found=true;
                    break;
                }
            }
        }
        std::vector<Face> joined;
        joined.reserve(faces.size()+added.size()*4);
        for (const auto& f : faces)
            if (cells[pos(f)+step[f.side]].group!=-1) joined.push_back(f);
        for (int p : added)
        {
            Face f=faces[cells[p].face];
            f.cell[0]=low[0]+p%width-1;
            f.cell[1]=low[1]+p/layer-1;
            f.cell[2]=low[2]+(p%layer)/width-1;
            for (int s=0;s<6;++s)
            {
                if (cells[p+step[s]].group) continue;
                f.side=uint8_t(s);
                joined.push_back(f);
            }
        }
        faces.swap(joined);
    }

    // An edge, unlike a grid point, tells us whether two faces actually meet.
    // Four faces at a checkerboard edge are *two* sheets, paired by owning cell.
    class Cage
    {
        struct Edge { int incident[4], count; };
        struct Joint
        {
            Point start, p, sum, normal;
            int count, first, narrow, rim;
            float light;
            Vertex v;
        };

        const std::vector<Face>& faces;
        std::vector<int> group, next, mate;
        std::vector<Joint> joints;
        bool rigid;

        static int around(int i, int k) { return (i & ~3) | ((i+k)&3); }
        int root(int i)
        {
            while (group[i] != i)
            {
                group[i] = group[group[i]];
                i = group[i];
            }
            return i;
        }
        void join(int a, int b)
        {
            a = root(a); b = root(b);
            if (a != b) group[(std::max)(a,b)] = (std::min)(a,b);
        }
        bool connect()
        {
            std::unordered_map<uint64_t, Edge> edges;
            edges.reserve(faces.size()*2);
            for (int i = 0; i < (int)group.size(); ++i)
            {
                const Face& f = faces[i/4];
                if (f.side > 5 || (unsigned)f.cell[0] > 65535 || (unsigned)f.cell[1] > 65535 ||
                    (unsigned)f.cell[2] > 65535) return false;
                group[i] = i;
                Point p = f.corner(i&3), q = f.corner((i+1)&3);
                const int axis = (f.side/2 + 1 + (i&1))%3;
                if (p[axis] > q[axis]) p = q;
                // Coordinates include the far corner at 65536. Keep all 17 bits.
                uint64_t key = uint64_t(p.x) | (uint64_t(p.y)<<17) | (uint64_t(p.z)<<34)
                    | (uint64_t(axis)<<51) | (uint64_t(rigid ? f.bone : 0)<<53);
                auto& edge = edges[key];
                if (edge.count >= 4) return false;
                edge.incident[edge.count++] = i;
            }
            for (auto& entry : edges)
            {
                const auto& e = entry.second;
                for (int a = 0; a < e.count; ++a)
                {
                    int i = e.incident[a];
                    if (mate[i] >= 0) continue;
                    const auto& f = faces[i/4];
                    for (int b = a+1; b < e.count; ++b)
                    {
                        int j = e.incident[b];
                        const auto& g = faces[j/4];
                        if (mate[j] >= 0) continue;
                        if (e.count > 2 && (f.cell[0] != g.cell[0] || f.cell[1] != g.cell[1] ||
                            f.cell[2] != g.cell[2])) continue;
                        Point delta = f.corner(i&3) - g.corner((j+1)&3);
                        if (delta.dot(delta) != 0) continue;
                        join(i, around(j,1)); join(j, around(i,1));
                        mate[i] = j; mate[j] = i;
                        break;
                    }
                }
            }
            for (int i = 0; i < (int)group.size(); ++i)
            {
                int r = root(i);
                if (r == i)
                {
                    Joint joint{};
                    joint.first = -1;
                    joint.start = joint.p = faces[i/4].corner(i&3);
                    joints.push_back(joint);
                    next[i] = (int)joints.size()-1;
                }
            }
            for (int i = 0; i < (int)group.size(); ++i)
                group[i] = next[group[i]];
            for (int i = 0; i < (int)group.size(); ++i)
            {
                Joint& j = joints[group[i]];
                next[i] = j.first;
                j.first = i;
                ++j.count;
            }
            return true;
        }

        // Keep the four strongest influences. Largest remainder quantization
        // keeps weights contiguous and their byte sum exactly 255.
        struct Skin
        {
            struct Influence { int id, w; };
            Influence list[16];
            int count = 0;
            void add(int id, int w)
            {
                for (int k = 0; k < count; ++k)
                    if (list[k].id == id) { list[k].w += w; return; }
                if (count < 16) list[count++] = {id,w};
            }
            void add(const Vertex& v)
            {
                for (int k = 0; k < 4 && v.weights[k]; ++k) add(v.bones[k],v.weights[k]);
            }
            void write(Vertex& v)
            {
                int sum = 0;
                for (int k = 0; k < 4 && k < count; ++k)
                {
                    for (int m = k+1; m < count; ++m)
                    {
                        if (list[m].w > list[k].w || (list[m].w == list[k].w && list[m].id < list[k].id))
                            std::swap(list[k], list[m]);
                    }
                    sum += list[k].w;
                }
                int used = 0, rest[4]{};
                for (int k = 0; k < 4 && k < count; ++k)
                {
                    v.bones[k] = (uint8_t)list[k].id;
                    v.weights[k] = (uint8_t)(list[k].w*255/sum);
                    rest[k] = list[k].w*255%sum;
                    used += v.weights[k];
                }
                for (; used < 255; ++used)
                {
                    int k = int(std::max_element(rest,rest+4)-rest);
                    ++v.weights[k]; rest[k] = -1;
                }
            }
        };

        Joint& at(int i) { return joints[group[i]]; }

        struct Rim
        {
            int axis;
            Point center;
            float radius;
            bool paint;

            // Project the flat cap, its bevel and the barrel separately.
            // All incident faces use the same projection for the shared
            // edge. Only the two coordinates in the cap plane change.
            void project(Vertex& v, Vertex& mid, Point start) const
            {
                auto radial = [&](Point p) {
                    Point d=p-center;
                    d[axis]=0;
                    return d.unit({});
                };
                auto fit = [&](Point& p, Point n, float inset) {
                    float h=p[axis];
                    p=center+n*(radius-inset);
                    p[axis]=h;
                };
                Point n=radial(v.p);
                if (paint)
                {
                    Point original=v.p;
                    fit(v.p,n,0);
                    // Keep some grid spacing at concave pixel corners.
                    v.p=original+(v.p-original)*.78f;
                    return;
                }
                bool cap=v.n[axis]!=0;
                fit(v.p,n,cap ? .153f : 0.f);
                if (!cap) v.n=n;
                n=radial(start);
                fit(mid.p,n,mid.n[axis]!=0.f ? .045f : 0.f);
                n[axis]=mid.n[axis]>0 ? 1.f : mid.n[axis]<0 ? -1.f : 0.f;
                mid.n=n.unit(mid.n);
            }
        };

        // Recognise a digital disk by geometry, independent of paint, file
        // name, orientation and bone. The farthest included cell centre
        // must be closer than every excluded neighbour. Reject panels,
        // cut-outs, open ends and junctions before changing any vertex.
        void findRims(std::vector<Rim>& rims)
        {
            std::vector<uint8_t> seen(faces.size());
            std::vector<int> patch, belt;
            for (int first=0; first<(int)faces.size(); ++first)
            {
                if (seen[first]) continue;
                int side=faces[first].side, axis=side/2, u=(axis+1)%3, v=(axis+2)%3;
                Point lo=faces[first].corner(0), hi=lo;
                patch.clear(); belt.clear();
                patch.push_back(first); seen[first]=1;
                bool closed=true;
                for (size_t k=0; k<patch.size(); ++k)
                {
                    int f=patch[k];
                    for (int a : {u,v})
                    {
                        lo[a]=(std::min)(lo[a],float(faces[f].cell[a]));
                        hi[a]=(std::max)(hi[a],float(faces[f].cell[a]+1));
                    }
                    for (int e=f*4; e<f*4+4; ++e)
                    {
                        int m=mate[e];
                        if (m<0) { closed=false; continue; }
                        int other=m/4;
                        if (faces[other].side==side)
                        {
                            if (!seen[other]) { seen[other]=1; patch.push_back(other); }
                        }
                        else
                        {
                            if (faces[f].cell[axis]!=faces[other].cell[axis]) closed=false;
                            belt.push_back(m);
                        }
                    }
                }
                int d=int(hi[u]-lo[u]), area=(int)patch.size();
                if (!closed || d<5 || d!=hi[v]-lo[v] || (int)belt.size()!=4*d ||
                    area<d*d*.68f || area>d*d*.89f) continue;
                Point center=(lo+hi)*.5f;
                float inner=0, outer=float(d*d);
                for (int e : belt)
                {
                    const auto& f=faces[e/4];
                    Point p{f.cell[0]+.5f,f.cell[1]+.5f,f.cell[2]+.5f};
                    p=p-center; p[axis]=0;
                    Point q=p+f.normal();
                    inner=(std::max)(inner,p.dot(p));
                    outer=(std::min)(outer,q.dot(q));
                }
                if (inner>=outer) continue;
                rims.push_back({axis,center,d*.5f,false});
                // A concentric hub can have its own painted edge. Only
                // round it if a second exact disk separates the outer
                // colour from everything inside. Preserve lettering, spokes
                // and explicitly different materials.
                const auto& outerFace=faces[mate[belt[0]]/4];
                float inside=0, outside=float(d*d);
                int samples=0;
                for (int f : patch)
                {
                    if (faces[f].material!=outerFace.material) { outside=0; break; }
                    float x=faces[f].cell[u]+.5f-center[u], y=faces[f].cell[v]+.5f-center[v];
                    if (faces[f].color==outerFace.color) outside=(std::min)(outside,x*x+y*y);
                    else { inside=(std::max)(inside,x*x+y*y); ++samples; }
                }
                const int wall=(int)rims.size();
                float hub=std::sqrt(samples/3.14159265f);
                if (samples>=9 && inside<outside && hub+1.1f<d*.5f)
                {
                    rims.push_back({axis,center,hub,true});
                    for (int f : patch) if (faces[f].color!=outerFace.color)
                        for (int e=f*4; e<f*4+4; ++e)
                            if (faces[mate[e]/4].color==outerFace.color)
                                at(e).rim=at(around(e,1)).rim=(int)rims.size();
                }
                // Follow complete parallel rings. Stop where the barrel
                // meets an axle or a body, leaving its attachment intact.
                while (closed)
                {
                    for (int e : belt) at(e).rim=wall;
                    for (int& e : belt)
                    {
                        int m=mate[around(e,2)];
                        if (m<0 || faces[m/4].side!=faces[e/4].side) { closed=false; break; }
                        e=m;
                    }
                }
            }
        }

        // At an inside corner the coplanar faces and the two walls can
        // need opposite insets. Follow this face's sheet in both directions
        // to its creases. A diagonal panel sharing only the point is distinct.
        Point panel(int corner)
        {
            const Point start=at(corner).start;
            Point p=start;
            for (int dir : {1,-1})
            {
                int edge=dir==1 ? corner : around(corner,3);
                for (int k=0; k<4 && mate[edge]>=0; ++k)
                {
                    int m=mate[edge];
                    const auto& f=faces[edge/4];
                    int side=faces[m/4].side;
                    if (f.side!=side)
                    {
                        int a=side/2;
                        if (a!=f.side/2) p[a]=start[a]+(f.cell[a]<start[a] ? -.153f : .153f);
                        break;
                    }
                    edge=around(m,dir);
                }
            }
            return p;
        }

        void shape()
        {
            for (int step = 0; step < (rigid ? 1 : 6); ++step)
            {
                for (auto& j : joints) j.sum = {};
                for (int i = 0; i < (int)group.size(); ++i)
                {
                    auto& j = at(i);
                    j.sum = j.sum + ((at(around(i,1)).p - j.p) + (at(around(i,3)).p - j.p));
                }
                if (!step && !rigid)
                {
                    // At opposite ends of a one-cell-wide protrusion the
                    // relaxation vectors converge. Limit only that dimension,
                    // leaving the length and contour free to curve naturally.
                    for (int i = 0; i < (int)group.size(); ++i)
                    {
                        auto& a = at(i);
                        auto& b = at(around(i,1));
                        int axis = (faces[i/4].side/2+1+(i&1))%3;
                        if (a.sum[axis]*(b.p[axis]-a.p[axis]) > 0 && a.sum[axis]*b.sum[axis] < 0)
                        {
                            a.narrow |= 1<<axis;
                            b.narrow |= 1<<axis;
                        }
                    }
                }
                for (auto& j : joints)
                {
                    Point d = (j.p-j.start)*.93f + j.sum*(.34f/j.count);
                    for (int a = 0; a < 3; ++a)
                    {
                        // Limit displacements in grid coordinates. A one-voxel
                        // limb or gap cannot disappear even at maximum relaxation.
                        if (rigid) d[a] = d[a] == 0.f ? 0.f : d[a] > 0.f ? .045f : -.045f;
                        else
                        {
                            float limit = (j.narrow & (1<<a)) ? .135f : .385f;
                            d[a] = (std::max)(-limit,(std::min)(limit,d[a]));
                        }
                    }
                    if (!rigid && j.start.y == 0.f) d.y = 0.f;
                    j.p = j.start + d;
                }
            }
            for (int i = 0; i < (int)group.size(); i+=4)
            {
                Point n = rigid ? faces[i/4].normal() :
                    (at(i+2).p-at(i).p).cross(at(i+3).p-at(i+1).p);
                for (int k = 0; k < 4; ++k)
                    at(i+k).normal = at(i+k).normal + n;
            }
            for (auto& j : joints)
            {
                j.v.p = j.p;
                j.v.n = j.normal.unit(faces[j.first/4].normal());
                Skin skin;
                for (int i = j.first; i >= 0; i = next[i]) skin.add(faces[i/4].bone,1);
                skin.write(j.v);
            }
            if (rigid) return;
            // Smooth lighting along the reconstructed sheet. Grid-relative
            // displacement alternates on stair steps and gives a smooth
            // breast or cheek a pattern of false dents. Darken only actual
            // concavities, measured against the relaxed one-ring instead.
            for (int step=0; step<3; ++step)
            {
                for (auto& j : joints)
                {
                    j.normal=j.v.n*float(j.count);
                    j.sum={};
                }
                for (int i=0; i<(int)group.size(); ++i)
                {
                    auto& j = at(i);
                    const auto& b = at(around(i,1));
                    float w=(std::max)(0.f,j.v.n.dot(b.v.n));
                    j.normal=j.normal+b.v.n*(w*w);
                    if (step==2) j.sum=j.sum+(b.p-j.p);
                }
                for (auto& j : joints)
                {
                    j.v.n=j.normal.unit(j.v.n);
                    if (step==2)
                    {
                        float bend = j.sum.dot(j.v.n)/j.count;
                        j.light=1.f-.26f*(std::max)(0.f,(std::min)(.6f,bend-.04f));
                    }
                }
            }
        }

        static uint32_t average(uint32_t a, uint32_t b)
        {
            return (a&b) + (((a^b)&0xfefefefeu)>>1);
        }
        static Vertex midpoint(const Vertex& a, const Vertex& b)
        {
            Vertex out{};
            out.color = average(a.color,b.color);
            out.n = (a.n+b.n).unit(a.n);
            Point d = b.p-a.p;
            out.p = (a.p+b.p)*.5f + (b.n*d.dot(b.n)-a.n*d.dot(a.n))*.125f;
            Skin skin;
            skin.add(a); skin.add(b); skin.write(out);
            return out;
        }

        static int contrast(uint32_t a, uint32_t b)
        {
            int total=0;
            for (int c : {0,8,16})
                total+=std::abs(int((a>>c)&255)-int((b>>c)&255));
            return total;
        }

        // Follow the two outgoing edges of a paint contour around the
        // vertex fan, even where a marking turns over a ridge. Leave
        // straight seams, material borders and multi-way crossings intact.
        // The edge midpoints stay fixed. On a flat sheet a single-cell eye
        // becomes an octagon inscribed in the original pixel.
        Point contour(Joint& j, int* edges = nullptr)
        {
            if (j.count < 3) return j.p;
            int turns = 0;
            Point tangent{}, grid{};
            for (int i = j.first; i >= 0; i = next[i])
            {
                if (mate[i] < 0) return j.p;
                const auto& f = faces[i/4];
                const auto& g = faces[mate[i]/4];
                if (f.material || (f.color^g.color)>>24) return j.p;
                if (contrast(f.color,g.color) <= 120) continue;
                if (++turns > 2) return j.p;
                if (edges) edges[turns-1] = i;
                const auto& neighbor = at(around(i,1));
                grid = grid + (neighbor.start-j.start);
                tangent = tangent + (neighbor.p-j.p);
            }
            if (turns != 2 || grid.dot(grid) == 0.f) return j.p;
            Point d = (tangent-j.v.n*tangent.dot(j.v.n))*.146447f;
            Point p = j.p+d;
            for (int a=0; a<3; ++a)
            {
                const float r = (j.narrow & (1<<a)) ? .158f : .414f;
                p[a]=(std::max)(j.start[a]-r,(std::min)(j.start[a]+r,p[a]));
            }
            if (j.start.y == 0.f) p.y=0;
            return p;
        }

        // The grid is bipartite. Every edge has exactly one even endpoint.
        // Splitting all edges at a selected even vertex creates a closed
        // ring of cuts. Each face has zero, one or two opposite selected
        // corners and can be tiled with 1, 3 or 4 quads. No T junctions,
        // propagation down long strips, or extra cuts on unmarked sheets.
        int refinePaint(std::vector<uint8_t>& cuts, int limit)
        {
            int total = (int)faces.size();
            if (total >= limit) return total;
            cuts.assign(total,0);
            for (auto& j : joints)
            {
                j.sum = j.p;
                int edges[2]{};
                Point p = contour(j,edges);
                if ((p-j.p).dot(p-j.p) == 0.f) continue;
                int added[2], count=0, cost=0;
                const bool odd = int(j.start.x+j.start.y+j.start.z) & 1;
                for (int edge : edges)
                {
                    const int corner = odd ? around(edge,1) : edge;
                    if (cuts[corner/4] & (1 << (corner&3))) continue;
                    added[count++] = corner;
                    for (int i=at(corner).first; i>=0; i=next[i])
                    {
                        cost += cuts[i/4] ? 1 : 2;
                        cuts[i/4] |= 1 << (i&3);
                    }
                }
                if (total+cost <= limit)
                {
                    j.sum = p;
                    total += cost;
                }
                else // Roll back both endpoints together, never half a turn.
                    for (int k=0; k<count; ++k)
                        for (int i=at(added[k]).first; i>=0; i=next[i])
                            cuts[i/4] &= ~(1 << (i&3));
            }
            return total;
        }
        uint32_t pigment(Joint& j, const Face& f)
        {
            // Smooth close paint shades. Never dilute eyes, markings, or
            // differently tagged materials with an unrelated neighbour.
            unsigned rgb[3]{}, count = 0;
            for (int i = j.first; i >= 0; i = next[i])
            {
                const auto& g = faces[i/4];
                if (g.material != f.material || (f.color^g.color)>>24) continue;
                if (contrast(f.color,g.color)>120) continue;
                for (int c = 0; c < 3; ++c) rgb[c] += (g.color>>(c*8))&255;
                ++count;
            }
            uint32_t color = f.color&0xff000000u;
            for (int c = 0; c < 3; ++c)
                color |= uint32_t((float(rgb[c])/count)*j.light+.5f)<<(c*8);
            return color;
        }

    public:
        explicit Cage(const std::vector<Face>& input) : faces(input), rigid(false) {}

        // The budget is checked before the first emission. The caller can
        // always fall back to the untouched native mesh without a partial draw.
        template<class Emit>
        int build(Style style, Emit write, int budget = MaxQuads)
        {
            if (style == Disabled || faces.empty() || faces.size() > MaxFaces || (int)faces.size() > budget) return 0;
            rigid = style == Hard;
            joints.clear();
            group.resize(faces.size()*4);
            next.resize(group.size());
            mate.assign(group.size(),-1);
            if (!connect()) return 0;
            if (style == Auto)
            {
                int flat = 0;
                for (int i = 0; i < (int)mate.size(); ++i)
                    if (mate[i] >= 0 && faces[mate[i]/4].side == faces[i/4].side) ++flat;
                rigid = flat > int(mate.size()*.79f);
                if (rigid)
                    for (const auto& f : faces)
                        if (f.bone != faces[0].bone) { rigid = false; break; }
            }
            int quads = (int)faces.size();
            auto crease = [&](int i) {
                return mate[i] >= 0 && faces[mate[i]/4].side != faces[i/4].side;
            };
            const bool refine = !rigid && quads <= 2048 && quads*4 <= budget;
            if (rigid)
            {
                for (int i = 0; i < (int)mate.size(); ++i) quads += crease(i);
                if (quads > budget) return 0;
            }
            else if (refine) quads *= 4;
            shape();
            // Reuse the relaxation scratch after the final normals are known.
            std::vector<uint8_t> cuts;
            std::vector<Rim> rims;
            if (rigid) findRims(rims);
            if (refine) for (auto& j : joints) j.sum=contour(j);
            else if (!rigid) quads=refinePaint(cuts,(std::min)(budget,8192));
            for (int i = 0; i < (int)group.size(); i+=4)
            {
                const auto& f = faces[i/4];
                const int split = refine ? 5 : cuts.empty() ? 0 : cuts[i/4];
                // A twisted patch can require the other diagonal. A sharp
                // saddle can also put an averaged normal behind a triangle.
                // Split only those normals, never positions or skin weights.
                auto emit = [&](const Vertex& a,const Vertex& b,const Vertex& c,const Vertex& d,int material) {
                    Point x=(b.p-a.p).cross(c.p-a.p), y=(c.p-a.p).cross(d.p-a.p);
                    bool turn=false;
                    if (!rigid && (x.dot(f.normal())<=0 || y.dot(f.normal())<=0 || x.dot(y)<=0))
                    {
                        Point u=(c.p-b.p).cross(d.p-b.p), v=(d.p-b.p).cross(a.p-b.p);
                        if (u.dot(f.normal())>0 && v.dot(f.normal())>0)
                        {
                            turn=true;
                            x=u; y=v;
                        }
                    }
                    auto output = [&](const Vertex& p,const Vertex& q,const Vertex& r,const Vertex& s) {
                        if (x.dot(p.n+q.n+r.n)>0.f && y.dot(p.n+r.n+s.n)>0.f)
                            return write(p,q,r,s,material);
                        Point n=(x.unit(f.normal())+y.unit(f.normal())).unit(f.normal());
                        auto fix = [&](Vertex w) {
                            if (x.dot(w.n)<=0 || y.dot(w.n)<=0) w.n=n;
                            return w;
                        };
                        write(fix(p),fix(q),fix(r),fix(s),material);
                    };
                    if (turn) output(b,c,d,a);
                    else output(a,b,c,d);
                };
                Vertex v[4], mid[4];
                for (int k = 0; k < 4; ++k)
                {
                    auto& j = at(i+k);
                    v[k] = j.v;
                    v[k].color = rigid ? f.color : pigment(j,f);
                    if (rigid)
                    {
                        // The flat patch is shared along coplanar edges. Only
                        // exposed creases need a narrow curved highlight strip.
                        mid[k] = v[k];
                        v[k].p = panel(i+k);
                        v[k].n = f.normal();
                        if (j.rim) rims[j.rim-1].project(v[k],mid[k],j.start);
                    }
                }
                if (split)
                {
                    for (int k = 0; k < 4; ++k) mid[k] = midpoint(v[k],v[(k+1)&3]);
                    Vertex center = midpoint(mid[0],mid[2]);
                    Vertex other = midpoint(mid[1],mid[3]);
                    center.p = (center.p+other.p)*.5f;
                    center.n = (center.n+other.n).unit(center.n);
                    for (int k=0; k<4; ++k) v[k].p=at(i+k).sum;
                    if (split==5 || split==10)
                    {
                        for (int k=0; k<4; ++k)
                            emit(v[k],mid[k],center,mid[(k+3)&3],f.material);
                    }
                    else
                    {
                        int a=0;
                        while (!(split & (1<<a))) ++a;
                        int b=(a+1)&3, c=(a+2)&3, d=(a+3)&3;
                        emit(v[a],mid[a],center,mid[d],f.material);
                        emit(mid[a],v[b],v[c],center,f.material);
                        emit(center,v[c],v[d],mid[d],f.material);
                    }
                }
                else
                {
                    if (!cuts.empty()) for (int k=0; k<4; ++k) v[k].p=at(i+k).sum;
                    emit(v[0],v[1],v[2],v[3],f.material);
                    if (rigid)
                        for (int k = 0; k < 4; ++k)
                            if (crease(i+k)) emit(mid[k],mid[(k+1)&3],v[(k+1)&3],v[k],f.material);
                }
            }
            return quads;
        }
    };
}}}
