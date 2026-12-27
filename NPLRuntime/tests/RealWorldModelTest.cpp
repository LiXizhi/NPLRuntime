#include "BMaxModel/VoxelSurfaceCage.h"
#include "BMaxModel/AnimalSurface.h"
#include "BMaxModel/VoxelBoundary.h"
#include "BMaxModel/RealWorldLoft.h"
#include "BMaxModel/CharacterLod.h"
#include "BMaxModel/CharacterWalk.h"
#include <array>
#include <map>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <tuple>

using namespace ParaEngine::RealWorld::Surface;

#define CHECK(test) do { if (!(test)) { std::fprintf(stderr, "line %d: %s (mask %d style %d)\n", __LINE__, #test, mask, style); std::exit(1); } } while (0)
static int mask, style;

template<class Occupied>
static std::vector<Face> sample(int n, Occupied occupied)
{
    std::vector<Face> faces;
    for (int z=0; z<n; ++z) for (int y=0; y<n; ++y) for (int x=0; x<n; ++x)
    {
        if (!occupied(x,y,z)) continue;
        for (int side=0; side<6; ++side)
        {
            int p[3] = {x,y,z};
            p[side/2] += side&1 ? 1 : -1;
            if (!occupied(p[0],p[1],p[2]))
                faces.push_back({{x,y,z}, x ? 0xff220800u : 0xffdec890u, (uint8_t)side,
                    (uint8_t)(y+1), (uint8_t)(x ? 50 : 0)});
        }
    }
    return faces;
}

using Coord = std::array<int,3>;
static Coord point(Point p)
{
    return {{int(std::lround(p.x*10000)),int(std::lround(p.y*10000)),int(std::lround(p.z*10000))}};
}

static int inspect(const std::vector<Face>& faces, Style s, bool closed=true)
{
    style = s;
    std::map<std::pair<Coord,Coord>,int> winding;
    std::map<Coord,std::array<uint8_t,8>> skin;
    int count = 0, blends = 0;
    int n = Cage(faces).build(s,[&](Vertex a, Vertex b, Vertex c, Vertex d, int material) {
        ++count;
        const Vertex v[4] = {a,b,c,d};
        for (int k=0; k<4; ++k)
        {
            const auto& w = v[k];
            CHECK(std::abs(w.n.dot(w.n)-1.f) < .001f);
            CHECK((w.color&0xff000000u)==0xff000000u);
            CHECK(material==50 ? (w.color&255)==0 : (w.color&255)>110);
            Coord p = point(w.p), q = point(v[(k+1)&3].p);
            if (p!=q) winding[std::minmax(p,q)] += p<q ? 1 : -1;
            int sum = 0;
            std::array<uint8_t,8> weights{};
            for (int j=0; j<4; ++j)
            {
                CHECK(!j || !w.weights[j] || w.weights[j-1]);
                sum += w.weights[j];
                weights[j*2] = w.bones[j];
                weights[j*2+1] = w.weights[j];
            }
            CHECK(sum==255);
            if (w.weights[1]) ++blends;
            if (s==Organic && mask==255)
            {
                auto where = skin.emplace(p,weights);
                CHECK(where.second || where.first->second==weights);
            }
        }
        Point area = (c.p-a.p).cross(d.p-b.p);
        CHECK(std::isfinite(area.dot(area)));
        CHECK((b.p-a.p).cross(c.p-a.p).dot(a.n+b.n+c.n)>0.f);
        CHECK((c.p-a.p).cross(d.p-a.p).dot(a.n+c.n+d.n)>0.f);
    });
    CHECK(count==n && count>0);
    if (closed) for (auto& e : winding) CHECK(e.second==0);
    if (s==Organic && mask==255) CHECK(blends>0);
    if (s==Hard) CHECK(blends==0);
    return count;
}

// Optional native cross-check of the streams produced by the NPL pack test.
// Each line is "name boneCount expectedQuads" followed by the numeric stream.
static void checkProfiles(const char* path)
{
    std::ifstream file(path);
    std::string row;
    int count=0;
    while (std::getline(file,row))
    {
        std::istringstream values(row);
        std::string name,stream;
        int bones,quads;
        CHECK(values>>name>>bones>>quads);
        CHECK(std::getline(values>>std::ws,stream));
        Loft model;
        if (!model.build(stream,bones))
        {
            std::fprintf(stderr,"invalid profile %s\n",name.c_str());
            std::exit(1);
        }
        size_t indices=0;
        for (auto& buffer : model.indices)
        {
            indices+=buffer.size();
            for (auto i : buffer) CHECK(i<model.vertices.size());
        }
        CHECK(quads>0 && quads<=10922 && indices>=size_t(quads*6) && indices<=65535);
        // All profiles keep the 16-bit ceiling. Ordinary coats receive up to
        // 900 tapered triangles, quilled coats up to 2200 three-facet spines.
        CHECK(indices<=size_t(quads*6+(model.spines ? 2200*9 : model.coated ? 900*3 : 0)));
        for (const auto& v : model.vertices)
        {
            CHECK(std::isfinite(v.p.dot(v.p)));
            CHECK(std::abs(v.n.dot(v.n)-1.f)<.001f);
            int weight=0;
            for (int k=0; k<4; ++k)
            {
                CHECK(v.bones[k]<(std::max)(1,bones));
                weight+=v.weights[k];
            }
            CHECK(weight==255);
        }
        ++count;
    }
    CHECK(count>0);
    std::printf("Verified %d native profiles.\n",count);
}

