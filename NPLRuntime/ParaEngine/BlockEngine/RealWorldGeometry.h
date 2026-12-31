// Local reconstruction in block units. Neighbours and seeds are independent of
// camera position, build order and light. No writes to the simulation grid.
#pragma once
#include "RealWorldSurface.h"
#include "RealWorldCanopyCache.h"
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <vector>

namespace ParaEngine { namespace RealWorld {
enum Option { Enabled=1, High=2, Learned=4, Autumn=8, Semantics=16, Geometry=32, Grid=64, Ray=128,
              Near=256, Trace=512, Paper=1024, Craft=2048 };
// IDs are shared with realworld_detail.h. Preserve the existing values.
enum Kind { Original, Grass, Soil, Rock, Sand, Brick, Stone, Board, Bark, Crown, Roof, Blade, Snow, Pane, Lantern, Trim,
            Meadow, Seed, Gravel, Beam, Rush, Rosette, Blossom, Frond, KindCount };
inline bool herb(Kind k) { return k==Blade || k==Meadow || k==Seed || (k>=Rush && k<=Frond); }
inline Kind classify(int id)
{
    switch (id)
    {
    case 62: return Grass;
    case 55: case 53: return Soil;
    case 56: case 12: return Rock;
    case 51: return Sand;
    case 5: return Snow;
    case 70: return Brick;
    case 68: case 69: case 66: case 58: return Stone;
    case 101: case 160: case 81: case 138: case 139: case 140: return Board;
    case 98: case 126: case 99: case 128: return Bark;
    case 86: case 85: case 91: case 129: case 92: return Crown;
    case 167: case 168: case 169: case 112: case 172: case 173: case 188: return Roof;
    case 95: return Pane;
    case 87: case 6: return Lantern;
    default: return Original;
    }
}
inline bool terrain(Kind k) { return (k >= Grass && k <= Sand) || k == Snow; }
inline bool builtSurface(Kind k) { return k==Brick || k==Stone || k==Board || k==Beam; }
// Preserve the vertex tint supplied by the original tessellator. Only
// explicit diagnostic views and a requested seasonal tint change it.
inline uint32_t tint(Kind k, int mode, uint32_t original)
{
    static constexpr uint32_t debug[] = {0xffffff,0x76dd47,0xd37e1c,0x838894,0xffe58f,0xf54d45,
        0xb5b0d4,0xffbf54,0x944025,0x248c4b,0xe631a3,0x97f94a,0xf4fcff,0x3dbbee,0xffcc22,0x494949,
        0x97f94a,0xffffcc,0x838894,0xeba463,0xc6b52a,0x9fe136,0xe281bf,0x4b8d39};
    static_assert(sizeof(debug)/sizeof(*debug)==KindCount,"diagnostic palette");
    if (mode & Semantics) return debug[k<KindCount ? k : Original];
    if (mode & Geometry) return 0xcccccc;
    return original & 0xffffff;
}

// Keep the existing 40-byte block vertex. Each UV float stores an exact
// 24-bit integer during transport. The original face UVs have 1/4096
// resolution including both tile endpoints. The remaining bits hold two
// 7-bit ground coverages (or card coordinates) and an 8-bit material tag.
// Custom block materials retain their original, unrestricted floats.
struct PackedUV { float x,y; };
inline PackedUV packUV(int tag, unsigned cover, float u, float v)
{
    auto encode=[](float x) {
        return unsigned((std::max)(0.f,(std::min)(8191.f,x*4096.f+2048.5f)));
    };
    unsigned a=(unsigned(tag)<<16) | ((cover&7)<<13) | encode(u);
    unsigned b=((cover>>3)<<13) | encode(v);
    return {-float(a),float(b)};
}
inline uint16_t cardUV(int i)
{
    return uint16_t((i>=2?127*128:0) + (i==0 || i==3 ? 127:0));
}
struct Point
{
    float x, y, z;
    Point operator+(Point b) const { return {x+b.x,y+b.y,z+b.z}; }
    Point operator-(Point b) const { return {x-b.x,y-b.y,z-b.z}; }
    Point operator*(float f) const { return {x*f,y*f,z*f}; }
};
inline Point cross(Point a, Point b) { return {a.y*b.z-a.z*b.y,a.z*b.x-a.x*b.z,a.x*b.y-a.y*b.x}; }
inline float dot(Point a, Point b) { return a.x*b.x+a.y*b.y+a.z*b.z; }
inline Point unit(Point v)
{
    float len = dot(v,v);
    return len < 1e-10f ? Point{0,1,0} : v*(1.f/std::sqrt(len));
}
inline int dominant(Point n)
{
    if (std::abs(n.y) >= (std::max)(std::abs(n.x),std::abs(n.z))) return n.y < 0 ? 4 : 5;
    if (std::abs(n.x) > std::abs(n.z)) return n.x < 0 ? 2 : 3;
    return n.z < 0 ? 0 : 1;
}
inline unsigned hash(unsigned x, unsigned y, unsigned z)
{
    unsigned v = (x*0x9e3779b1u) ^ (y*0x85ebca77u) ^ (z*0xc2b2ae3du);
    v ^= v >> 16; v *= 0x7feb352du; v ^= v >> 15; v *= 0x846ca68bu;
    return v ^ (v >> 16);
}
struct Random
{
    unsigned seed;
    float next() { seed = seed*1664525u+1013904223u; return float(seed>>8)*(1.f/16777216.f); }
};
struct Cell
{
    int x,y,z,mode;
    int ids[27] = {};
    int& at(int i,int j,int k) { return ids[i+3*j+9*k+13]; }
    int at(int i,int j,int k) const { return ids[i+3*j+9*k+13]; }
    Kind kind(int i,int j,int k) const { return classify(at(i,j,k)); }
    // Only inspect one horizontal slice. Both ends of a vertical join
    // can see it, even when the join is on a section boundary.
    bool squareLog(int layer) const
    {
        for(int x=-1;x<=1;++x) for(int z=-1;z<=1;++z) if(x || z)
        {
            int id=at(x,layer,z);
            if(!id) continue;
            Kind k=classify(id);
            if(builtSurface(k) || k==Pane || k==Roof) return true;
            // Keep a full face where a bank, adjacent pile or liquid
            // relies on the log for occlusion. Do not cut a hole in it.
            if((!x || !z) && (terrain(k) || k==Bark || id==75 || id==76 || id<0)) return true;
        }
        return false;
    }
    bool timberPost() const
    {
        if(at(0,0,0)==101) return true;
        if(kind(0,0,0)!=Board || at(0,0,0)==160) return false;
        if(kind(0,1,0)!=Board && kind(0,-1,0)!=Board) return false;
        return !(kind(1,0,0)==Board && kind(-1,0,0)==Board) &&
               !(kind(0,0,1)==Board && kind(0,0,-1)==Board);
    }
    bool nearDetail() const { return (mode & Near) && !(mode & Semantics); }
    // A surface water cell next to a bank has a top at about y + .8.
    // The shader only needs its height modulo 128. Zero means dry.
    uint8_t waterLine() const
    {
        auto water=[](int id){return id==76 || id==75;};
        for(int j=0;j>=-1;--j)
            for(int k=-1;k<=1;++k) for(int i=-1;i<=1;++i)
                if(water(at(i,j,k)) && !water(at(i,j+1,k)))
                    return uint8_t(1+((y+j)&127));
        return 0;
    }
};

struct Canopy
{
    Point offset;
    float cover;
    bool valid() const
    {
        return std::abs(offset.x)<=.25f && std::abs(offset.y)<=.25f && std::abs(offset.z)<=.25f
            && cover>=.22f && cover<=1.f;
    }
};
inline CanopyCache<Canopy>& recipes()
{
    static CanopyCache<Canopy> shared;
    return shared;
}
// One 27-16-4 inference per distinct mask, memoized per chunk worker.
// The input bit order is the same as Cell::at and train_realworld_canopy.py.
inline Canopy inferCanopy(const Cell& c)
{
    uint32_t mask=0;
    for(int i=0;i<27;++i)
        if(classify(c.ids[i])==Crown || classify(c.ids[i])==Bark) mask |= 1u<<i;
    struct Entry { uint32_t key; Canopy value; };
    static thread_local Entry cache[1024]={};
    auto& slot=cache[(mask*2654435761u)>>22];
    if(slot.key==mask && mask) return slot.value;
    Canopy shape;
    if(recipes().read(mask,shape))
    {
        slot={mask,shape};
        return shape;
    }
    float h[16],out[4];
    std::copy_n(canopyBias,16,h);
    std::copy_n(canopyBase,4,out);
    for(int i=0;i<27;++i)
        if(mask&(1u<<i)) for(int j=0;j<16;++j) h[j]+=canopyIn[i*16+j];
    for(int j=0;j<16;++j)
    {
        float a=std::tanh(h[j]);
        for(int k=0;k<4;++k) out[k]+=a*canopyOut[j*4+k];
    }
    auto bounded=[](float x) { return (std::max)(-.25f,(std::min)(.25f,x*.25f)); };
    slot={mask,{{bounded(out[0]),bounded(out[1]),bounded(out[2])},(std::max)(.22f,(std::min)(1.f,out[3]))}};
    recipes().insert(mask,slot.value);
    return slot.value;
}

struct Corner
{
    Point p,n;
    // The third weight (soil) is implicit. Store the same weights in
    // every face incident on this lattice vertex, also at region seams.
    uint16_t mix = 0;
    Point bend{};
};
// Dual grid surface: every incident voxel samples exactly the same eight
// cells, even at a section boundary. Authored surfaces pin the shared edge.
inline Corner corner(const Cell& c, Point p, Point normal)
{
    Point gradient{};
    bool air=false,water=false,pin=false;
    int count=0,grass=0,sand=0,soil=0;
    int x=int(p.x), y=int(p.y), z=int(p.z);
    for (int i=0; i<8; ++i)
    {
        int u=i&1,v=(i>>1)&1,w=i>>2;
        int id = c.at(x+u-1,y+v-1,z+w-1);
        if (!id) { air=true; continue; }
        if (id==76 || id==75) { water=true; continue; }
        Kind k=classify(id);
        if (!terrain(k)) { pin=true; continue; }
        grass+=k==Grass; sand+=k==Sand; soil+=k==Soil;
        gradient = gradient + Point{1.f-2*u,1.f-2*v,1.f-2*w};
        ++count;
    }
    int earth=(std::max)(1,grass+sand+soil);
    uint16_t mix=uint16_t((127*grass/earth)*128+127*sand/earth);
    if (pin || dot(gradient,gradient) < .01f || count == 8) return {p,normal,mix};
    Point n = unit(gradient);
    int imbalance = count-4;
    float offset = c.mode & Learned ? displacement[std::abs(imbalance)] : .105f*std::abs(imbalance);
    // Vary the edge along the bank as well as along the gradient. All
    // incident cells use the same seed. Never open a gap behind the water.
    Random rng{hash(c.x+x,c.y+y,c.z+z)};
    float noise=(rng.next()-.5f)*(imbalance ? .085f : .052f);
    Point d=n*((imbalance<0 ? -offset : offset)+noise);
    // The overlap protects only an exposed waterline. Recess a submerged
    // terrace crest and extend its foot like a dry one.
    bool shore=air && water;
    if (shore)
    {
        // Smooth a stair-step coast in plan view. A headland (one
        // land quadrant) needs very little overlap, an inlet (three)
        // needs much more. Use the four cells *below* this point so
        // a cliff above it cannot pull the bank away from the lake.
        int land=0, lake=0, dx=0, dz=0;
        for(int i=0;i<4;++i)
        {
            int u=i&1, w=i>>1;
            int id=c.at(x+u-1,y-1,z+w-1);
            if(id==75 || id==76) ++lake;
            else if(id) { ++land; dx+=1-2*u; dz+=1-2*w; }
        }
        if(land && lake && land+lake==4)
        {
            const float reach=land==1 ? .096f+.023f*rng.next() :
                land==2 ? .125f+.15f*rng.next() : .368f+.06f*rng.next();
            d.x=dx==0 ? 0 : (dx<0 ? -reach : reach);
            d.z=dz==0 ? 0 : (dz<0 ? -reach : reach);
            // Blend into the next slope just above the water surface.
            // Leave the water mesh, height, refraction and flow alone.
            d.y=.38f*d.y-.05f+.085f*(rng.next()-.5f);
        }
        else
        {
            float apron=.14f+.27f*rng.next();
            d.x=n.x*apron; d.z=n.z*apron;
        }
    }
    else if(imbalance)
    {
        // Pull the crest back and the foot forward to join single-block
        // terraces. Keep the shared vertex in its own half-cell.
        const float stretch=1.f+.44f*std::abs(n.y);
        d.x=(std::max)(-.43f,(std::min)(.43f,d.x*stretch+(rng.next()-.5f)*.115f));
        d.z=(std::max)(-.43f,(std::min)(.43f,d.z*stretch+(rng.next()-.5f)*.115f));
    }
    d.y = (std::max)(-.24f,(std::min)(.24f,d.y));
    return {p+d, dot(n,normal) < -.01f ? normal : n,mix,shore?Point{}:n};
}

struct Quad
{
    Point p[4],n[4];
    Kind kind;
    int source;
    // The unused alpha of the vertex tint carries variation (water level
    // on earth). Mix stores ground cover, canopy UV or surface contact.
    // Paired cutouts must use identical coordinates on both windings.
    uint8_t variation = 0;
    bool reverse = false;
    uint8_t patch = 0; // one-based index of a subdivided terrain quad
    bool hasFaceUV = false; // mix holds coordinates within the original face
    uint16_t mix[4] = {};
};

// Unwrap the whole circumference once. Repeating an entire face on
// every facet turns a vertical strip of bark into horizontal hoops.
inline void barkRing(Quad& q,int edge,int sides)
{
    unsigned u0=(127*(edge-1)+sides/2)/sides;
    unsigned u1=(127*edge+sides/2)/sides;
    q.mix[0]=uint16_t(u0*128+127);
    q.mix[1]=uint16_t(u1*128+127);
    q.mix[2]=uint16_t(u1*128);
    q.mix[3]=uint16_t(u0*128);
}

// Parameterize generated faces inside the source face's actual tile. This
// respects rotated, random and position-tiled templates. Subdivision uses
// the pre-displacement parameter, so an eroded edge cannot cross a UV seam.
template<class Vertex>
inline PackedUV faceUV(const Vertex* src,float s,float t)
{
    s=(std::max)(0.f,(std::min)(1.f,s));
    t=(std::max)(0.f,(std::min)(1.f,t));
    auto channel=[&](int i) {
        float a=src[0].texcoord[i],b=src[1].texcoord[i],c=src[2].texcoord[i],d=src[3].texcoord[i];
        return (a+(b-a)*s)*(1-t)+(d+(c-d)*s)*t;
    };
    return {channel(0),channel(1)};
}
inline PackedUV groundUV(int patch,int j)
{
    float u=j==1 || j==2 ? 1.f : 0.f, v=j>=2 ? 1.f : 0.f;
    if(!patch) return {u,v};
    return {((patch-1)%2+u)*.5f, ((patch-1)/2+v)*.5f};
}
// A square log hides the ground's top face. Rounding it exposes that
// tile again. Recover the actual UVs, including orientation and atlas
// offsets, in the winding used by trunk(). Reject non-cube surfaces.
struct RootTile
{
    PackedUV uv[4];
    uint32_t color[4];
    template<class Vertex>
    bool read(const Vertex* src,int count,int size,int u,int v)
    {
        if(!src || size<1) return false;
        for(int i=0;i<count;++i,src+=4)
        {
            if(src->normal[1]!=1) continue;
            unsigned mask=0;
            for(int j=0;j<4;++j)
            {
                auto p=src[j].position;
                if(p[1]!=1 || (p[0]!=0 && p[0]!=1) || (p[2]!=0 && p[2]!=1)) break;
                int corner=p[0]==0 ? int(p[2]) : 3-int(p[2]);
                uv[corner]={(src[j].texcoord[0]+u)/size,(src[j].texcoord[1]+v)/size};
                color[corner]=src[j].color2;
                mask|=1u<<corner;
            }
            if(mask==15) return true;
        }
        return false;
    }
};
// Interpolate the source light once across a whole wall block. Reusing
// all four corner values on every brick would repeat a dark corner in
// every course. The low byte is the material category, not a light value.
inline uint32_t faceLight(const uint32_t colors[4],float u,float v)
{
    u=(std::max)(0.f,(std::min)(1.f,u));
    v=(std::max)(0.f,(std::min)(1.f,v));
    uint32_t result=colors[0]&255;
    for(int shift=8;shift<=24;shift+=8)
    {
        auto channel=[&](int i){return float((colors[i]>>shift)&255);};
        float bottom=channel(0)*(1-u)+channel(1)*u;
        float top=channel(3)*(1-u)+channel(2)*u;
        result|=uint32_t(.5f+bottom*(1-v)+top*v)<<shift;
    }
    return result;
}
// A cylinder has no single source face. Average the tessellator's light
// at each corner shared by exposed faces, then interpolate inside the log.
// The lowest byte remains the block category throughout.
struct TrunkLight
{
    uint32_t corners[8];
    template<class Vertex> void gather(const Vertex* src,int count,Point origin)
    {
        int sums[9][3]={},hits[9]={};
        for(int j=0;j<count;++j)
        {
            const auto& v=src[j];
            int i=int(v.position[0]-origin.x>.5f)+2*int(v.position[2]-origin.z>.5f)
                +4*int(v.position[1]-origin.y>.5f);
            ++hits[i];
            for(int k=0;k<3;++k)
            {
                int a=(v.color>>(8*k+8))&255;
                sums[i][k]+=a;
                sums[8][k]+=a;
            }
        }
        hits[8]=count;
        for(int j=0;j<8;++j)
        {
            int i=hits[j]?j:8;
            uint32_t color=src[0].color&255;
            for(int k=0;k<3;++k)
                color|=uint32_t((sums[i][k]+hits[i]/2)/hits[i])<<(8*k+8);
            // faceLight expects perimeter order (00,10,11,01).
            corners[(j&2) ? (j^1) : j]=color;
        }
    }
    uint32_t sample(Point p) const
    {
        if(p.y<=0) return faceLight(corners,p.x,p.z);
        if(p.y>=1) return faceLight(corners+4,p.x,p.z);
        uint32_t a=faceLight(corners,p.x,p.z),b=faceLight(corners+4,p.x,p.z);
        uint32_t section[]={a,b,b,a};
        return faceLight(section,p.y,0);
    }
};
struct Builder
{
    std::vector<Quad> faces;
    void quad(Kind kind,int src,Point a,Point b,Point c,Point d)
    {
        Point n=unit(cross(b-a,d-a));
        faces.push_back({{a,b,c,d},{n,n,n,n},kind,src});
    }
    void card(Kind k,int src,Point a,Point b,Point c,Point d,Point normal,uint8_t variation)
    {
        quad(k,src,a,b,c,d);
        Quad& front=faces.back();
        front.variation=variation;
        for(auto& n:front.n) n=normal;
        Quad back=front;
        std::reverse(back.p,back.p+4);
        back.reverse=true;
        faces.push_back(back);
    }
    // Adjacent sections share cutout coordinates so both the silhouette
    // and the wind displacement meet on their common edge.
    void shoot(Kind k,int src,Point a,Point b,Point w1,Point w2,Point center,
        Point normal,uint8_t variant,uint16_t bottom,uint16_t top)
    {
        card(k,src,a-w1,b-w2,b+w2,a+w1,normal,variant);
        const uint16_t uv[]={bottom,top,uint16_t(top+127*128),uint16_t(bottom+127*128)};
        for(size_t i=faces.size()-2;i<faces.size();++i)
        {
            Quad& face=faces[i];
            for(int j=0;j<4;++j)
            {
                face.n[j]=unit(normal+(face.p[j]-center)*.89f);
                face.mix[j]=uv[face.reverse?3-j:j];
            }
        }
    }
    void tube(Point a,Point b,float r,float end,int sides,int src,Kind kind=Bark)
    {
        const float length=std::sqrt(dot(b-a,b-a));
        if(length<1.e-5f) return;
        Point axis=unit(b-a);
        Point u=unit(cross(axis,std::abs(axis.z)<.94f ? Point{0,0,1}:Point{1,0,0})),v=cross(axis,u);
        Point taper=axis*((r-end)/length);
        Point prev=u;
        for (int i=1;i<=sides;++i)
        {
            float angle=6.2831853f*i/sides;
            Point next=u*std::cos(angle)+v*std::sin(angle);
            quad(kind,src,a+prev*r,a+next*r,b+next*end,b+prev*end);
            barkRing(faces.back(),i,sides);
            faces.back().n[0]=faces.back().n[3]=unit(prev+taper);
            faces.back().n[1]=faces.back().n[2]=unit(next+taper);
            prev=next;
        }
    }
    // The original cubes cull their shared face. When only one of them
    // becomes round, close the revealed corners with a chamfered socket
    // in the round cell. A timber band sits just above its bearing.
    void socket(bool top,float radius,bool detailed)
    {
        float y=top?1.f:0.f;
        Point center{.5f,y,.5f};
        Point rim[]={{0,y,0},{0,y,1},{1,y,1},{1,y,0}},inner[4];
        if(top) std::swap(rim[1],rim[3]);
        for(int i=0;i<4;++i)
            inner[i]=center+(rim[i]-center)*.87f+Point{0,top?-.045f:.045f,0};
        quad(Beam,0,inner[0],inner[1],inner[2],inner[3]);
        for(int i=0;i<4;++i)
            quad(Beam,0,rim[i],rim[(i+1)%4],inner[(i+1)%4],inner[i]);
        if(detailed && !top)
        {
            tube({.5f,.044f,.5f},{.5f,.117f,.5f},radius*1.23f,radius*1.18f,9,0,Trim);
            tube({.5f,.117f,.5f},{.5f,.134f,.5f},radius*1.18f,radius*.88f,9,0,Trim);
        }
    }
    // One continuous bark surface from the soil to the first log joint.
    // Two lower rings follow the projecting roots. The upper ring keeps
    // the nine exact vertices shared with a log in any neighbouring LOD.
    template<class Radial>
    void rootFlare(Point top,float radius,float phase,Radial radial,Random& rng)
    {
        constexpr int sides=18;
        Point foot[sides],bend[sides],tip[sides];
        Point low[sides],mid[sides],high[sides];
        for(int i=0;i<sides;++i)
        {
            float a=i*(6.2831853f/sides);
            float lobe=.5f+.5f*std::sin(5*a+phase+.71f*std::cos(2*a+phase));
            lobe*=lobe;
            float reach=.32f+.094f*radius+.206f*lobe+.046f*(rng.next()-.5f);
            float angle=a+.074f*std::sin(3*a+phase);
            Point dir{std::cos(angle),0,-std::sin(angle)};
            // Stop at the cell edge, even if the next block is a path.
            float limit=.495f/(std::max)(std::abs(dir.x),std::abs(dir.z));
            foot[i]=Point{.5f,0,.5f}+dir*(std::min)(reach,limit);
            float y=.135f+.199f*lobe+.053f*rng.next();
            Point center=Point{.5f,0,.5f}*(1-y)+top*y;
            bend[i]=center+Point{std::cos(a),0,-std::sin(a)}*(.73f*radius+.098f+.064f*lobe);
            Point radialTop=radial(i/2);
            tip[i]=top+radialTop*radius;
            high[i]=unit(radialTop+Point{0,.026f,0});
        }
        for(int i=0;i<sides;++i)
        {
            int l=(i+sides-1)%sides,r=(i+1)%sides;
            low[i]=unit(cross(foot[r]-foot[l],bend[i]-foot[i]));
            mid[i]=unit(unit(cross(bend[r]-bend[l],tip[i]-bend[i]))+low[i]*.56f);
        }
        auto uv=[](int i,float y){return uint16_t(((127*i+9)/18)*128+int((1-y)*127+.5f));};
        for(int j=0;j<2;++j) for(int i=0;i<sides;++i)
        {
            int r=(i+1)%sides;
            auto a=j ? bend : foot, b=j ? tip : bend;
            auto n=j ? mid : low, m=j ? high : mid;
            quad(Bark,0,a[i],a[r],b[r],b[i]);
            auto& q=faces.back();
            q.variation=255;
            q.n[0]=n[i]; q.n[1]=n[r]; q.n[2]=m[r]; q.n[3]=m[i];
            q.mix[0]=uv(i,a[i].y); q.mix[1]=uv(i+1,a[r].y);
            // The two vertices of each collapsed upper edge must also
            // coincide in UV space. Carry u=1 around the final seam.
            q.mix[2]=uv(j ? (i+1)/2*2 : i+1,b[r].y);
            q.mix[3]=uv(j ? i/2*2 : i,b[i].y);
        }
    }
    void trunk(const Cell& c,Random& random)
    {
        // Keep section rings identical across LOD transitions. Only trees
        // rooted in soil grow flared roots. Dock pilings stay straight.
        int sides=9;
        Kind below=c.kind(0,-1,0);
        bool rooted=terrain(below);
        // Both owners of a ring see the same two layers, including when
        // the section boundary runs through a tree. Keep dock posts plumb.
        const float radius=.205f+.084f*(hash(c.x,0,c.z)&255)/255.f;
        const float phase=(hash(c.x,58,c.z)&1023)*.00614f;
        auto ring=[&](int layer) {
            Point center{.5f,float(layer),.5f};
            if(c.kind(0,layer,0)!=Bark || c.kind(0,layer-1,0)!=Bark) return center;
            for(int j=layer-1;j<=layer;++j)
                for(int i=0;i<4;++i)
                {
                    int id=c.at(i==0?1:i==1?-1:0,j,i==2?1:i==3?-1:0);
                    if(id && classify(id)!=Crown && classify(id)!=Bark) return center;
                }
            float a=phase+.63f*(c.y+layer);
            return center+Point{.081f*std::sin(a),0,.063f*std::cos(a*.72f)};
        };
        Point bottom=ring(0),top=ring(1);
        // Mark the foot of a tree or the waterline of a piling. The
        // shader decodes water height modulo 128 blocks.
        const uint8_t contact=rooted ? uint8_t(255) : c.waterLine();
        auto width=[&](int y){ return radius+.027f*(hash(c.x,y,c.z)&255)/255.f; };
        float r=rooted ? .408f:width(c.y), t=width(c.y+1);
        // The same section is used by the neighbouring cell, the bark
        // unwrap and the end cap. Vary the outline through the ring, not
        // once per trunk segment. This keeps the longitudinal ridges intact.
        auto radial=[&](int i) {
            float a=6.2831853f*(i%sides)/sides;
            float rib=1.f+.061f*std::sin(3*a+phase)+.037f*std::cos(4*a-phase);
            return Point{std::cos(a)*rib,0,-std::sin(a)*rib};
        };
        Point prev=radial(0);
        if(rooted && c.nearDetail()) rootFlare(top,t,phase,radial,random);
        else for(int i=1;i<=sides;++i)
        {
            Point next=radial(i);
            quad(Bark,0,bottom+prev*r,bottom+next*r,top+next*t,top+prev*t);
            faces.back().variation=contact;
            barkRing(faces.back(),i,sides);
            auto slope=[&](Point v){return unit(v+Point{0,r-t-dot(top-bottom,v),0});};
            faces.back().n[0]=faces.back().n[3]=slope(prev);
            faces.back().n[1]=faces.back().n[2]=slope(next);
            prev=next;
        }
        if (rooted)
        {
            // An opaque log hides the original ground quad. Close the
            // exposed ring between the cylindrical trunk and its square base.
            quad(below,0,{0,0,0},{0,0,1},{1,0,1},{1,0,0});
            if(below==Grass) faces.back().variation=255; // grass under a trunk, outside waterLine's range
            for(auto& mix:faces.back().mix) mix=below==Grass ? 127*128 : below==Sand ? 127 : 0;
        }
        for (int j=0;j<2;++j)
        {
            int layer=j*2-1;
            Kind nextKind=c.kind(0,layer,0);
            if(nextKind==Bark)
            {
                if(c.squareLog(layer)) socket(j!=0,j?t:r,c.nearDetail());
                continue;
            }
            if(!j && rooted) continue;
            int id=c.at(0,layer,0);
            if((builtSurface(nextKind) && id!=101 && id!=160) || terrain(nextKind) || id<0)
            {
                socket(j!=0,j?t:r,c.nearDetail());
                continue;
            }
            Point center=j?top:bottom, prev=center+radial(0)*(j?t:r);
            for(int i=1;i<=sides;++i)
            {
                Point next=center+radial(j?i:sides-i)*(j?t:r);
                quad(Bark,0,center,prev,next,next);
                prev=next;
            }
        }
        // Each bough has its own seed. Adding detailed roots or twigs,
        // or pruning a different branch, cannot move this branch.
        for(int i=0;i<4;++i)
        {
            int dx=i==0?1:i==1?-1:0, dz=i==2?1:i==3?-1:0;
            bool higher=c.kind(dx,0,dz)!=Crown;
            if(higher && c.kind(dx,1,dz)!=Crown) continue;
            Random bough{hash(c.x,c.y,c.z) ^ (0x9e3779b1u*(1+i))};
            bool spruce=c.at(0,0,0)==126;
            float twist=(bough.next()-.5f)*1.21f;
            Point away=unit({float(dx)-twist*dz,0,float(dz)+twist*dx});
            Point lateral{-away.z,0,away.x};
            Point joint=bottom+(top-bottom)*(.08f+.57f*bough.next());
            float length=.58f+.49f*bough.next();
            Point fork=joint+away*length+Point{0,(higher?.52f:spruce?-.09f:.13f)+bough.next()*.49f,0};
            float width=.05f+.067f*bough.next();
            tube(joint,fork,width,width*.68f,6,0);
            for(float sign : {-1.f,1.f})
            {
                float spread=sign*(.21f+.55f*bough.next());
                Point tip=fork+away*(.48f+.62f*bough.next())+lateral*spread+
                    Point{0,(higher?.36f:spruce?-.23f:.08f)+bough.next()*.63f,0};
                tube(fork,tip,width*.67f,.022f,4,0);
                float run=.29f+.46f*bough.next(),rise=.12f+bough.next()*.34f;
                if(c.nearDetail())
                {
                    Point twig=tip+away*run+Point{0,rise,0};
                    tube(tip,twig,.023f,.005f,3,0);
                    if((c.mode&High) && run>.46f)
                    {
                        Point offshoot=tip+lateral*(.69f*spread)+away*.17f+Point{0,rise*.61f,0};
                        tube(tip,offshoot,.014f,.002f,3,0);
                    }
                }
            }
        }
    }
    void foliage(const Cell& c,Random& random)
    {
        Canopy model=(c.mode&Learned) ? inferCanopy(c) : Canopy{{},1};
        bool needle=c.at(0,0,0)==91;
        float scale=(needle?.39f:.44f)+.46f*model.cover;
        auto leaf=[&](int i,int j,int k){return c.kind(i,j,k)==Crown;};
        Point open=unit({float(leaf(-1,0,0)-leaf(1,0,0)),
                         float(leaf(0,-1,0)-leaf(0,1,0))+.28f,
                         float(leaf(0,0,-1)-leaf(0,0,1))});
        // A conifer's leading shoot grows up. Below the tip the boughs
        // reach out, with increasing sag towards the end of each shoot.
        const bool leader=needle && !c.at(0,1,0) && leaf(0,-1,0);
        const bool high=c.nearDetail() && (c.mode&High);
        float phase=6.2831853f*random.next();
        float warmth=field(c.x+c.y/3,c.z-c.y/3);
        float cluster=.72f+.49f*random.next();
        float crown=field(c.x+63,c.z-28);
        // Vary the canopy in clumps across adjacent cells. Keep each
        // shoot anchored at its base. Air gaps between clumps reveal the
        // interior branches against the sky, including in silhouette.
        Point drift=open*((crown-.37f)*.64f);
        if(needle && !leader) drift.y-=.24f*(1-crown);
        // Four sprays persist across LODs. Bend three in high quality
        // instead of drawing eight overlapping flat cards per leaf block.
        int cards=c.nearDetail()?5:4;
        for(int i=0;i<cards;++i)
        {
            float angle=phase+2.39996f*i+random.next()*.71f;
            Point reach=unit(Point{std::cos(angle),0,std::sin(angle)}+
                Point{open.x,0,open.z}*(needle?1.22f:.63f));
            Point side{-reach.z,0,reach.x};
            Point center=Point{.5f,.5f,.5f}+drift+model.offset+open*(random.next()*.47f);
            center=center+reach*(random.next()*.67f)+Point{0,(random.next()-.5f)*.78f,0};
            float tilt=needle ? random.next()*.81f-.53f : -.16f+random.next()*1.56f;
            if(leader)
            {
                tilt+=i<2 ? 3.1f : .71f;
                center=center+Point{0,i<2?.42f:.13f,0};
            }
            float roll=(random.next()-.5f)*(needle?.84f:1.54f);
            float extent=scale*cluster;
            Point u=unit(side+Point{0,roll,0})*((needle?.43f:.54f)+random.next()*.25f)*extent;
            Point v=unit(reach+Point{0,tilt,0})*((needle?.68f:.61f)+random.next()*.30f)*extent;
            Point base=center-v,tip=center+v;
            float spread=(needle?.59f:.77f)+random.next()*.32f;
            Point normal=unit(open*.57f+Point{0,.53f+.36f*crown,0}+reach*.44f-side*(roll*.29f));
            uint8_t variant=uint8_t(255*(warmth*.58f+.42f*random.next()));
            auto section=[&](Point a,Point b,Point w1,Point w2,uint16_t bottom,uint16_t top) {
                shoot(Crown,0,a,b,w1,w2,center,normal,variant,bottom,top);
            };
            if(high && i<3)
            {
                float bend=needle && !leader ? .24f : .14f;
                Point mid=center+Point{0,bend*extent,0}+side*(roll*.13f);
                Point shoulder=u*(.93f+spread*.13f);
                section(base,mid,u,shoulder,127,64);
                section(mid,tip,shoulder,u*spread,64,0);
            }
            else section(base,tip,u,u*spread,127,0);
        }
    }
    void box(Kind k,Point a,Point b)
    {
        Point x{b.x-a.x,0,0},y{0,b.y-a.y,0},z{0,0,b.z-a.z};
        quad(k,0,a,a+y,a+x+y,a+x);
        quad(k,0,a+z,a+x+z,b,a+y+z);
        quad(k,0,a,a+z,a+y+z,a+y);
        quad(k,0,a+x,a+x+y,b,a+x+z);
        quad(k,0,a,a+x,a+x+z,a+z);
        quad(k,0,a+y,a+y+z,b,a+x+y);
    }
    // Post, ceiling and handheld lamps share the same eight glass panes.
    // Keep the foot, finial and handle inside the authored light cell.
    void lantern(bool post, bool mounted)
    {
        auto ring=[&](float y,float next,float r,float end,Kind k=Trim) {
            tube({.5f,y,.5f},{.5f,next,.5f},r,end,8,0,k);
        };
        if(post)
        {
            ring(0,.047f,.277f,.277f);
            ring(.047f,.11f,.277f,.146f);
        }
        else ring(.032f,.11f,0,.146f);
        ring(.11f,.158f,.146f,.223f);
        ring(.158f,.202f,.223f,.224f);
        ring(.202f,.208f,.224f,.189f);
        ring(.208f,.641f,.189f,.276f,Lantern);
        ring(.641f,.648f,.276f,.32f);
        ring(.648f,.7f,.32f,.32f);
        ring(.70f,.803f,.32f,.109f);
        ring(.803f,.832f,.109f,0);
        for(int i=0;i<8;i+=2)
        {
            float a=i*.78539816f;
            Point arm{std::cos(a),0,-std::sin(a)};
            tube(Point{.5f,.19f,.5f}+arm*.19f,Point{.5f,.66f,.5f}+arm*.28f,.018f,.018f,5,0,Trim);
        }
        if(post)
        {
            ring(.811f,.871f,.048f,.069f);
            ring(.871f,.959f,.069f,0);
        }
        else if(mounted)
        {
            ring(.82f,.95f,.036f,.036f);
            ring(.95f,1,.036f,.166f);
        }
        else
        {
            Point a{.404f,.792f,.5f};
            for(int i=1;i<=6;++i)
            {
                Point b{.5f-.096f*std::cos(i*.523599f),.792f+.164f*std::sin(i*.523599f),.5f};
                tube(a,b,.012f,.012f,4,0,Trim);
                a=b;
            }
        }
    }
    // A curved edge is decided by its two shared corners alone. The
    // midpoint is symmetric under reversal, also when only one section
    // has the high-detail LOD. Never move a waterline or a pinned edge.
    static Point midEdge(const Corner& a,const Corner& b)
    {
        float angle=dot(a.bend,b.bend);
        Point d=b.p-a.p;
        bool beach=((a.mix|b.mix)&127)!=0;
        // Round the transition into a terrace where one end of the
        // edge is nearly horizontal. Leave flat fields at one quad.
        if(angle<.06f || angle>.945f || (!beach && a.bend.y<.92f && b.bend.y<.92f)) return {};
        Point shift=(b.bend*dot(d,b.bend)-a.bend*dot(d,a.bend))*.18f;
        float squared=dot(shift,shift);
        return squared<1.e-5f ? Point{} : shift*(1.f/std::sqrt(1+100.f*squared));
    }
    static Corner average(const Corner& a,const Corner& b)
    {
        int grass=(a.mix/128+b.mix/128)/2, sand=(a.mix%128+b.mix%128)/2;
        return {(a.p+b.p)*.5f,unit(a.n+b.n),uint16_t(grass*128+sand)};
    }
    bool ground(const Cell& c,Quad& q,Quad* patches)
    {
        Corner g[9];
        constexpr int index[]={0,1,2,5,8,7,6,3};
        constexpr int child[]={0,1,4,3};
        for(int i=0;i<4;++i)
        {
            Corner vertex=corner(c,q.p[i],q.n[0]);
            g[index[i*2]]=vertex;
            q.p[i]=vertex.p; q.mix[i]=vertex.mix;
        }
        for(int i=0;i<4;++i) q.n[i]=g[index[i*2]].n;
        bool split=false;
        Point shift[4];
        for(int i=0;i<4;++i)
        {
            shift[i]=midEdge(g[index[i*2]],g[index[(i*2+2)%8]]);
            split|=dot(shift[i],shift[i])>1.e-6f;
        }
        if(!split)
        {
            faces.push_back(q);
            return false;
        }
        for(int i=0;i<4;++i)
        {
            Corner mid=average(g[index[i*2]],g[index[(i*2+2)%8]]);
            mid.p=mid.p+shift[i];
            g[index[i*2+1]]=mid;
        }
        g[4]=average(average(g[1],g[7]),average(g[3],g[5]));
        for(int i=0;i<4;++i)
        {
            int start=(i&1)+3*(i>>1);
            Quad& piece=patches[i];
            piece=q;
            piece.patch=uint8_t(i+1);
            for(int j=0;j<4;++j)
            {
                auto& v=g[start+child[j]];
                piece.p[j]=v.p; piece.n[j]=v.n; piece.mix[j]=v.mix;
            }
            faces.push_back(piece);
        }
        return true;
    }

