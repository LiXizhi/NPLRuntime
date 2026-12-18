#include "BMaxModel/VoxelSurfaceCage.h"
#include "BMaxModel/RealWorldLoft.h"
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

int main(int argc,char** argv)
{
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