static void checkVoxelBoundary()
{
    // One coarse octant beside one occupied sub-octant. Ignore any
    // cached face masks, including a fully black voxel at the seam.
    struct Node
    {
        int mask,children;
        uint8_t childOffsets[8];
        int GetBaseChunkOffset() const { return 0; }
        uint32_t GetColor32() const { return children ? 0xa04212u : 0; }
        bool IsLeaf() const { return !children; }
        bool IsSolid() const { return mask==255; }
        bool IsBlockAt(int i) const { return mask&(1<<i); }
        bool IsChildAt(int i) const { return children&(1<<i); }
    };
    std::vector<std::vector<Node>> chunks={{{3,2,{0,1}},{1,0,{}}}};
    std::vector<Face> faces;
    int depth=-1;
    CHECK(voxelBoundary(chunks,faces,depth) && depth==2 && faces.size()==28);
    int black=0;
    for (auto& f : faces)
    {
        CHECK(!(f.cell[0]==1 && !f.cell[1] && !f.cell[2] && f.side==1));
        if (f.color==0xff000000u) { CHECK(f.cell[0]==2 && f.side!=0); ++black; }
    }
    CHECK(black==5);
    chunks[0][0].childOffsets[1]=99;
    CHECK(!voxelBoundary(chunks,faces,depth) && faces.size()==28);
    chunks[0][0].childOffsets[1]=0;
    CHECK(!voxelBoundary(chunks,faces,depth));
}

static void checkAnatomy()
{
    CHECK(FiberMark::wool(133) && FiberMark::wool(71) && !FiberMark::wool(10));
    CHECK(FiberMark::carpetSide(234,0xf301)==5 && FiberMark::carpetSide(249,5)==4);
    CHECK(FiberMark::carpetSide(74,0)<0 && FiberMark::carpetSide(234,6)<0);
    auto solid=[](int x,int y,int z) {
        if (x<0 || z<0 || y<0 || x>=16 || z>=7 || y>=12) return false;
        if (y<4) return (x==3 || x==9) && (z==1 || z==5);
        if (y<7) return x>=1 && x<=11 && std::abs(z-3)<=(y==5 ? 3 : 2);
        if (y<10) return x>=9 && x<=14 && std::abs(z-3)<=(y==8 ? 3 : 2);
        return x==11 && (z==1 || z==5);
    };
    struct Cell { bool solid; };
    std::vector<Cell> cells;
    for (int z=0;z<7;++z) for (int y=0;y<12;++y) for (int x=0;x<16;++x)
        cells.push_back({solid(x,y,z)});
    const int dims[]={16,12,7},stride[]={1,16,192};
    AnimalAnatomy graph;
    graph.trace(cells,dims,stride,2,{12.5f,8.5f,3.5f});
    CHECK(graph.spine.size()==16 && graph.limbs.size()==6);
    CHECK(graph.region({9.5f,.5f,1.5f})==AnimalAnatomy::Foot);
    CHECK(graph.region({11.5f,11.5f,1.5f})==AnimalAnatomy::Ear);
    CHECK(graph.sculpt({11.5f,11.5f,1.5f},{0,1,0}).y>11.5f);
    auto faces=sample(16,solid);
    for (auto& f : faces)
    {
        f.material=0;
        f.color=f.cell[0]==12 && f.cell[1]==8 ? 0xff101010u : 0xffbf7421u;
    }
    auto count=[&](AnimalSurface::Mode m,std::vector<FiberMark> hints,int budget) {
        int n=0;
        bool ok=AnimalSurface::build(faces,m,[&](Vertex a,Vertex b,Vertex c,Vertex d,int) {
            ++n;
            for (auto& v : {a,b,c,d})
            {
                CHECK(std::abs(v.n.dot(v.n)-1)<.001f);
                CHECK(v.weights[0]+v.weights[1]+v.weights[2]+v.weights[3]==255);
            }
            CHECK((b.p-a.p).cross(c.p-a.p).dot(a.n+b.n+c.n)>0);
            CHECK((c.p-a.p).cross(d.p-a.p).dot(a.n+c.n+d.n)>0);
        },hints,budget);
        CHECK(ok==(n>0) && n<=budget);
        return n;
    };
    int body=count(AnimalSurface::Parts,{},MaxQuads);
    int detailed=count(AnimalSurface::Detect,{},MaxQuads);
    CHECK(body && detailed>body);
    CHECK(count(AnimalSurface::Skeleton,{},MaxQuads)>0);
    CHECK(count(AnimalSurface::Detect,{},8192)>0);
    CHECK(count(AnimalSurface::Detect,{},1)==0);
    FiberMark marker={{5.5f,5.5f,7},{0,0,1},0xff6986fbu,true};
    int feather=count(AnimalSurface::Detect,{marker},MaxQuads);
    marker.feather=false;
    int wool=count(AnimalSurface::Detect,{marker},MaxQuads);
    CHECK(feather>wool && wool>detailed);
}

static void checkWingSlices()
{
    // Uniform mass puts the centre at 8.5. Reversing the head should
    // mirror both wings' attachment points along the 17-slice spine.
    struct Cell { bool solid; };
    const int dims[]={17,11,9},stride[]={1,17,187};
    std::vector<Cell> cells(17*11*9,Cell{true});
    for (int direction : {-1,1})
    {
        AnimalAnatomy graph;
        graph.trace(cells,dims,stride,2,{8.5f+direction*4.f,8.5f,4.5f});
        CHECK(graph.winged && graph.limbs.size()==2);
        CHECK(graph.slice(-1.f)==0 && graph.slice(17.f)==16);
        for (const auto& wing : graph.limbs)
        {
            CHECK(wing.part==AnimalAnatomy::Wing);
            CHECK(wing.root.x==8.5f);
            CHECK(wing.middle.x==8.5f-direction*2.f);
            CHECK(wing.tip.x==8.5f-direction*5.f);
        }
    }
}