    static Point groundPoint(const Quad& q,float u,float v,const Quad* patches=nullptr)
    {
        u=(std::max)(0.f,(std::min)(u,1.f));
        v=(std::max)(0.f,(std::min)(v,1.f));
        int x=u>=.5f,z=v>=.5f;
        const auto& plane=patches ? patches[x+2*z] : q;
        if(patches) {u=u*2-x; v=v*2-z;}
        // Match the renderer's 0-1-3 and 1-2-3 triangles.
        return u+v<1 ? plane.p[0]*(1-u-v)+plane.p[1]*u+plane.p[3]*v :
            plane.p[2]*(u+v-1)+plane.p[1]*(1-v)+plane.p[3]*(1-u);
    }
    // Broad patches of similar growth without a repeating per-block pattern.
    static float field(int x,int z)
    {
        int i=x>>2,j=z>>2;
        float u=(x&3)*.25f,v=(z&3)*.25f;
        auto value=[](int x,int z){return (hash(x,311,z)&255)/255.f;};
        return ((1-u)*value(i,j)+u*value(i+1,j))*(1-v)+((1-u)*value(i,j+1)+u*value(i+1,j+1))*v;
    }
    // The two roots of a spray sit on the same triangles as the walkable
    // surface. A few independent blades break the outline in grazing views.
    void spray(Random& random,const Quad& q,float height,Kind kind,const Quad* patches=nullptr)
    {
        float u=.07f+.86f*random.next(),v=.07f+.86f*random.next();
        float a=random.next()*6.2831853f;
        float reach=.097f+.143f*random.next();
        float du=reach*std::cos(a),dv=reach*std::sin(a);
        Point rootL=groundPoint(q,u-du,v-dv,patches),rootR=groundPoint(q,u+du,v+dv,patches);
        Point lean={.12f-1.65f*dv,1,1.59f*du};
        Point lift=lean*height;
        Point spread=(rootR-rootL)*.11f;
        Point sink{0,.018f,0};
        Point normal=unit({-dv*2,1,du*2});
        card(kind,q.source,rootL-sink,rootL+lift-spread,rootR+lift+spread,rootR-sink,
            normal,uint8_t(random.next()*255));
        Point root=groundPoint(q,u,v,patches);
        Point width=unit(rootR-rootL)*(.005f+.0065f*random.next());
        Point tip=root+(lean+normal*.17f)*(height*(.61f+.57f*random.next()));
        card(Blade,q.source,root-width,tip-width*.055f,tip+width*.055f,root+width,
            normal,uint8_t(random.next()*255));
    }
    // The lower leaves spread out to catch light. The inner leaves stand
    // upright. A stem and its flower share one wind seed and attachment.
    void rosette(Random& rng,int src,Point root,float size,int blooms)
    {
        const float turn=rng.next()*6.2831853f;
        for(int i=0;i<8;++i)
        {
            float a=turn+i*2.39996f;
            Point dir{std::cos(a),0,std::sin(a)};
            Point side=Point{-dir.z,0,dir.x}*(size*(.13f+.15f*rng.next()));
            Point tip=root+dir*(size*(.89f-.083f*i))+
                Point{0,size*(.26f+.093f*i+.29f*rng.next()),0};
            Point normal=unit(Point{0,1,0}-dir*(.32f+.19f*i));
            uint8_t seed=uint8_t(255*rng.next());
            if(blooms)
                card(Rosette,src,root-side*.66f,tip-side,tip+side,root+side*.66f,normal,seed);
            else
            {
                // A fern unfurls vertically then arches toward the light.
                Point bend=(root+tip)*.5f+Point{0,size*.27f,0}-dir*(.11f*size);
                Point shoulder=side*1.23f;
                shoot(Frond,src,root,bend,side*.63f,shoulder,bend,normal,seed,127,64);
                shoot(Frond,src,bend,tip,shoulder,side*.67f,bend,normal,seed,64,0);
            }
        }
        for(int i=0;i<blooms;++i)
        {
            float a=turn+i*2.39996f;
            Point dir{std::cos(a),0,std::sin(a)},side{-dir.z,0,dir.x};
            Point end=root+dir*(size*(.21f+.54f*rng.next()))+Point{0,size*(.82f+.62f*rng.next()),0};
            uint8_t seed=uint8_t(255*rng.next());
            Point stem=side*.007f;
            card(Blade,src,root-stem,end-stem,end+stem,root+stem,{0,1,0},seed);
            Point normal=unit(dir+Point{0,.27f+1.5f*rng.next(),0});
            float r=size*(.165f+.12f*rng.next());
            Point u=side*r,v=cross(normal,u);
            card(Blossom,src,end-u-v,end-u+v,end+u+v,end+u-v,normal,seed);
        }
    }
    void meadow(const Cell& c,Random& random,const Quad& q,const Quad* patches)
    {
        float growth=field(c.x,c.z);
        // Keep raised details off the paths and away from entries.
        bool edge=false,tree=false;
        for(int i=0;i<4;++i)
        {
            int x=i==0?1:i==1?-1:0,z=i==2?1:i==3?-1:0;
            int above=c.at(x,1,z);
            tree |= classify(above)==Bark;
            if(above==232 || above==233 || above==108 || above==109) return;
            edge |= c.kind(x,0,z)==Stone || c.kind(x,0,z)==Board || (above && classify(above)!=Bark);
        }
        float h=(.091f+.38f*growth)*(edge?.48f:1.f);
        int count=(c.mode&High)?5+int(4*growth):3;
        for(int i=0;i<count;++i)
            spray(random,q,h*(.54f+.83f*random.next()),Meadow,patches);
        if(edge && (c.mode&High))
        {
            // The corners against paving are pinned. Grow a broken,
            // low verge on that grass edge without occupying the path.
            for(int i=0;i<4;++i)
            {
                int x=i==0?1:i==1?-1:0,z=i==2?1:i==3?-1:0;
                if(c.kind(x,0,z)!=Stone || c.at(x,1,z)) continue;
                Point toward{float(x),0,float(z)},along{float(z),0,float(-x)};
                Point center=Point{.5f,.986f,.5f}+toward*.469f;
                for(float side : {-.24f,.24f})
                {
                    if(random.next()<.17f) continue;
                    Point root=center+along*(side+.12f*(random.next()-.5f));
                    Point width=along*(.093f+.115f*random.next());
                    Point tip=root+toward*.029f+along*(random.next()*.12f-.06f)+
                        Point{0,.085f+.07f*growth+.105f*random.next(),0};
                    card(Meadow,q.source,root-width,tip-width,tip+width,root+width,
                        unit(toward*.48f+Point{0,1,0}),uint8_t(255*random.next()));
                }
            }
        }
        if(!edge && (c.mode&High) && growth>.39f && random.next()<.40f)
            spray(random,q,h*1.25f,Seed,patches);
        if((c.mode&High) && (tree || (!edge && growth>.56f && random.next()<.19f)))
        {
            // Beside paving keep the whole fern inside its grass cell.
            float u=edge?.5f:.32f+.36f*random.next(),v=edge?.5f:.32f+.36f*random.next();
            float size=edge?.38f+.09f*growth:tree?.51f+.36f*growth:.22f+.24f*growth;
            rosette(random,q.source,groundPoint(q,u,v,patches),size,tree?0:2);
        }
    }
    void bank(const Cell& c,Random& random,const Quad& q,const Quad* patches)
    {
        bool water=false;
        for(int id:c.ids) if(id==76 || id==75) water=true;
        if(!water) return;
        bool submerged=c.at(0,1,0)!=0;
        if(submerged)
        {
            // Only scatter on the shallow edge beside a bank. Never grow
            // reeds through deep water, nor cover the lake bed in meshes.
            if(!(c.mode&High) || random.next()>.43f) return;
            if(!(terrain(c.kind(-1,1,0)) || terrain(c.kind(1,1,0)) ||
                 terrain(c.kind(0,1,-1)) || terrain(c.kind(0,1,1)))) return;
        }
        // Irregular, rounded and partially buried stones. Each ring is
        // sampled in the same order for the silhouette and shading normal.
        float growth=field(c.x,c.z);
        int count=submerged ? 2 : (c.mode&High)?3+int(2*random.next()):1;
        for(int i=0;i<count;++i)
        {
            float u=.14f+.72f*random.next(),v=.14f+.72f*random.next();
            Point center=groundPoint(q,u,v,patches);
            float r=.062f+random.next()*(i==0?.35f:.14f);
            Point top=center+Point{.04f*r,r*(.32f+.47f*random.next()),-.03f*r};
            Point sides[6];
            float turn=6.2831853f*random.next();
            for(int j=0;j<6;++j)
            {
                float a=j*1.0472f+turn;
                sides[j]=Point{std::cos(a),0,.76f*std::sin(a)}*(r*(.7f+.43f*random.next()));
            }
            uint8_t variation=uint8_t(random.next()*255);
            for(int j=0;j<6;++j)
            {
                Point a=sides[j],b=sides[(j+1)%6],base=center-Point{0,r*.81f,0};
                Point na=unit(unit(a)+Point{0,.91f,0}),nb=unit(unit(b)+Point{0,.91f,0});
                quad(Gravel,q.source,base+b,base+a,top+a*.59f,top+b*.59f);
                auto& wall=faces.back();
                wall.n[0]=unit(b); wall.n[1]=unit(a); wall.n[2]=na; wall.n[3]=nb;
                wall.variation=variation;
                quad(Gravel,q.source,top,top+b*.59f,top+a*.59f,top+a*.59f);
                auto& cap=faces.back();
                cap.n[0]={0,1,0}; cap.n[1]=nb; cap.n[2]=cap.n[3]=na;
                cap.variation=variation;
            }
        }
        if(!submerged && random.next()<.12f+.82f*growth)
        {
            int sprays=(c.mode&High)?5:2;
            for(int i=0;i<sprays;++i)
                spray(random,q,.45f+random.next()*(.58f+growth*.78f),Rush,patches);
        }
    }
    // Inset the body and bevel the perimeter of each masonry unit or plank.
    void panels(const Cell& c,const Quad& face)
    {
        // Match the shader's running bond in world space, including paving.
        Kind k=face.kind;
        bool plank=k==Board;
        int src=face.source,cols=plank?1:2,rows=k==Stone?2:4;
        Point a=face.p[0],u=face.p[1]-a,v=face.p[3]-a,n=face.n[0];
        bool paving=n.y>.9f;
        if(std::abs(paving?u.z:u.y)>.5f) { a=a+u; Point old=u; u=v; v=old*(-1.f); }
        if((paving?v.z:v.y)<0) { a=a+u+v; u=u*(-1.f); v=v*(-1.f); }
        auto continues=[&](Point dir) {
            Point out=dir+n;
            return c.at(int(dir.x),0,int(dir.z))==c.at(0,0,0)
                && !c.at(int(out.x),int(out.y),int(out.z));
        };
        bool before=continues(u*(-1.f)),after=continues(u);
        for(int j=0;j<rows;++j) for(int i=0;i<=cols;++i)
        {
            float shift=!plank && j%2?.5f:0.f;
            float left=(std::max)(0.f,(i-shift)/cols);
            float right=(std::min)(1.f,(i+1-shift)/cols);
            if(right<=left) continue;
            Point origin=a+u*left+v*(float(j)/rows);
            Point du=u*(right-left),dv=v*(1.f/rows);
            Point outer[]={origin,origin+du,origin+du+dv,origin+dv};
            // The two halves of a unit share the unclipped center as a
            // seed. Only its perimeter has a joint, even across chunks.
            Point mid=a+u*((i+.5f-shift)/cols)+v*((j+.5f)/rows);
            // The ends of a continuous deck board must match exactly.
            unsigned seed=hash(plank?0:c.x*4+int(mid.x*4),c.y*8+int(mid.y*8),c.z*4+int(mid.z*4));
            float rise=(plank?.006f:.010f)+(plank?.007f:.012f)*(seed&255)/255.f;
            float gap=(plank?.014f:.009f)+.006f*((seed>>8)&255)/255.f;
            Point inner[4];
            for(int t=0;t<4;++t)
            {
                bool start=t==0 || t==3;
                bool shared=plank ? (start?before:after) : shift && (start ? i==0 && before : i==cols && after);
                float inset=shared?0.f:(start?gap:-gap);
                inner[t]=outer[t]+u*inset+v*((t<2?1.f:-1.f)*gap*(k==Brick?.68f:1.f))+n*rise;
            }
            quad(k,src,inner[0],inner[1],inner[2],inner[3]);
            for(int t=0;t<4;++t)
            {
                int next=(t+1)%4;
                quad(k,src,outer[t],outer[next],inner[next],inner[t]);
            }
        }
    }
    // A continuous member has no chamfer at the internal join between
    // two blocks. At an exposed end the profile returns to the block edge.
    void timber(const Cell& c,const Quad& face)
    {
        Point n=face.n[0],right{n.z,0,-n.x},up{0,1,0};
        int x=int(right.x),z=int(right.z);
        Point origin=Point{.5f,0,.5f}+n*.5f-right*.5f;
        bool left=c.kind(-x,0,-z)!=Board, end=c.kind(x,0,z)!=Board;
        bool bottom=c.kind(0,-1,0)!=Board,top=c.kind(0,1,0)!=Board;
        Point rim[]={origin,origin+right,origin+right+up,origin+up};
        Point inner[4];
        for(int i=0;i<4;++i)
        {
            float u=(i==0 || i==3) ? (left?.039f:0.f) : (end?-.039f:0.f);
            float v=i<2 ? (bottom?.032f:0.f) : (top?-.032f:0.f);
            inner[i]=rim[i]+right*u+up*v+n*.018f;
        }
        quad(Beam,face.source,inner[0],inner[1],inner[2],inner[3]);
        for(int i=0;i<4;++i)
        {
            if(!(i==0 ? bottom : i==1 ? end : i==2 ? top : left)) continue;
            int j=(i+1)%4;
            quad(Beam,face.source,rim[i],rim[j],inner[j],inner[i]);
        }
        // A short foot and cap where the front of a post meets the
        // foundation or a crossbeam. Do not wrap a wall in mouldings.
        if(left && end && c.timberPost())
        {
            auto profile=[&](float y,float h,float depth) {
                Point a=origin+right*.027f+up*y+n*.016f;
                Point u=right*.946f,v=up*h,d=n*depth;
                Point lip=up*.022f;
                quad(Beam,face.source,a+d+lip,a+u+d+lip,a+u+d+v-lip,a+d+v-lip);
                quad(Beam,face.source,a,a+u,a+u+d+lip,a+d+lip);
                quad(Beam,face.source,a+d+v-lip,a+u+d+v-lip,a+u+v,a+v);
                quad(Beam,face.source,a,a+d+lip,a+d+v-lip,a+v);
                quad(Beam,face.source,a+d+lip+u,a+u,a+v+u,a+d+v-lip+u);
            };
            if(bottom && c.at(0,-1,0))
            {
                profile(.0f,.22f,.056f);
                profile(.23f,.079f,.035f);
            }
            if(!top && (c.kind(x,1,z)==Board || c.kind(-x,1,-z)==Board))
                profile(.866f,.134f,.064f);
        }
        // Recessed timber pegs are attached to the bearing end, not
        // repeated at every block in a run.
        if(!top || (left && end && bottom)) return;
        if(!left && !end && c.kind(0,-1,0)!=Board) return;
        Point peg=origin+right*(left?.2f:end?.8f:.5f)+up*.81f+n*.018f;
        for(int i=0;i<6;++i)
        {
            auto ring=[&](int j){
                return right*(.042f*std::cos(j*1.0472f))+up*(.042f*std::sin(j*1.0472f));
            };
            Point tip=peg+n*.019f;
            quad(Trim,face.source,peg+ring(i),peg+ring(i+1),tip+ring(i+1),tip+ring(i));
            quad(Trim,face.source,tip,tip+ring(i),tip+ring(i+1),tip+ring(i+1));
        }
    }