static void checkFalsePositives()
{
    // Furniture with exactly two pairs of vertical supports. Painting a
    // pair of dots on a round prop must not turn it into a face either.
    for (bool rotated : {false,true}) for (int object=0;object<4;++object)
    {
        auto faces=sample(18,[&](int x,int y,int z) {
            if (rotated) std::swap(x,z);
            if (x<0 || y<0 || z<0 || x>=18 || y>=18 || z>=18) return false;
            if (object==0 || object==1)
                return x<16 && z<10 && ((y>=7 && y<=7+object*3) ||
                    (y<7 && (x==3 || x==12) && (z==1 || z==8)));
            if (object==2) return (x-8)*(x-8)+3*(y-5)*(y-5)+4*(z-4)*(z-4)<=64;
            bool axle=((x-4)*(x-4)<=1 || (x-13)*(x-13)<=1) && (z<2 || (z>=7 && z<9));
            return (axle && y<4) || (x<18 && y>=2 && y<6 && z>=1 && z<=7) ||
                (x>=3 && x<13 && y>=6 && y<=8 && z>=2 && z<=6);
        });
        for (auto& f : faces)
        {
            int x=f.cell[rotated ? 2 : 0],y=f.cell[1];
            f.material=0;
            f.color=(object==2 && x==13 && y==6) || (object==3 && x==11 && y==7) ?
                0xff111111u : 0xffde9628u;
        }
        CHECK(!faces.empty());
        CHECK(!AnimalSurface::build(faces,AnimalSurface::Detect,
            [](Vertex,Vertex,Vertex,Vertex,int){ CHECK(false); }));
    }
}

static void checkAppearance()
{
    using ParaEngine::RealWorld::Appearance;
    const std::string code="R1 4 1 2 110 4963525 65 80 2 1 783 568 113 844 683 228 1 783 568 796 844 683 911";
    Appearance p;
    CHECK(Appearance::parse(code,p));
    CHECK(p.kind==Appearance::Creature && p.eyes==Appearance::Marked && p.regions.size()==2);
    for (std::string bad : {"", "R1", "R2 0 0 0 60 12 0 0 0", "R1 -1 0 0 60 12 0 0 0",
        "R1 5 0 1 60 12 0 0 0","R1 4 0 2 60 12 0 0 0","R1 3 0 1 60 12 0 0 1 2 0 0 0 1 1 1",
        "R1 4 0 0 161 12 0 0 0","R1 4 0 0 60 16777216 0 0 0","R1 4 0 0 40 0 0 0 33",
        "R1 4 0 0 40 0 0 0 1 5 1 0 0 1 1 1","R1 4 0 0 40 0 0 0 1 5 1 0 0 2 1 1025"})
        CHECK(!Appearance::parse(bad,p));
    CHECK(!Appearance::parse(code+" 0",p) && !Appearance::parse(code+std::string(1536,'0'),p));
    CHECK(p.regions.size()==2 && p.iris==4963525);
    // Light paint with no natural eye candidates. Explicit markings are
    // normalized to *occupied* space, independent of the source pivot.
    auto faces=sample(18,[](int x,int y,int z) {
        return (x-8)*(x-8)+3*(y-5)*(y-5)+4*(z-4)*(z-4)<=64;
    });
    for (auto& f : faces)
    {
        f.color=0xffffbb88u; f.material=0;
        for (auto& c : f.cell) c+=37;
    }
    auto measure=[&](const Appearance& look,bool marked,bool expected=true) {
        int count=0, glints=0, cool=0;
        bool ok=AnimalSurface::build(faces,AnimalSurface::Adaptive,[&](Vertex a,Vertex b,Vertex c,Vertex d,int) {
            ++count;
            for (Vertex v : {a,b,c,d})
            {
                glints+=v.color==0xfffffff9u;
                cool+=((v.color>>8)&255)>((v.color>>16)&255)+35;
                CHECK(v.weights[0]+v.weights[1]+v.weights[2]+v.weights[3]==255);
            }
        },{},15360,&look);
        CHECK(ok==expected && ok==(count>0) && (glints>0)==marked && (cool>0)==marked);
        return count;
    };
    const int base=measure(p,true);
    p.detail=0;
    const int bare=measure(p,true);
    p.detail=80;
    p.regions.push_back({Appearance::Feather,{205,205,720},{540,812,1024}});
    // Local vanes replace the inferred wings. Tufts add to them.
    const int feather=measure(p,true);
    CHECK(feather>bare && feather!=base);
    p.regions.back().role=Appearance::Fur;
    CHECK(measure(p,true)>base);
    p.regions[1]=p.regions[0];
    measure(p,false,false);
    p.regions.clear(); p.eyes=Appearance::None;
    CHECK(measure(p,false)<base);
    for (int finish : {Appearance::Coat,Appearance::Scales,Appearance::Paint})
    {
        p.finish=finish;
        int shade=0;
        CHECK(buildCage(faces,Hard,[&](Vertex a,Vertex,Vertex,Vertex,int) {
            shade+=a.color!=faces.front().color;
        },8192,&p)>0);
        CHECK(shade>0);
    }
}

static void checkRaisedEyes()
{
    using ParaEngine::RealWorld::Appearance;
    // Fully exposed markers at the ends of two narrow supports have no
    // horizontal contact normal. Both eyes should face away from the body.
    for (bool rotated : {false,true})
    {
        auto faces=sample(13,[&](int x,int y,int z) {
            if (rotated) std::swap(x,z);
            if (x<0 || x>12 || y<0 || z<0 || z>8) return false;
            if (y<5) return true;
            for (int side : {2,6})
                if ((x==11 && z==side && y<=9) ||
                    (std::abs(x-11)+std::abs(z-side)+std::abs(y-9)<=1)) return true;
            return false;
        });
        for (auto& f : faces) { f.color=0xffffbb88; f.material=0; }
        Appearance p;
        p.kind=Appearance::Creature; p.eyes=Appearance::Marked; p.detail=0;
        p.regions={{Appearance::Eye,{787,744,113},{1024,1024,456}},
                   {Appearance::Eye,{787,744,568},{1024,1024,911}}};
        if (rotated) for (auto& r : p.regions)
        {
            std::swap(r.low[0],r.low[2]);
            std::swap(r.high[0],r.high[2]);
        }
        int seen[2]={};
        float forward[2]={}, height[2]={};
        CHECK(AnimalSurface::build(faces,AnimalSurface::Adaptive,[&](Vertex a,Vertex,Vertex,Vertex,int) {
            if (a.color!=0xfffffff9u) return;
            int side=a.p[rotated ? 0 : 2]>4.5f;
            ++seen[side];
            forward[side]+=a.p[rotated ? 2 : 0];
            height[side]+=a.p.y;
        },{},15360,&p));
        for (int k=0;k<2;++k)
            CHECK(seen[k]>0 && forward[k]>11.8f*seen[k] && height[k]<10.5f*seen[k]);
    }
}