    // End-grain breaks are sparse along a clapboard. Only the exposed
    // lower lip of each course stands proud of the wall.
    void siding(const Quad& face)
    {
        Point n=face.n[0],right{n.z,0,-n.x},up{0,1,0};
        Point a=Point{.5f,0,.5f}+n*.5f-right*.5f;
        for(int i=0;i<4;++i)
        {
            Point edge=a+up*(i*.25f),low=edge+n*.038f,high=edge+up*.25f;
            quad(Board,face.source,low,low+right,high+right,high);
            quad(Board,face.source,edge,edge+right,low+right,low);
            quad(Board,face.source,edge,low,high,high);
            quad(Board,face.source,low+right,edge+right,high+right,high+right);
        }
    }

    // Keep beams on the solid side of an authored door. Both open and
    // closed halves are recognized but rendered by the source template.
    void jamb(const Cell& c,const Quad& face)
    {
        Point n=face.n[0],right{n.z,0,-n.x},up{0,1,0};
        Point a=Point{.5f,0,.5f}+n*.5f-right*.5f;
        auto door=[](int id){return id==232 || id==233 || id==108 || id==109;};
        auto rail=[&](Point p,Point u,Point v){
            Point d=n*.094f;
            quad(Beam,face.source,p+d,p+d+u,p+d+u+v,p+d+v);
            quad(Beam,face.source,p,p+u,p+u+d,p+d);
            quad(Beam,face.source,p+v+d,p+v+u+d,p+v+u,p+v);
            quad(Beam,face.source,p,p+d,p+d+v,p+v);
            quad(Beam,face.source,p+u+d,p+u,p+u+v,p+u+v+d);
        };
        int x=int(right.x),z=int(right.z);
        if(door(c.at(-x,0,-z))) rail(a,right*.115f,up);
        if(door(c.at(x,0,z))) rail(a+right*.885f,right*.115f,up);
        if(door(c.at(0,-1,0))) rail(a,right,up*.152f);
    }

    // A half-height sill box is recognized only at the base of a pane.
    // Leave slabs on paths, upper slabs and stairs completely unchanged.
    void sill(const Cell& c,const Quad& face,Random& rng)
    {
        if(face.n[0].y<.99f || std::abs(face.p[0].y-.5f)>.001f || c.at(0,1,0) || !c.at(0,-1,0)) return;
        bool window=false;
        for(int i=0;i<4;++i)
        {
            int x=i==0?1:i==1?-1:0,z=i==2?1:i==3?-1:0;
            if(c.kind(x,1,z)==Pane && (c.kind(x,0,z)==Brick || c.kind(x,0,z)==Board || c.kind(x,0,z)==Stone))
                window=true;
        }
        if(!window) return;
        box(Beam,{.0f,.5f,.0f},{1,.57f,.074f});
        box(Beam,{.0f,.5f,.926f},{1,.57f,1});
        box(Beam,{.0f,.5f,.074f},{.074f,.57f,.926f});
        box(Beam,{.926f,.5f,.074f},{1,.57f,.926f});
        box(Soil,{.074f,.50f,.074f},{.926f,.52f,.926f});
        Quad patch=face;
        for(auto& p:patch.p) p=Point{.5f,.52f,.5f}+(p-Point{.5f,.5f,.5f})*.78f;
        for(int i=0;i<4;++i) spray(rng,patch,.12f+.18f*rng.next(),Meadow);
        for(int i=0;i<6;++i)
        {
            float u=.17f+.32f*(i%3)+rng.next()*.07f,v=.19f+.53f*(i/3)+rng.next()*.08f;
            rosette(rng,face.source,groundPoint(patch,u,v),.27f+.16f*rng.next(),3);
        }
    }