static void checkAnimals()
{
    auto none=[](Vertex,Vertex,Vertex,Vertex,int){ CHECK(false); };
    // Anonymous two-tone drawing. Swap the horizontal axes and change
    // paint, offset and bone IDs without any extra metadata.
    for (bool rotated : {false,true})
    {
        auto faces=sample(14,[&](int x,int y,int z) {
            if (rotated) std::swap(x,z);
            int a=x-5,b=y-3,c=z-3;
            return (a*a+2*b*b+2*c*c<=22) || ((x-9)*(x-9)+(y-6)*(y-6)+c*c<=7);
        });
        for (auto& f : faces)
        {
            int x=f.cell[rotated ? 2 : 0],y=f.cell[1];
            f.bone=x<6 ? 7 : 202;
            f.material=0;
            f.color=x==10 && y==6 ? 0xff111111u : rotated ? 0xff1378bbu : 0xffdc8033u;
            for (int& k : f.cell) k+=17;
        }
        auto run=[&](AnimalSurface::Mode mode,bool expectEyes) {
            int count=0, highlights=0, blends=0, pigments=0;
            std::map<std::pair<Coord,Coord>,std::array<int,2>> edges;
            bool built=AnimalSurface::build(faces,mode,[&](Vertex a,Vertex b,Vertex c,Vertex d,int category) {
                ++count;
                CHECK(!category && count<=MaxQuads);
                Vertex vs[]={a,b,c,d};
                for (int k=0;k<4;++k)
                {
                    auto& v=vs[k];
                    CHECK(std::abs(v.n.dot(v.n)-1)<.001f);
                    CHECK(v.p.x>=16 && v.p.y>=16 && v.p.z>=16);
                    CHECK(v.weights[0]+v.weights[1]==255 && (v.bones[0]==7 || v.bones[0]==202));
                    blends+=v.weights[1]>0;
                    highlights+=v.color==0xfffffff9u;
                    pigments+=v.color==(rotated ? 0xff1378bbu : 0xffdc8033u);
                    auto p=point(v.p),q=point(vs[(k+1)%4].p);
                    CHECK(p!=q);
                    ++edges[std::minmax(p,q)][p<q];
                }
                for (int i=1;i<=2;++i)
                    CHECK((vs[i].p-a.p).cross(vs[i+1].p-a.p).dot(a.n+vs[i].n+vs[i+1].n)>0.f);
            });
            CHECK(built && count && blends && pigments && (highlights>0)==expectEyes);
            for (auto& e : edges) CHECK(e.second[0]==1 && e.second[1]==1);
            return count;
        };
        int automatic=run(AnimalSurface::Detect,true);
        CHECK(run(AnimalSurface::Adaptive,true)==automatic);
        // Switching back to the artist's painted eyes must not reshape
        // the head, body or limbs by discarding the inferred head axis.
        {
            using ParaEngine::RealWorld::Appearance;
            Appearance look;
            look.detail=0;
            auto positions=[&](Appearance::Eyes eyes) {
                look.eyes=eyes;
                std::vector<Coord> result;
                CHECK(AnimalSurface::build(faces,AnimalSurface::Detect,[&](Vertex a,Vertex b,Vertex c,Vertex d,int) {
                    for (auto v : {a,b,c,d}) result.push_back(point(v.p));
                },{},MaxQuads,&look));
                return result;
            };
            auto withEyes=positions(Appearance::Detect);
            auto original=positions(Appearance::None);
            CHECK(withEyes.size()>original.size() && !original.empty());
            CHECK(std::equal(original.begin(),original.end(),withEyes.begin()));
        }
        run(AnimalSurface::Field,false);
        std::reverse(faces.begin(),faces.end());
        CHECK(run(AnimalSurface::Detect,true)==automatic);
        for (auto& f : faces) if (f.color==0xff111111u) f.color=0xffaaaaaau;
        CHECK(!AnimalSurface::build(faces,AnimalSurface::Detect,none));
        run(AnimalSurface::Adaptive,false);
        faces.front().material=1;
        CHECK(!AnimalSurface::build(faces,AnimalSurface::Adaptive,none));
        faces.front().material=0;
        faces.front().cell[1]+=70;
        CHECK(!AnimalSurface::build(faces,AnimalSurface::Field,none));
        faces.pop_back();
        faces.erase(faces.begin());
        CHECK(!AnimalSurface::build(faces,AnimalSurface::Adaptive,none));
    }
    auto box=sample(8,[](int x,int y,int z){return unsigned(x)<8 && unsigned(y)<8 && unsigned(z)<8;});
    for (auto& f : box) {
        f.material=0;
        f.color=f.cell[0]==5 && f.cell[1]==5 ? 0xff000000u : 0xffddddffu;
    }
    CHECK(!AnimalSurface::build(box,AnimalSurface::Detect,none));
}