    void chimney(const Cell& c)
    {
        if(c.at(0,0,0)!=68 || c.at(0,-1,0)!=68 || c.at(0,1,0)) return;
        for(int x=-1;x<=1;++x) for(int z=-1;z<=1;++z)
            if((x||z) && (c.at(x,0,z) || c.at(x,1,z))) return;
        box(Stone,{-.048f,.85f,-.048f},{1.048f,.943f,1.048f});
        box(Trim,{-.015f,1,-.015f},{1.015f,1.026f,1.015f});
        box(Stone,{-.082f,1.026f,-.082f},{1.082f,1.115f,1.082f});
        box(Trim,{.205f,1.115f,.205f},{.795f,1.146f,.795f});
        box(Brick,{.13f,1.115f,.13f},{.87f,1.235f,.215f});
        box(Brick,{.13f,1.115f,.785f},{.87f,1.235f,.87f});
        box(Brick,{.13f,1.115f,.215f},{.215f,1.235f,.785f});
        box(Brick,{.785f,1.115f,.215f},{.87f,1.235f,.785f});
    }

    // Three curved strips make a shallow clay channel. Its thick bottom
    // lip overlaps the preceding course. There is a closed backing plane.
    void tiles(Point a,Point u,Point v)
    {
        Point n=unit(cross(u,v));
        const size_t start=faces.size();
        quad(Roof,0,a,a+u,a+u+v,a+v);
        for(int j=0;j<3;++j) for(int i=0;i<3;++i)
        {
            auto ridge=[](float t){float x=2*t-1;return .047f*x*x;};
            auto point=[&](int k,bool high){
                float t=k/3.f;
                return a+u*((i+t)/3.f)+v*((j+(high?1.f:0.f))/3.f)+n*((high?.006f:.061f)+ridge(t));
            };
            Point left=point(0,false),back=point(0,true);
            for(int k=1;k<=3;++k)
            {
                Point right=point(k,false),farEdge=point(k,true);
                quad(Roof,0,left,right,farEdge,back);
                auto slope=[&](int t){return unit(n+unit(v)*.108f-u*((t/3.f-.5f)*1.13f));};
                faces.back().n[0]=faces.back().n[3]=slope(k-1);
                faces.back().n[1]=faces.back().n[2]=slope(k);
                Point foot=a+u*((i+(k-1)/3.f)/3.f)+v*(j/3.f);
                quad(Roof,0,foot,foot+u*(1.f/9.f),right,left);
                left=right;
                back=farEdge;
            }
            if(i==0) quad(Roof,0,a+v*(j/3.f),point(0,false),point(0,true),a+v*((j+1)/3.f));
            if(i==2) quad(Roof,0,point(3,false),a+u+v*(j/3.f),a+u+v*((j+1)/3.f),point(3,true));
        }
        // Project one patch of the stair's original finish over the whole
        // slope. A lip and its curved tile share the same sample at a join.
        auto part=[](float s){return int(.5f+127*(std::max)(0.f,(std::min)(1.f,s)));};
        for(size_t i=start;i<faces.size();++i)
        {
            Quad& q=faces[i];
            q.variation=1;
            for(int j=0;j<4;++j)
            {
                Point d=q.p[j]-a;
                q.mix[j]=uint16_t(part(dot(d,u))*128+part(1.f-.5f*dot(d,v)));
            }
        }
    }
    // Require a rising run of matching stair blocks, not an isolated step.
    bool roof(const Cell& c)
    {
        for (int axis=0;axis<2;++axis) for(int sign : {-1,1})
        {
            int x=axis?0:sign,z=axis?sign:0;
            int id=c.at(0,0,0);
            if(c.at(x,1,z)!=id && c.at(-x,-1,-z)!=id) continue;
            if(c.at(z,0,x)!=id && c.at(-z,0,-x)!=id) continue;
            Point uphill{float(x),1,float(z)}, across{float(-z),0,float(x)};
            Point a=Point{.5f,.5f,.5f}-(uphill+across)*.5f;
            Point b=a+across,d=a+uphill,e=b+uphill;
            Point down{0,-.15f,0};
            if(c.nearDetail()) tiles(a,across,uphill);
            else quad(Roof,0,a,b,e,d);
            quad(Board,0,d+down,e+down,b+down,a+down);
            // Carry a supporting gable up to the pitched underside. Do
            // not fill the open eaves or the air above a door or window.
            Kind wall=c.kind(0,-1,0);
            if(wall==Stone || wall==Brick || wall==Board)
            {
                Point vertical{0,1,0};
                quad(wall,0,a,d,d-vertical,d-vertical);
                quad(wall,0,b,e-vertical,e,e);
            }
            Point p[]={a,b,e,d};
            for(int i=0;i<4;++i)
            {
                Point l=p[i],r=p[(i+1)%4];
                quad(Board,0,l+down,r+down,r,l);
                // A timber fascia is only exposed at a free verge.
                if(c.nearDetail() && (i==1 || i==3))
                {
                    int side=i==1?1:-1;
                    // A sloping support hides the sawtooth joints where
                    // the wall reaches the underside of the roof. Keep the
                    // original gable opening wherever support is absent.
                    if((wall==Brick || wall==Board || wall==Stone) && !c.at(-z*side,-1,x*side))
                    {
                        Point out=across*(.11f*side),foot{0,-.34f,0},lip{0,-.31f,0};
                        Point bevel=out*.74f;
                        quad(Beam,0,l+lip+out,r+lip+out,r+down+out,l+down+out);
                        quad(Beam,0,l+foot+bevel,r+foot+bevel,r+lip+out,l+lip+out);
                        quad(Beam,0,l+foot,r+foot,r+foot+bevel,l+foot+bevel);
                    }
                    if (c.at(-z*side,0,x*side)) continue;
                    Point offset=across*(side*.05f);
                    Point low{0,-.23f,0},high{0,.055f,0};
                    quad(Board,0,l+low+offset,r+low+offset,r+high+offset,l+high+offset);
                    quad(Board,0,l+high+offset,r+high+offset,r+high,l+high);
                    quad(Board,0,l+low,r+low,r+low+offset,l+low+offset);
                }
            }
            return true;
        }
        return false;
    }
    bool ridge(const Cell& c)
    {
        for(int axis=0;axis<2;++axis)
        {
            int x=axis?0:1,z=1-x;
            if(c.kind(x,-1,z)!=Roof || c.kind(-x,-1,-z)!=Roof) continue;
            if(c.at(z,0,x)!=c.at(0,0,0) && c.at(-z,0,-x)!=c.at(0,0,0)) continue;
            // Join opposing pitches at a low ridge.
            Point side{float(x),0,float(z)},along{float(-z),0,float(x)};
            Point a=Point{.5f,0,.5f}-(along+side)*.5f,b=a+side;
            Point peak=(a+b)*.5f+Point{0,.42f,0},down{0,-.16f,0};
            quad(Roof,0,a,a+along,peak+along,peak);
            quad(Roof,0,peak,peak+along,b+along,b);
            quad(Board,0,a+down,b+down,b+down+along,a+down+along);
            quad(Board,0,a+down,a,peak,b+down);
            quad(Board,0,b+down,peak,b,b);
            quad(Board,0,b+down+along,peak+along,a+along,a+down+along);
            quad(Board,0,b+down+along,b+along,peak+along,peak+along);
            quad(Roof,0,a+down,a+down+along,a+along,a);
            quad(Roof,0,b+down,b,b+along,b+down+along);
            if(c.nearDetail())
            {
                // A continuous barrel cap hides the end of either pitch.
                Point center=peak-Point{0,.15f,0};
                auto arc=[&](int i){float a=i*.523599f;return center+side*(.161f*std::cos(a))+Point{0,.232f*std::sin(a),0};};
                for(int i=0;i<6;++i)
                {
                    Point l=arc(i),r=arc(i+1);
                    quad(Roof,0,r,r+along,l+along,l);
                    if(!c.at(z,0,-x)) quad(Roof,0,center,r,l,l);
                    if(!c.at(-z,0,x)) quad(Roof,0,center+along,l+along,r+along,r+along);
                }
            }
            return true;
        }
        return false;
    }
    void window(const Cell& c,int src,Point n,float inset,bool storefront)
    {
        // Borders only on the perimeter of a group of panes. Trim is
        // rendered by the glass task and never changes collision or picking.
        Point across{n.z,0,-n.x},up{0,1,0};
        Point a=Point{.5f,0,.5f}+n*(.5f-inset)-across*.5f;
        auto rail=[&](float x0,float y0,float x1,float y1,float depth,uint8_t finish=255) {
            size_t start=faces.size();
            Point l=a+across*x0+up*y0,r=a+across*x1+up*y0;
            Point h=up*(y1-y0),d=n*depth;
            quad(Trim,src,l+d,r+d,r+h+d,l+h+d);
            quad(Trim,src,l,r,r+d,l+d);
            quad(Trim,src,l+h+d,r+h+d,r+h,l+h);
            quad(Trim,src,l,l+d,l+h+d,l+h);
            quad(Trim,src,r+d,r,r+h,r+h+d);
            if(storefront)
                for(size_t k=start;k<faces.size();++k) faces[k].variation=finish;
        };
        if(storefront)
        {
            // Continuous extrusions across a shopfront. A shared seam
            // belongs to just one cell. Keep the actual aperture open.
            if(c.kind(0,-1,0)!=Pane)
            {
                rail(0,0,1,.062f,inset+.127f,192);
                rail(0,.062f,1,.094f,inset+.084f,192);
                rail(0,.013f,1,.028f,inset+.134f,128);
            }
            else rail(0,0,1,.023f,.046f);
            if(c.kind(0,1,0)!=Pane)
            {
                rail(0,.94f,1,1,inset+.026f);
                rail(0,.964f,1,.995f,inset+.084f,192);
                rail(0,.684f,1,.708f,.041f);
            }
            if(c.kind(-int(across.x),0,-int(across.z))!=Pane)
            {
                rail(0,0,.043f,1,inset+.015f);
                rail(.043f,0,.059f,1,.029f,64);
            }
            if(c.kind(int(across.x),0,int(across.z))!=Pane)
            {
                rail(.957f,0,1,1,inset+.015f);
                rail(.941f,0,.957f,1,.029f,64);
            }
            else rail(.976f,0,1,1,.063f);
            return;
        }
        if(c.kind(0,-1,0)!=Pane)
        {
            rail(0,0,1,.063f,.185f+inset);
            rail(.015f,.063f,.985f,.107f,.126f+inset);
        }
        rail(.487f,.025f,.513f,.975f,.042f);
        rail(.025f,.486f,.975f,.514f,.044f);
        if(c.kind(0,1,0)!=Pane) rail(0,.92f,1,1,.09f+inset);
        if(c.kind(-int(across.x),0,-int(across.z))!=Pane) rail(0,0,.065f,1,.075f+inset);
        if(c.kind(int(across.x),0,int(across.z))!=Pane) rail(.935f,0,1,1,.075f+inset);
    }
    // Store two continuous weights in the spare shape coordinates. The
    // first follows damp ground, the second follows shelter under an eave,
    // sill or post. All bevels use distances in the original block frame.
    void contacts(const Cell& c,Point n,size_t first)
    {
        int x=int(n.x),z=int(n.z);
        auto ground=[](Kind k){return terrain(k) || k==Stone;};
        auto cover=[](Kind k){return builtSurface(k) || k==Roof || k==Pane;};
        bool wall=std::abs(n.y)<.01f;
        bool foot=wall && ground(c.kind(x,-1,z));
        bool head=wall && (cover(c.kind(x,1,z)) || c.kind(0,1,0)==Pane);
        bool left=wall && cover(c.kind(x-z,0,z+x));
        bool right=wall && cover(c.kind(x+z,0,z-x));
        if(wall && !foot && !head && !left && !right) return;
        if(!wall && n.y<.99f) return;
        for(size_t i=first;i<faces.size();++i)
        {
            Quad& q=faces[i];
            if(!builtSurface(q.kind)) continue;
            for(int j=0;j<4;++j)
            {
                Point p=q.p[j];
                float damp=0,shade=0;
                if(wall)
                {
                    float u=.5f+(p.x-.5f)*z-(p.z-.5f)*x;
                    if(foot) damp=1-p.y;
                    if(head) shade=p.y;
                    if(left) shade=(std::max)(shade,1-u);
                    if(right) shade=(std::max)(shade,u);
                }
                else
                {
                    auto edge=[&](int dx,int dz,float w) {
                        if(terrain(c.kind(dx,0,dz))) damp=(std::max)(damp,w);
                        if(cover(c.kind(dx,1,dz))) shade=(std::max)(shade,w);
                    };
                    edge(-1,0,1-p.x); edge(1,0,p.x); edge(0,-1,1-p.z); edge(0,1,p.z);
                }
                auto quantize=[](float f){return int(127*(std::max)(0.f,(std::min)(1.f,f))+.5f);};
                q.mix[j]=uint16_t(quantize(damp)*128+quantize(shade));
            }
        }
    }
    // Source provides the lighted, culled quads in local cell coordinates.
    template<class Source> void build(const Cell& c,int count,Source source)
    {
        faces.clear();
        Kind k=c.kind(0,0,0);
        if(!count || k==Original) return;
        Random random{hash(c.x,c.y,c.z)};
        if(k==Lantern)
        {
            if(c.at(1,0,0) || c.at(-1,0,0) || c.at(0,0,1) || c.at(0,0,-1)) return;
            if(c.at(0,-1,0) && !c.at(0,1,0)) lantern(true,false);
            else if(!c.at(0,-1,0) && c.kind(0,1,0)!=Lantern && c.nearDetail()) lantern(false,c.at(0,1,0)!=0);
            return;
        }
        if(k==Roof) { roof(c); return; }
        if(k==Brick && ridge(c)) return;
        if(k==Crown) { foliage(c,random); return; }
        if(k==Bark)
        {
            bool tree=false;
            for(int x=-1;x<=1;++x) for(int z=-1;z<=1;++z)
                tree |= c.kind(x,0,z)==Crown || c.kind(x,1,z)==Crown;
            if(!c.squareLog(0) && (tree || c.kind(0,1,0)==Bark || c.kind(0,-1,0)==Bark))
            { trunk(c,random); return; }
        }
        bool post=c.timberPost();
        uint8_t shore=(k==Sand || k==Grass || k==Soil || k==Bark) ? c.waterLine() : 0;
        for(int f=0;f<count;++f)
        {
            Quad q=source(f);
            // Preserve the authored fence connections and slab orientation.
            if(c.at(0,0,0)==160 || c.at(0,0,0)==101)
            {
                q.kind=Board; q.source=f;
                faces.push_back(q);
                if(c.at(0,0,0)==160 && c.nearDetail()) sill(c,q,random);
                continue;
            }
            for(const auto& p : q.p)
                if ((p.x!=0 && p.x!=1) || (p.y!=0 && p.y!=1) || (p.z!=0 && p.z!=1))
                { faces.clear(); return; }
            q.kind=k; q.source=f;
            if(k==Bark) q.variation=shore;
            Point n=q.n[0];
            size_t first=faces.size();
            if(terrain(k))
            {
                q.variation=shore;
                if (k==Grass && n.y<-.5f) q.kind=Soil;
                Quad pieces[4];
                const Quad* patches=ground(c,q,pieces) ? pieces : nullptr;
                if(n.y>.9f && c.nearDetail())
                {
                    int above=c.at(0,1,0);
                    if(k==Grass && !above) meadow(c,random,q,patches);
                    if(k==Sand && (!above || above==75 || above==76)) bank(c,random,q,patches);
                }
            }
            else if(c.nearDetail() && std::abs(n.y)<.01f && (k==Stone || k==Brick || k==Board))
            {
                if(k==Board)
                {
                    if(post || (c.kind(0,-1,0)!=Board && c.kind(0,1,0)!=Board)) timber(c,q);
                    else siding(q);
                }
                else panels(c,q);
                jamb(c,q);
            }
            else if((k==Stone || (k==Board && !post)) && n.y>.99f && c.nearDetail() && !c.at(0,1,0))
                panels(c,q);
            else if(k==Pane)
            {
                // The alpha-tested cube can expose interior faces between
                // panes. Do not put a second silvered sheet inside a window.
                if(c.kind(int(n.x),int(n.y),int(n.z))==Pane) continue;
                if(!c.nearDetail() || std::abs(n.y)>.01f) { faces.push_back(q); continue; }
                int left=c.at(int(n.z),0,int(-n.x)),right=c.at(int(-n.z),0,int(n.x));
                auto pier=[](int id){ return id==10 || id==50; };
                auto support=[&](int id){
                    Kind s=classify(id);
                    return pier(id) || s==Pane || s==Board || s==Brick || s==Stone;
                };
                bool framed=support(left) && support(right);
                bool storefront=framed && (pier(left) || pier(right) || pier(c.at(0,-1,0)) || pier(c.at(0,1,0)));
                float inset=framed ? .13f : 0.f;
                for(auto& p:q.p) p=p-n*inset;
                if(storefront) q.variation=255;
                faces.push_back(q);
                window(c,f,n,inset,storefront);
            }
            else faces.push_back(q);
            if(c.nearDetail() && builtSurface(k)) contacts(c,n,first);
        }
        if(c.nearDetail() && k==Stone) chimney(c);
    }
};
}}