int main(int argc,char** argv)
{
    checkVoxelBoundary();
    checkAnatomy();
    checkWingSlices();
    checkAnimals();
    checkFalsePositives();
    checkAppearance();
    checkRaisedEyes();
    using ParaEngine::RealWorld::characterLod;
    CHECK(characterLod(0,1,-1,true)==0);
    CHECK(characterLod(8,1,-1,true)==1);
    CHECK(characterLod(20,1,-1,true)==2);
    CHECK(characterLod(40,1,-1,true)==3);
    CHECK(characterLod(60,1,3,false)==0);
    CHECK(characterLod(60,1,0,true)==3);
    CHECK(characterLod(5,1,3,true)==0);
    CHECK(characterLod(25,2,-1,true)==1);
    for (int tier=0;tier<3;++tier)
    {
        float edge=tier==0 ? 8.f : tier==1 ? 20.f : 40.f;
        CHECK(characterLod(edge*1.14f,1,tier,true)==tier);
        CHECK(characterLod(edge*1.16f,1,tier,true)==tier+1);
        CHECK(characterLod(edge*.86f,1,tier+1,true)==tier+1);
        CHECK(characterLod(edge*.84f,1,tier+1,true)==tier);
    }
    // The crowd adjustment never takes detail from the nearest ten.
    ParaEngine::RealWorld::CrowdBudget budget;
    const int costs[] = {12668,4100,414,200,96};
    for (int i=0; i<200; ++i) budget.add(i<10 ? 0 : i<40 ? 1 : i<100 ? 2 : 3,costs);
    CHECK(budget.choose(145200,0)==3 && budget.choose(185000,3)==1);
    CHECK(budget.choose(340000,1)==0 && budget.choose(8000000,0)==0);
    for (int bias=0; bias<4; ++bias) CHECK(ParaEngine::RealWorld::crowdTier(0,bias)==0);
    CHECK(ParaEngine::RealWorld::crowdTier(1,1)==2 && ParaEngine::RealWorld::crowdTier(3,2)==4);
    {
        // Ordinary worlds keep faces in conversation range and step the rest
        // of a close crowd down before anyone is hidden.
        using ParaEngine::RealWorld::ordinaryCrowdTier;
        for (int bias=0; bias<4; ++bias) CHECK(ordinaryCrowdTier(0,bias,2.9f)==0);
        CHECK(ordinaryCrowdTier(0,1,3.5f)==0 && ordinaryCrowdTier(0,2,3.5f)==1);
        CHECK(ordinaryCrowdTier(0,0,7.f)==0 && ordinaryCrowdTier(0,1,7.f)==1 && ordinaryCrowdTier(0,3,7.f)==2);
        CHECK(ordinaryCrowdTier(1,2,12.f)==2 && ordinaryCrowdTier(3,3,60.f)==4);
        ParaEngine::RealWorld::CrowdBudget crowd;
        const int people[] = {5700,2500,414,200,96};
        for (int i=0; i<150; ++i) crowd.addOrdinary(i<45 ? 0 : i<97 ? 1 : 2,i<8 ? 2.f : 6.f,people);
        const int bias=crowd.choose(150000,0);
        CHECK(bias>0 && crowd.totals[bias]<=150000);
    }
    // A 25 Hz simulation on a 100 Hz display. The planted sole must
    // travel continuously between ticks, including the loop boundary.
    {
        ParaEngine::RealWorld::CharacterWalk motion(1.25f);
        motion.advance(1,20000.,0,1080,1111,.01);
        for (int i=1; i<=200; ++i)
        {
            const double target=20000.+((i+3)/4)*.05;
            motion.advance(i+1,target,0,(1080+10*i)%1111,1111,.01);
            CHECK(std::abs(target+motion.offsetX-20000.-i*.0125)<1.e-6);
            CHECK(motion.offsetX<=0 && motion.offsetZ==0);
        }
        motion.advance(202,20002.5,.05,868,1111,.01);
        CHECK(motion.offsetX==0 && std::abs(motion.offsetZ+.0375f)<1.e-6f);
        motion.advance(203,20002.5,.05,0,0,.04);
        CHECK(motion.offsetZ==0); // stopped, no overshoot
        motion.advance(204,20002.5,.05,0,1111,.01);
        motion.advance(205,20032.5,.05,10,1111,.01);
        CHECK(motion.offsetX==0); // teleport
        motion.advance(207,20032.55,.05,20,1111,.01);
        CHECK(motion.offsetX==0); // re-entering view
        motion.advance(208,20032.6,.05,900,1111,.01);
        CHECK(motion.offsetX==0); // manual seek
    }
    ParaEngine::RealWorld::CharacterPoseWindow window;
    CHECK(!window.set(1,4,44,1111) && !window.set(2,210,44,1111));
    CHECK(!window.set(2,4,0,0) && !window.set(3,4,1200,1111));
    for (int tier : {2,3,4})
        for (int clip : {0,4,5})
            for (int length : {632,800,1111,1250,3200})
            {
                CHECK(window.set(tier,clip,0,length));
                const int start=window.first;
                CHECK(window.firstTime==0 && window.weight==0);
                for (int i=0;i<=length;++i)
                {
                    CHECK(window.set(tier,clip,i,length));
                    CHECK(window.first>=0 && window.second<window.KeyCount);
                    CHECK(window.first%4!=window.second%4);
                    CHECK(window.weight>=0 && window.weight<1);
                    int right=window.secondTime ? window.secondTime : length;
                    float time=window.firstTime+window.weight*(right-window.firstTime);
                    CHECK(std::abs(time - i%length)<.51f);
                }
                CHECK(window.first==start && window.weight==0);
            }
    if (argc==2) checkProfiles(argv[1]);
    {
        const std::string profile =
            "1 1 2 0.5 0 0 0 1\n3 12 4 1 1 0 1\n"
            "-1 0 0 0.4 0.4 16711680 255 0\n0 0 0 1.0 0.8 16711680 255 0\n"
            "1 0 0 0.4 0.4 16711680 255 1";
        Loft loft;
        CHECK(loft.build(profile,2) && loft.additive);
        CHECK(loft.vertices.size()==9*12+2 && loft.indices[1].size()==9*12*6);
        CHECK(loft.vertices[4*12].color==0xffff0000u && loft.vertices[4*12+6].color==0xff0000ffu);
        CHECK(loft.vertices[6*12].weights[0]==127 && loft.vertices[6*12].weights[1]==128);
        for (auto i : loft.indices[1]) CHECK(i<loft.vertices.size());
        for (auto& v : loft.vertices) CHECK(std::abs(v.n.dot(v.n)-1.f)<.001f);
        for (size_t i=0; i<loft.indices[1].size(); i+=3)
        {
            auto& a=loft.vertices[loft.indices[1][i]];
            auto& b=loft.vertices[loft.indices[1][i+1]];
            auto& c=loft.vertices[loft.indices[1][i+2]];
            CHECK((b.p-a.p).cross(c.p-a.p).dot(a.n+b.n+c.n)>0.f);
        }
        CHECK(!Loft().build(profile,1));
        CHECK(!Loft().build(profile+" 17",2));
        CHECK(!Loft().build(profile.substr(0,profile.size()-1)+"4",2));
        CHECK(!Loft().build("1 0 0 1 0 0 0 1 64 64 8 1 1 1 1",0));
        CHECK(!Loft().build(std::string(98305,'0'),0));
        // A three-sided section has one closed face on each end. Its
        // winding must point outwards on both ascending and descending limbs.
        for (int sign : {1,-1})
        {
            std::string prism = "1 0 18 1 0 0 0 1 2 3 1 0 2 0 1 0 0 0 1 1 255 255 1 0 "
                + std::to_string(sign) + " 0 1 1 255 255 2";
            Loft shape;
            CHECK(shape.build(prism,18));
            CHECK(shape.vertices.size()==6 && shape.indices[0].size()==8*3);
            for (int end=0; end<2; ++end)
            {
                auto at=[&](int k) { return shape.vertices[shape.indices[0][18+end*3+k]].p; };
                CHECK((at(1)-at(0)).cross(at(2)-at(0)).y*sign*(end ? 1 : -1)>0.f);
            }
            prism.replace(4,2,"17");
            CHECK(!Loft().build(prism,17));
        }
        auto marks=profile;
        marks[0]='2';
        Loft painted;
        CHECK(painted.build(marks+" 1 1 65280 0 1 0 .35 .35 .35 0",2));
        CHECK(painted.indices[1]==loft.indices[1] && painted.vertices.size()==loft.vertices.size());
        for (size_t i=0; i<loft.vertices.size(); ++i)
        {
            const auto& a=loft.vertices[i];
            const auto& b=painted.vertices[i];
            CHECK(a.p.x==b.p.x && a.p.y==b.p.y && a.p.z==b.p.z);
            for (int k=0;k<4;++k) CHECK(a.weights[k]==b.weights[k] && a.bones[k]==b.bones[k]);
        }
        CHECK((painted.vertices[4*12].color&0xff00ffu)==0 && (painted.vertices[4*12].color>>24)==255u);
        CHECK(painted.vertices[4*12+6].color==loft.vertices[4*12+6].color);
        CHECK(!Loft().build(marks+" 1 2 65280 0 1 0 .35 .35 .35 0",2));
        CHECK(!Loft().build(marks+" 1 1 65280 0 1 0 0 .35 .35 0",2));
        CHECK(!Loft().build(marks+" 129",2));
        auto motif=marks;
        motif[0]='3';
        for (int kind : {1,2})
        {
            std::string data=motif+" 1 1 65280 "+std::to_string(kind)+" .97 .78 .4 .23 .17 .1 -1.2 1.2 0";
            Loft a,b;
            CHECK(a.build(data,2) && b.build(data,2));
            CHECK(a.indices[1]==loft.indices[1] && a.vertices.size()==loft.vertices.size());
            int changed=0;
            for (size_t j=0; j<a.vertices.size(); ++j)
            {
                const auto& v=a.vertices[j];
                const auto& o=loft.vertices[j];
                CHECK(v.color==b.vertices[j].color && (v.color>>24)==(o.color>>24));
                CHECK((v.p-o.p).dot(v.p-o.p)==0 && (v.n-o.n).dot(v.n-o.n)==0);
                for (int k=0;k<4;++k) CHECK(v.weights[k]==o.weights[k] && v.bones[k]==o.bones[k]);
                changed+=v.color!=o.color;
            }
            CHECK(changed>0 && changed<(int)a.vertices.size());
        }
        CHECK(!Loft().build(motif+" 33",2));
        CHECK(!Loft().build(motif+" 1 1 65280 0 .97 .6 .4 .23 .17 .1 -1 1 0",2));
        CHECK(!Loft().build(motif+" 1 1 65280 1 .97 .6 .4 .23 .17 .1 1 -1 0",2));
        CHECK(!Loft().build(motif+" 1 1 65280 2 1e8 .6 .4 .23 .17 .1 -1 1 0",2));
        auto coat=profile;
        coat.replace(coat.find("12 4 1 1 0"),10,"12 4 0 1 1");
        Loft first,second;
        CHECK(first.build(coat,2) && second.build(coat,2));
        CHECK(first.indices[0].size()>9*12*6 && first.indices[0].size()<=9*12*6+2700);
        CHECK((first.vertices[0].color>>24)==254);
        for (int finish : {5,6,7})
        {
            std::string p=coat;
            p.replace(p.find("12 4 0 1 1"),10,"12 4 0 1 "+std::to_string(finish));
            Loft skin;
            if (finish>6) { CHECK(!skin.build(p,2)); continue; }
            CHECK(skin.build(p,2) && skin.coated && !skin.scales);
            CHECK(skin.spines==(finish==6));
            CHECK(skin.indices[0].size()<=65532);
            if (finish==5) CHECK((skin.vertices[0].p-first.vertices[0].p).dot(first.vertices[0].n)>0);
            if (finish==6) CHECK(skin.indices[0].size()>first.indices[0].size());
            for (auto id : skin.indices[0]) CHECK(id<skin.vertices.size());
        }
        auto branch=profile;
        branch.replace(branch.find("12 4 1 1 0"),10,"12 4 0 0 3");
        Loft leaves;
        CHECK(leaves.build(branch,2));
        CHECK(leaves.indices[0].size()==2*12*4*12 && leaves.vertices.size()==2*12*4*4);
        for (auto id : leaves.indices[0])
        {
            CHECK(id<leaves.vertices.size());
            const auto& v=leaves.vertices[id];
            CHECK(std::abs(v.n.dot(v.n)-1.f)<.001f && v.weights[0]==255);
        }
        CHECK(first.indices[0]==second.indices[0]);
        for (auto id : first.indices[0])
        {
            CHECK(id<first.vertices.size() && id<second.vertices.size());
            auto a=first.vertices[id], b=second.vertices[id];
            CHECK(a.color==b.color && (a.p-b.p).dot(a.p-b.p)==0.f);
            CHECK(std::abs(a.n.dot(a.n)-1.f)<.001f);
            CHECK(a.weights[0]+a.weights[1]==255);
        }
    }
    for (mask=1; mask<256; ++mask)
    {
        auto faces = sample(2,[](int x, int y, int z) {
            return unsigned(x|y|z)<2 && (mask & (1<<(x+2*y+4*z)));
        });
        inspect(faces,Organic);
        for (auto& f : faces) f.bone = 0;
        inspect(faces,Hard);
        if (mask==1)
        {
            auto single = faces;
            for (auto f : single)
            {
                ++f.cell[0]; ++f.cell[1];
                faces.push_back(f);
            }
            // Edge-only contact must not weld two disconnected limbs.
            int distinct = 0;
            Cage(faces).build(Organic,[&](Vertex a,Vertex b,Vertex c,Vertex d,int) {
                for (auto& v : {a,b,c,d})
                {
                    CHECK(v.p.x<1.f || v.p.x>1.f);
                    distinct |= v.p.x<1.f ? 1 : 2;
                }
            });
            CHECK(distinct==3);
        }
    }
    {
        VertexIndex index;
        Vertex v{};
        v.weights[0]=255;
        auto a=index.insert(v);
        CHECK(a.second && a.first==0 && !index.insert(v).second);
        v.color=0xff000001;
        CHECK(index.insert(v).first==1);
        v.bones[0]=1;
        CHECK(index.insert(v).first==2);
        v.n.z=1;
        CHECK(index.insert(v).first==3);
        index.clear();
        CHECK(index.insert(v).first==0);
    }
    // A painted wheel has a circular barrel and a flat cap in every
    // orientation, without additional quads or gaps at the bevel.
    for (int axis=0; axis<3; ++axis) for (int d=5; d<=17; ++d)
    {
        int u=(axis+1)%3, v=(axis+2)%3;
        float r=.5f*d;
        auto wheel=sample(d,[&](int x,int y,int z) {
            int p[3]={x,y,z};
            float a=p[u]+.5f-r, b=p[v]+.5f-r;
            return p[axis]>=0 && p[axis]<3 && a*a+b*b<r*r;
        });
        for (auto& f : wheel)
        {
            f.bone=3; f.material=0;
            float a=f.cell[u]+.5f-r, b=f.cell[v]+.5f-r;
            f.color=a*a+b*b<=r*r*.36f ? 0xffffffffu : 0xff1300ffu;
        }
        int barrel=0,hub=0;
        mask=1;
        int n=inspect(wheel,Hard);
        CHECK(Cage(wheel).build(Hard,[&](Vertex a,Vertex b,Vertex c,Vertex d,int) {
            for (auto w : {a,b,c,d})
            {
                if (w.color==0xffffffffu && std::abs(w.p[u]-std::round(w.p[u]))>.001f) ++hub;
                if (std::abs(w.n[axis])>.001f) continue;
                ++barrel;
                Point radial=w.p;
                radial[u]-=r; radial[v]-=r; radial[axis]=0;
                CHECK(std::abs(radial.dot(radial)-r*r)<.001f);
                CHECK(radial.dot(w.n)>r-.001f);
            }
        })==n);
        CHECK(barrel>0);
        CHECK(d<7 || hub>0);
        mask=256;
    }
    // Single-cell markings are rounded in the tangent plane. The contour
    // remains watertight and shares positions with the neighbouring paint.
    {
        std::vector<Face> sheet;
        for (int x=0;x<15;++x) for (int z=0;z<15;++z)
            sheet.push_back({{x,3,z},x==7 && z==7 ? 0xff010101u : 0xfffefefeu,3,0,0});
        std::map<Coord,int> colors;
        VertexIndex index;
        int unique=0;
        CHECK(Cage(sheet).build(Organic,[&](Vertex a,Vertex b,Vertex c,Vertex d,int) {
            for (auto& v : {a,b,c,d})
            {
                unique+=index.insert(v).second;
                CHECK(std::abs(v.p.y-4.f)<.001f);
                if (v.color==0xff010101u)
                {
                    float r=(v.p.x-7.5f)*(v.p.x-7.5f)+(v.p.z-7.5f)*(v.p.z-7.5f);
                    CHECK(r<.0001f || std::abs(r-.25f)<.0001f);
                    colors[point(v.p)]|=1;
                }
                else colors[point(v.p)]|=2;
            }
        })==15*15*4);
        int shared=0,inside=0;
        for (const auto& item : colors)
        {
            shared+=item.second==3;
            inside+=item.second==1;
        }
        CHECK(shared==8 && inside==1);
        CHECK(unique==31*31+8); // two copies only along the paint edge
        // A stripe and a four-way crossing must keep their exact grid.
        std::vector<Coord> blank;
        for (auto& f : sheet) f.color=0xfffefefeu;
        CHECK(Cage(sheet).build(Organic,[&](Vertex a,Vertex,Vertex,Vertex,int) {
            blank.push_back(point(a.p));
        })==15*15*4);
        for (bool crossing : {false,true})
        {
            for (auto& f : sheet)
                f.color = (f.cell[0]<7) != (crossing && f.cell[2]<7) ? 0xff010101u : 0xfffefefeu;
            size_t corner=0;
            CHECK(Cage(sheet).build(Organic,[&](Vertex a,Vertex,Vertex,Vertex,int) {
                CHECK(point(a.p)==blank[corner++]);
            })==15*15*4);
        }
    }
    {
        // Follow a marking across non-coplanar faces. Three incident faces
        // share each corner, and the constrained one-cell span survives.
        std::vector<Face> block;
        for (int k=0;k<6;++k)
            block.push_back({{1,1,1},k==3 ? 0xff101010u : 0xffecececu,(uint8_t)k,0,0});
        std::map<Coord,int> colors;
        CHECK(Cage(block).build(Organic,[&](Vertex a,Vertex,Vertex,Vertex,int) {
            colors[point(a.p)]|=(a.color&255)<20 ? 1 : 2;
            if ((a.color&255)<20)
            {
                CHECK(std::abs(a.p.x-1.5f)<.365f && std::abs(a.p.z-1.5f)<.365f);
                CHECK(a.p.y>1.84f);
            }
        })==24);
        int shared=0;
        for (const auto& pos : colors) shared+=pos.second==3;
        CHECK(colors.size()==8 && shared==4);
    }
    // Two thin limbs ending below a larger body and a diagonal ear tip.
    // Keep single posts, material boundaries and unrelated paint separate.
    for (int mode=0;mode<4;++mode)
    {
        auto body=sample(10,[&](int x,int y,int z) {
            return (x>=2 && x<=7 && y>=5 && y<=7 && z>=3 && z<=5) ||
                (y>=0 && y<=3 && (x==2 || (mode!=1 && x==7)) && z==2) ||
                (x==8 && y==8 && z==4);
        });
        for (auto& f : body)
        {
            f.color=mode==2 && f.cell[1]<4 ? 0xff000000u : 0xffdec890u;
            f.material=mode==3 ? 50 : 0;
        }
        auto count=body.size();
        stitchLimbs(body);
        if (mode) { CHECK(count==body.size()); continue; }
        int bridges=0;
        for (auto& f : body)
            if (f.cell[1]==4) ++bridges;
        CHECK(bridges==16); // two elbows of two cells with four exposed sides each
        CHECK(body.size()>count);
        CHECK(inspect(body,Organic)==int(body.size())*4);
        count=body.size();
        stitchLimbs(body);
        CHECK(body.size()==count);
    }
    // Two closed rings of cuts suffice for a one-cell eye on a large
    // drawing. A budget too small for a single ring must leave it intact.
    {
        std::vector<Face> sheet;
        for (int x=0;x<51;++x) for (int z=0;z<51;++z)
            sheet.push_back({{x,3,z},x==25 && z==25 ? 0xff010101u : 0xfffefefeu,3,0,0});
        for (int budget : {2601,2608,2616,MaxQuads})
        {
            int count=0, shared=0;
            std::map<Coord,int> paint;
            int n=Cage(sheet).build(Organic,[&](Vertex a,Vertex b,Vertex c,Vertex d,int) {
                ++count;
                CHECK((c.p-a.p).cross(d.p-b.p).y>0.f);
                for (auto& v : {a,b,c,d})
                {
                    if (v.color==0xff010101u)
                    {
                        float r=(v.p.x-25.5f)*(v.p.x-25.5f)+(v.p.z-25.5f)*(v.p.z-25.5f);
                        CHECK(r<.0001f || std::abs(r-(budget<2616 ? .5f : .25f))<.0001f);
                        paint[point(v.p)]|=1;
                    }
                    else paint[point(v.p)]|=2;
                }
            },budget);
            for (const auto& v : paint) shared+=v.second==3;
            CHECK(n==count && n==(budget<2616 ? 2601 : 2616));
            CHECK(shared==(budget<2616 ? 4 : 8));
        }
    }
    // Cuts remain watertight across the joints of a closed rig.
    {
        auto box=sample(22,[](int x,int y,int z) {
            return x>=0 && y>=0 && z>=0 && x<22 && y<22 && z<22;
        });
        for (auto& f : box)
        {
            f.color=f.side==3 && f.cell[0]==10 && f.cell[2]==11 ? 0xff1100ffu : 0xffffffffu;
            f.material=0;
        }
        CHECK(inspect(box,Organic)==22*22*6+15);
    }
    auto sphere = sample(28,[](int x, int y, int z) {
        x-=14; y-=14; z-=14;
        return x*x+y*y+z*z <= 13*13;
    });
    CHECK(inspect(sphere,Organic)==(int)sphere.size());
    // Two independently capped limbs touching along a face share one skin.
    std::vector<Face> parts;
    for (int y=0; y<2; ++y) for (int k=0; k<6; ++k)
        parts.push_back({{0,y,0},0xffdec890u,(uint8_t)k,(uint8_t)(1+y),0});
    CHECK(joinParts(parts) && parts.size()==10);
    int shared = 0;
    Cage(parts).build(Organic,[&](Vertex a,Vertex b,Vertex c,Vertex d,int) {
        for (auto& v : {a,b,c,d})
        {
            if (v.weights[1]) ++shared;
            if (v.p.y>.6f && v.p.y<1.4f)
                CHECK(std::abs(v.p.x-.5f)>.34f || std::abs(v.p.z-.5f)>.34f);
        }
    });
    CHECK(shared>0);
    parts.push_back(parts.front());
    CHECK(!joinParts(parts));
    auto none = [](Vertex,Vertex,Vertex,Vertex,int) { CHECK(false); };
    CHECK(!Cage(sphere).build(Organic,none,1));
    CHECK(!Cage(sphere).build(Hard,none,(int)sphere.size()));
    CHECK(!Cage(sphere).build(Disabled,none));
    sphere[0].cell[0]=-1;
    CHECK(!Cage(sphere).build(Auto,none));
    sphere.resize(MaxFaces+1);
    CHECK(!Cage(sphere).build(Auto,none));
    std::puts("RealWorld surfaces: 255 occupancies, topology, normals, weights, paint and budgets passed.");
}
