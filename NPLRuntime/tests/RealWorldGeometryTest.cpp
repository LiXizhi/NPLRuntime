#include "BlockEngine/StyleGeometry.h"
#include "BlockEngine/RealWorldCity.h"
#include "Framework/Interface/Render/IBlockSkyRayTracer.h"
#include <cstdio>
#include <cstdlib>
#include <sstream>
using namespace ParaEngine::RealWorld;

#define CHECK(expr) do { if (!(expr)) { std::fprintf(stderr,"line %d: %s\n",__LINE__,#expr); return 1; } } while (0)

static Quad top(int)
{
    return {{{0,1,0},{0,1,1},{1,1,1},{1,1,0}},{{0,1,0},{0,1,0},{0,1,0},{0,1,0}},Original,0};
}

static Quad front(int)
{
    return {{{0,0,0},{0,1,0},{1,1,0},{1,0,0}},{{0,0,-1},{0,0,-1},{0,0,-1},{0,0,-1}},Original,0};
}

int main()
{
    CHECK(cityMaterial(104,"temp/SimCity/materials/asphalt/base.png")==104);
    CHECK(cityMaterial(107,"D:\\game\\temp\\SimCity\\materials\\track_ns\\base.png")==107);
    CHECK(cityMaterial(122,"/root/temp/SimCity/materials/window/base.png")==122);
    CHECK(cityMaterial(123,"temp/SimCity/materials/roller_blind/base.png")==123);
    CHECK(cityMaterial(124,"temp/SimCity/materials/stock_shelf/base.png")==124);
    CHECK(cityMaterial(127,"temp/SimCity/materials/pharmacy_sign/base.png")==127);
    CHECK(!cityMaterial(127,"temp/SimCity/materials/shop_sign/base.png"));
    CHECK(!cityMaterial(128,"temp/SimCity/materials/pharmacy_sign/base.png"));
    CHECK(!cityMaterial(104,"mod/temp/SimCity/materials/concrete/base.png"));
    CHECK(!cityMaterial(104,"mod/temp/SimCity/materials/asphalt/user.png"));
    CHECK(!cityMaterial(104,"mytemp/SimCity/materials/asphalt/base.png"));
    CHECK(!cityMaterial(104,"texture/blocks/stone.png"));
    CHECK(!cityMaterial(106,"temp/SimCity/materials/porcelain/base.png"));
    CHECK(!cityMaterial(123,""));
    // Both ray backends fetch the original pigment and dominant face
    // by triangle index / 2, including adjacent and repeated materials.
    {
        using ParaEngine::BlockRayQuad;
        std::vector<BlockRayQuad> quads(12);
        for (unsigned i=0; i<quads.size(); ++i)
        {
            quads[i].surface=((i%6)<<24) | (i%2 ? 0x0099cc : 0xcc9900);
            for (unsigned k=0; k<12; ++k) quads[i].xyz[k]=float(i*16+k);
        }
        float positions[12*18+1]={};
        uint32_t surfaces[13]={};
        BlockRayQuad::WriteTriangles(quads,positions,surfaces);
        constexpr unsigned order[]={0,1,3,1,2,3};
        for (unsigned i=0; i<12*6; ++i)
        {
            CHECK(surfaces[(i/3)/2]==quads[i/6].surface);
            for (unsigned j=0; j<3; ++j)
                CHECK(positions[i*3+j]==quads[i/6].xyz[3*order[i%6]+j]);
        }
        CHECK(positions[12*18]==0 && surfaces[12]==0);
        auto changed=quads;
        CHECK(changed==quads);
        changed[0].surface^=1;
        CHECK(changed!=quads);
        changed[0]=quads[0];
        changed.back().xyz[11]+=1;
        CHECK(changed!=quads);
    }
    // Match the single-precision vertex shader decoder, including the
    // highest active tag, rotated tiles, coverage extrema and exact seams.
    for (int tag : {1,9,31,32,65,137,201,255})
    for (unsigned mix=0; mix<16384; ++mix)
    {
        float u=(mix%4097)/4096.f,v=1-u;
        auto uv=packUV(tag,mix,u,v);
        CHECK(uv.x<=-65536.f && int(-uv.x/65536)==tag);
        auto frac=[](float f){return f-std::floor(f);};
        CHECK((unsigned)(std::floor(frac(-uv.x/65536)*8)+8*std::floor(uv.y/8192))==mix);
        CHECK(frac(-uv.x/8192)*2-.5f==u && frac(uv.y/8192)*2-.5f==v);
    }
    struct Vertex { float texcoord[2]; };
    const Vertex tile[]={{{.75f,.75f}},{{1,.75f}},{{1,.5f}},{{.75f,.5f}}};
    for(int i=0;i<4;++i)
    {
        auto st=groundUV(0,i),uv=faceUV(tile,st.x,st.y);
        CHECK(uv.x==tile[i].texcoord[0] && uv.y==tile[i].texcoord[1]);
        auto mid=groundUV(i+1, (i==0?2:i==1?3:i==2?1:0));
        CHECK(mid.x==.5f && mid.y==.5f);
        auto result=faceUV(tile,mid.x,mid.y);
        CHECK(result.x==.875f && result.y==.625f);
    }
    CHECK(tint(Grass,Enabled,0x457c29a1)==0x7c29a1);
    CHECK(tint(Brick,Enabled|High|Learned,0xff123456)==0x123456);
    {
        // A low log uncovers a rotated, position-tiled ground face.
        // Do not borrow its vertical bark UVs or its vertex tint.
        struct V { float normal[3],position[3],texcoord[2]; uint32_t color2; };
        V src[8] = {};
        for(int i=0;i<4;++i)
        {
            auto p=top(0).p[(i+1)%4];
            src[4+i]={{0,1,0},{p.x,p.y,p.z},{p.z,1-p.x},uint32_t(10+i)};
        }
        RootTile ground;
        CHECK(ground.read(src,2,4,2,1));
        for(int i=0;i<4;++i)
        {
            auto p=top(0).p[i];
            CHECK(ground.uv[i].x==(2+p.z)*.25f && ground.uv[i].y==(2-p.x)*.25f);
            CHECK(ground.color[i]==10u+(i+3)%4);
        }
        src[5].position[1]=.5f;
        CHECK(!ground.read(src,2,1,0,0));
        src[5]=src[6];
        CHECK(!ground.read(src,2,1,0,0));
        CHECK(!ground.read(src,2,0,0,0));
    }
    for(int id : {62,55,56,51,5,-1})
    {
        Cell tree{19200,16,19199,Enabled|High|Near};
        tree.at(0,0,0)=tree.at(0,1,0)=98;
        tree.at(0,-1,0)=id;
        Builder roots;
        roots.build(tree,1,front);
        int caps=0;
        for(auto& q:roots.faces) if(terrain(q.kind))
        {
            CHECK(q.kind==classify(id));
            for(int i=0;i<4;++i)
            {
                auto p=top(0).p[i];
                CHECK(q.p[i].x==p.x && q.p[i].y==0 && q.p[i].z==p.z);
            }
            ++caps;
        }
        CHECK(caps==(id<0?0:1));
    }
    // Evaluate the same vertex in adjacent sections for all eight-cell
    // neighbourhoods. Include negative Y, large coordinates and both models.
    for (int mode : {1,5,7,13}) for (int mask=1; mask<255; ++mask)
    {
        Cell l{19199,-17,19203,mode}, r{19200,-17,19203,mode};
        for (int i=0; i<8; ++i)
        {
            int x=i&1,y=(i>>1)&1,z=i>>2;
            l.at(x,y,z)=r.at(x-1,y,z)=mask&(1<<i) ? 62:0;
        }
        Corner a=corner(l,{1,1,1},{0,1,0}),b=corner(r,{0,1,1},{0,1,0});
        CHECK(std::abs(a.p.x-b.p.x-1)<1.e-6f && a.p.y==b.p.y && a.p.z==b.p.z && a.mix==b.mix);
        CHECK(std::abs(a.p.y-1)<=.24001f);
        CHECK(std::abs(dot(a.n,a.n)-1)<1.e-5f);
        for(int i=0;i<8;++i)
        {
            int x=i&1,y=(i>>1)&1,z=i>>2;
            if(!(mask&(1<<i))) l.at(x,y,z)=r.at(x-1,y,z)=76;
        }
        a=corner(l,{1,1,1},{0,1,0});
        b=corner(r,{0,1,1},{0,1,0});
        CHECK(std::abs(a.p.x-b.p.x-1)<1.e-6f && a.p.y==b.p.y && a.p.z==b.p.z && a.mix==b.mix);
        CHECK(std::abs(a.p.y-1)<=.24001f);
        l.at(1,0,0)=232;
        CHECK(corner(l,{1,1,1},{0,1,0}).p.y==1);
    }
    // Every four-quadrant shoreline has a single position regardless
    // of owner, section LOD, water type, or exposed face orientation.
    for(int mask=1;mask<15;++mask) for(int water:{75,76})
    {
        Cell l{19199,9,19200,Enabled|High|Near},r{19200,9,19200,Enabled};
        int dx=0,dz=0,land=0;
        for(int i=0;i<4;++i)
        {
            int x=i&1,z=i>>1;
            bool solid=(mask&(1<<i))!=0;
            if(solid) { dx+=1-2*x; dz+=1-2*z; ++land; }
            l.at(x,0,z)=r.at(x-1,0,z)=solid?51:water;
        }
        auto a=corner(l,{1,1,1},{0,1,0}),b=corner(r,{0,1,1},{1,0,0});
        CHECK(std::abs(a.p.x-b.p.x-1)<1.e-6f && a.p.y==b.p.y && a.p.z==b.p.z && a.mix==b.mix);
        float x=a.p.x-1,z=a.p.z-1;
        float reach=(std::max)(std::abs(x),std::abs(z));
        CHECK(x*dx>=0 && z*dz>=0 && reach<.43f);
        if(land==1) CHECK(reach>0 && reach<.12f);
        if(land==3) CHECK(reach>.36f);
        if(dx==0 && dz==0) CHECK(reach==0);
        l.at(1,0,0)=-1;
        auto pinned=corner(l,{1,1,1},{0,1,0}).p;
        CHECK(pinned.x==1 && pinned.y==1 && pinned.z==1);
    }
    Cell cell{19200,10,19200,Enabled|High|Near|Learned};
    Builder b;
    auto build=[&](int id) {
        cell.at(0,0,0)=id;
        b.build(cell,1,top);
        return b.faces.size();
    };
    CHECK(!build(232) && !build(233) && !build(76) && !build(4095));
    CHECK(build(62)>=21 && b.faces.size()<=61 && b.faces.front().kind==Grass);
    const auto grass=b.faces;
    for (size_t i=1;i<grass.size();i+=2)
    {
        const auto &a=grass.at(i),&d=grass.at(i+1);
        CHECK(herb(a.kind) && d.kind==a.kind && a.variation==d.variation && !a.reverse && d.reverse);
        for(int j=0;j<4;++j)
        {
            auto delta=d.p[3-j]-a.p[j];
            CHECK(dot(delta,delta)==0);
        }
    }
    cell.at(1,1,0)=232;
    CHECK(build(62)==1);
    cell.at(1,1,0)=0;
    cell.at(0,1,0)=232;
    CHECK(build(62)==1);
    cell.at(0,1,0)=0;
    CHECK(build(62)==grass.size());
    CHECK(b.faces.back().p[1].x==grass.back().p[1].x);
    CHECK(!build(167));
    cell.at(1,1,0)=cell.at(0,0,1)=167;
    const auto eaves=build(167);
    CHECK(eaves>50 && eaves<90);
    CHECK(b.faces[0].variation==1 && b.faces[0].mix[0]==127 && b.faces[0].mix[2]==127*128);
    CHECK(b.faces[1].mix[0]==b.faces[2].mix[3] && b.faces[1].mix[1]==b.faces[3].mix[0]);
    CHECK(b.faces[0].n[0].y>.6f);
    cell.at(0,-1,0)=70;
    CHECK(build(167)==eaves+8);
    CHECK(std::count_if(b.faces.begin(),b.faces.end(),[](const Quad& q){return q.kind==Brick;})==2);
    CHECK(std::count_if(b.faces.begin(),b.faces.end(),[](const Quad& q){return q.kind==Beam;})==6);
    cell.at(0,-1,-1)=95;
    CHECK(build(167)==eaves+5);
    cell.at(0,-1,1)=108;
    CHECK(build(167)==eaves+2);
    cell.at(0,-1,-1)=cell.at(0,-1,1)=0;
    cell.at(0,-1,0)=232;
    CHECK(build(167)==eaves);
    cell.at(1,1,0)=cell.at(0,0,1)=0;
    cell.at(0,-1,0)=0;
    CHECK(build(87)>48);
    for(const auto& q:b.faces) for(const auto& p:q.p)
        CHECK(p.x>=0 && p.x<=1 && p.y>=0 && p.y<=1 && p.z>=0 && p.z<=1);
    cell.at(0,1,0)=81;
    CHECK(build(87)>48);
    cell.at(0,1,0)=87;
    CHECK(build(87)==0);
    cell.at(0,1,0)=0;
    cell.at(0,-1,0)=98;
    CHECK(build(87)>48);
    CHECK(std::count_if(b.faces.begin(),b.faces.end(),[](const Quad& q){return q.kind==Lantern;})==8);
    for(const auto& q:b.faces) for(const auto& p:q.p)
        CHECK(p.x>=0 && p.x<=1 && p.y>=0 && p.y<=1 && p.z>=0 && p.z<=1);
    CHECK(b.faces.front().p[0].y==0);
    CHECK(build(98)>10);
    cell.at(1,0,0)=81;
    CHECK(build(98)==1);
    CHECK(build(86)==16);
    for(size_t i=0;i<b.faces.size();i+=2)
        for(int j=0;j<4;++j)
        {
            CHECK(dot(b.faces[i].n[j],b.faces[i+1].n[3-j])>.9999f);
            CHECK(b.faces[i].mix[j]==b.faces[i+1].mix[3-j]);
            CHECK(b.faces[i].variation==b.faces[i+1].variation);
        }
    // The two halves meet at matching UV, position and wind anchor.
    for(size_t i=0;i<12;i+=4)
    {
        auto& lower=b.faces[i];
        auto& upper=b.faces[i+2];
        CHECK(lower.mix[1]==64 && lower.mix[1]==upper.mix[0]);
        CHECK(lower.mix[2]==upper.mix[3] && lower.variation==upper.variation);
        Point d=upper.p[0]-lower.p[1];
        CHECK(dot(d,d)==0);
    }
    auto crown=inferCanopy(cell);
    CHECK(crown.cover>=.22f && crown.cover<=1.f);
    cell.at(1,0,0)=86;
    auto next=inferCanopy(cell);
    CHECK(next.offset.x>crown.offset.x);
    CanopyCache<Canopy> first,second;
    first.insert(123,crown);
    std::stringstream archive;
    first.save(archive);
    Canopy recovered;
    CHECK(second.restore(archive) && second.read(123,recovered));
    CHECK(recovered.cover==crown.cover && recovered.offset.x==crown.offset.x);
    auto bytes=archive.str();
    bytes[37]^=1;
    std::istringstream corrupt(bytes),partial(bytes.substr(0,400));
    CHECK(!second.restore(corrupt) && !second.restore(partial));
    CHECK(!second.read(124,recovered));
    cell.at(1,0,0)=81;
    CHECK(inferCanopy(cell).offset.x==crown.offset.x);
    for(int id : {62,55,56,5,68,70,81,98,91,95,87})
    {
        build(id);
        for(auto& face:b.faces) for(int i=0;i<4;++i)
        {
            CHECK(face.source==0 && face.kind>Original && face.kind<KindCount);
            CHECK(std::abs(dot(face.n[i],face.n[i])-1)<1.e-5f);
            CHECK(std::isfinite(dot(face.p[i],face.p[i])));
            CHECK(dominant(face.n[i])>=0 && dominant(face.n[i])<6);
        }
    }
    cell=Cell{120,10,128,Enabled|High|Near|Learned};
    CHECK(build(51)==4);
    CHECK(std::all_of(b.faces.begin(),b.faces.end(),[](const Quad& f){return f.kind==Sand;}));
    CHECK(b.faces[0].p[2].x==b.faces[3].p[0].x && b.faces[0].p[2].y==b.faces[3].p[0].y);
    auto a=corner(cell,{0,1,0},{0,1,0}),d=corner(cell,{1,1,0},{0,1,0});
    Point m=Builder::midEdge(a,d), reverse=Builder::midEdge(d,a);
    CHECK(dot(m,m)>0 && dot(m-reverse,m-reverse)<1.e-10f);
    cell.at(0,0,-1)=76;
    CHECK(cell.waterLine()==11);
    cell.at(0,1,-1)=76;
    CHECK(cell.waterLine()==0);
    cell.at(0,1,-1)=0;
    cell.at(0,0,-1)=0;
    cell.at(1,-1,0)=75;
    CHECK(cell.waterLine()==10);
    cell.at(1,-1,0)=0;
    CHECK(cell.waterLine()==0);
    cell.at(0,0,-1)=76;
    auto wet=corner(cell,{0,1,0},{0,1,0});
    m=Builder::midEdge(wet,d);
    CHECK(dot(m,m)==0);
    CHECK(build(51)>=37 && std::count_if(b.faces.begin(),b.faces.end(),[](const Quad& q){return q.kind==Gravel;})>=36);
    CHECK(b.faces.front().variation==cell.waterLine());
    // The two parts of a fern must meet in space and in their animated
    // UVs on both sides. No fronds on the path or beside the door.
    {
        Cell meadow{15,10,200,Enabled|High|Near};
        meadow.at(0,0,0)=62;
        meadow.at(-1,1,0)=98;
        b.build(meadow,1,top);
        int fronds=0;
        for(size_t i=0;i<b.faces.size();++i)
        {
            if(b.faces[i].kind!=Frond) continue;
            ++fronds;
            if(b.faces[i].reverse || b.faces[i].mix[0]!=127) continue;
            CHECK(i+3<b.faces.size());
            const Quad& root=b.faces[i]; const Quad& tip=b.faces[i+2];
            CHECK(root.variation==tip.variation && tip.kind==Frond);
            for(int j=1;j<=2;++j)
            {
                Point gap=root.p[j]-tip.p[j==1?0:3];
                CHECK(dot(gap,gap)==0 && root.mix[j]==tip.mix[j==1?0:3]);
                CHECK(root.mix[j]==b.faces[i+1].mix[3-j]);
            }
        }
        CHECK(fronds==32);
        meadow.at(1,1,0)=232;
        b.build(meadow,1,top);
        for(auto& q:b.faces) CHECK(!herb(q.kind));
    }
    // An exposed waterline must overlap the bank. At a submerged
    // terrace, round the crest inward and the foot toward the water.
    {
        Cell bed{127,9,128,Enabled|High|Near|Learned};
        for(int z=-1;z<=0;++z)
        {
            bed.at(0,-1,z)=bed.at(1,-1,z)=51;
            bed.at(0,0,z)=51;
            bed.at(1,0,z)=76;
        }
        Point up{0,1,0};
        CHECK(corner(bed,{1,1,0},up).p.x>1);
        for(int z=-1;z<=0;++z) bed.at(0,1,z)=bed.at(1,1,z)=76;
        auto crest=corner(bed,{1,1,0},up);
        auto foot=corner(bed,{1,0,0},up);
        CHECK(crest.p.x<1 && foot.p.x>1 && crest.p.y>foot.p.y);
        b.build(bed,1,top);
        for(auto& q:b.faces) CHECK(q.kind==Sand);
    }
    cell.at(0,0,-1)=0;
    cell.at(0,-1,0)=62;
    cell.at(0,1,0)=98;
    CHECK(build(98)>=37 && b.faces[36].kind==Grass);
    CHECK(b.faces.front().variation==255);
    CHECK(b.faces[0].mix[0]==127 && b.faces[35].mix[2]==127*128);
    for(int x=19179;x<19235;++x)
    {
        Cell foot{x,15,128,Enabled|High|Near},trunk{x,16,128,Enabled};
        foot.at(0,-1,0)=62;
        foot.at(0,0,0)=foot.at(0,1,0)=trunk.at(0,-1,0)=trunk.at(0,0,0)=98;
        Builder a,d;
        a.build(foot,1,top); d.build(trunk,1,top);
        CHECK(a.faces.size()==37 && d.faces.size()>=9);
        for(int j=0;j<36;++j)
        {
            const auto& q=a.faces[j];
            CHECK(q.kind==Bark && q.mix[0]<q.mix[1] && q.variation==255);
            if(j%18) CHECK(q.mix[0]==a.faces[j-1].mix[1] && q.mix[3]==a.faces[j-1].mix[2]);
            for(int k=0;k<4;++k)
            {
                auto p=q.p[k];
                CHECK(p.x>0 && p.z>0 && p.x<1 && p.z<1 && p.y>=0 && p.y<=1);
                CHECK(std::abs(dot(q.n[k],q.n[k])-1)<.0001f);
                CHECK(dot(q.n[k],Point{p.x-.5f,0,p.z-.5f})>0);
            }
            if(j<18)
            {
                CHECK(q.mix[3]==a.faces[j+18].mix[0] && q.mix[2]==a.faces[j+18].mix[1]);
                CHECK(q.p[0].y==0 && q.p[1].y==0);
            }
            else
            {
                int i=(j-18)/2;
                auto gap=q.p[3]-d.faces[i].p[0];
                CHECK(gap.x==0 && gap.z==0 && gap.y==1);
                CHECK(q.mix[3]+127==d.faces[i].mix[0]);
                CHECK(q.mix[2]+127==d.faces[i].mix[j%2]);
            }
        }
    }
    cell.at(0,-1,0)=0;
    CHECK(build(98)>=9);
    {
        Cell pier{19200,9,19200,Enabled|High|Near};
        pier.at(0,-1,0)=pier.at(0,0,0)=pier.at(0,1,0)=98;
        pier.at(-1,0,0)=76;
        Builder piling;
        piling.build(pier,1,top);
        CHECK(piling.faces.size()==1 && piling.faces.front().variation==10);
        pier.at(-1,0,0)=0;
        piling.build(pier,1,top);
        CHECK(piling.faces.front().variation==0);
    }
    // The block renderer removed both hidden faces. Every corner of a
    // square support must be closed from the round side of the joint.
    for(int mode : {int(Enabled),Enabled|Near|High}) for(int y : {-1,1})
    {
        Cell post{19198,16,19200,mode};
        post.at(0,0,0)=post.at(0,y,0)=98;
        post.at(1,y,0)=81;
        Builder joint;
        joint.build(post,1,front);
        CHECK(post.squareLog(y) && !post.squareLog(0));
        int rim=0, caps=0;
        for(auto& q:joint.faces) if(q.kind==Beam)
        {
            if(q.n[0].y*y<-.999f) ++caps;
            for(auto p:q.p) if(p.y==(y==1?1:0))
            {
                CHECK((p.x==0 || p.x==1) && (p.z==0 || p.z==1));
                rim|=1<<(int(p.x)+int(2*p.z));
            }
        }
        CHECK(rim==15 && caps==1);
        post.at(1,y,0)=0;
        joint.build(post,1,front);
        for(auto& q:joint.faces) CHECK(q.kind!=Beam);
    }
    CHECK(b.faces[0].mix[0]==127 && b.faces[8].mix[2]==127*128);
    for (int j=0; j<9; ++j)
    {
        const auto& q=b.faces[j];
        CHECK(q.kind==Bark && q.mix[0]<q.mix[1]);
        CHECK(q.mix[0]-q.mix[3]==127 && q.mix[1]-q.mix[2]==127);
        if(j) CHECK(q.mix[0]==b.faces[j-1].mix[1] && q.mix[3]==b.faces[j-1].mix[2]);
    }
    cell.at(0,1,0)=0;
    cell.at(0,-1,0)=0;
    cell.at(-1,-1,0)=cell.at(1,-1,0)=167;
    cell.at(0,0,1)=70;
    CHECK(build(70)>9 && b.faces.front().kind==Roof);
    cell.at(1,-1,0)=0;
    CHECK(build(70)==1 && b.faces.front().kind==Brick);
    // A trunk crossing section and LOD boundaries shares every point
    // of the ring. The two independently generated chunks have no gap.
    for(int x=70; x<115; ++x)
    {
        Cell low{x,15,128,Enabled|High|Near},high{x,16,128,Enabled};
        low.at(0,0,0)=low.at(0,1,0)=high.at(0,-1,0)=high.at(0,0,0)=98;
        Builder a,d;
        a.build(low,1,top); d.build(high,1,top);
        CHECK(a.faces.size()>=9 && d.faces.size()>=9);
        for(int i=0;i<9;++i)
        {
            Point delta=a.faces[i].p[3]-d.faces[i].p[0];
            CHECK(delta.y==1 && delta.x==0 && delta.z==0);
        }
        // Flooding just the lower section changes its footprint. The
        // upper section must now cover the square instead of leaving
        // an open ring around the pile.
        low.at(1,0,0)=high.at(1,-1,0)=x%2?76:75;
        a.build(low,1,front); d.build(high,1,front);
        CHECK(a.faces.size()==1 && a.faces[0].kind==Bark && a.faces[0].variation==16);
        for(auto p:top(0).p)
        {
            bool sealed=false;
            for(auto& q:d.faces) if(q.kind==Beam)
                for(auto v:q.p) if(v.x==p.x && v.z==p.z && v.y+1==p.y) sealed=true;
            CHECK(sealed);
        }
    }
    // A nearby tree grows small twigs between the same major branches.
    // Removing a neighbour must not reshuffle the rest of the crown.
    for(int species : {98,126})
    {
        Cell tree{70,14,129,Enabled};
        tree.at(0,0,0)=tree.at(0,-1,0)=tree.at(0,1,0)=species;
        tree.at(1,0,0)=tree.at(-1,0,0)=tree.at(0,0,1)=tree.at(0,0,-1)=species==98?86:91;
        Builder far,close,pruned;
        far.build(tree,1,top);
        tree.mode|=Near|High;
        close.build(tree,1,top);
        tree.at(1,0,0)=0;
        pruned.build(tree,1,top);
        CHECK(far.faces.size()==9+4*(6+4+4));
        CHECK(close.faces.size()>far.faces.size());
        auto same=[](const Quad& a,const Quad& b) {
            for(int i=0;i<4;++i) { Point d=a.p[i]-b.p[i]; if(dot(d,d)>1.e-10f) return false; }
            return true;
        };
        size_t matched=0;
        for(const Quad& q:close.faces)
            if(matched<far.faces.size() && same(far.faces[matched],q)) ++matched;
        CHECK(matched==far.faces.size());
        CHECK(pruned.faces.size()<close.faces.size());
        size_t lost=close.faces.size()-pruned.faces.size();
        for(size_t i=9;i<pruned.faces.size();++i) CHECK(same(close.faces[lost+i],pruned.faces[i]));
    }
    cell=Cell{120,10,128,Enabled|High|Near};
    cell.at(0,0,0)=95;
    b.build(cell,1,front);
    const auto singleWindow=b.faces.size();
    CHECK(singleWindow>21 && b.faces[1].kind==Trim);
    cell.at(1,0,0)=95;
    b.build(cell,1,front);
    CHECK(b.faces.size()+5==singleWindow);
    cell.at(-1,0,0)=70;
    cell.at(0,1,0)=95;
    b.build(cell,2,[](int i){return i==0 ? front(0) : top(0);});
    CHECK(b.faces.front().kind==Pane && b.faces.front().p[0].z==.13f);
    CHECK(std::count_if(b.faces.begin(),b.faces.end(),[](const Quad& q){return q.kind==Pane;})==1);
    CHECK(b.faces.front().variation==0);
    cell.at(-1,0,0)=10;
    b.build(cell,1,front);
    CHECK(b.faces.front().kind==Pane && b.faces.front().p[0].z==.13f && b.faces.front().variation==255);
    CHECK(b.faces.size()==26); // pane, sill, jamb and its recessed rubber seal
    CHECK(std::count_if(b.faces.begin(),b.faces.end(),[](const Quad& q){return q.variation==64;})==5);
    CHECK(std::count_if(b.faces.begin(),b.faces.end(),[](const Quad& q){return q.variation==192;})==10);
    std::swap(cell.at(-1,0,0),cell.at(1,0,0));
    b.build(cell,1,front);
    CHECK(b.faces.size()==31); // only this side owns the shared jamb
    std::swap(cell.at(-1,0,0),cell.at(1,0,0));
    cell.at(-1,0,0)=0;
    b.build(cell,1,front);
    CHECK(b.faces.front().variation==0 && b.faces.front().p[0].z==0);
    cell.at(-1,0,0)=cell.at(0,1,0)=0;
    for(int id:{160,101})
    {
        cell.at(0,0,0)=id;
        b.build(cell,1,[](int){auto q=front(0); q.p[1].y=.5f; return q;});
        CHECK(b.faces.size()==1 && b.faces[0].kind==Board && b.faces[0].p[1].y==.5f);
    }
    cell.at(0,0,0)=70;
    b.build(cell,1,front);
    CHECK(b.faces.size()==50);
    for(const auto& q:b.faces) CHECK(q.kind==Brick && q.source==0);
    for(const auto& q:b.faces) for(auto v:q.mix) CHECK(!v);
    // A staggered course crosses x=16 without introducing a second
    // bevel. The two cells own matching corners, including their rise.
    for(int id : {70,58})
    {
        Cell l{15,11,200,Enabled|High|Near},r{16,11,200,Enabled|High|Near};
        l.at(0,0,0)=l.at(1,0,0)=r.at(-1,0,0)=r.at(0,0,0)=id;
        auto boundary=[&](const Cell& c,float x) {
            Builder m;
            m.build(c,1,id==70?front:top);
            std::vector<Point> positions;
            for(size_t i=0;i<m.faces.size();i+=5)
            {
                if(m.faces[i].kind!=classify(id)) break;
                for(auto p:m.faces[i].p) if(p.x==x) positions.push_back(p);
            }
            return positions;
        };
        auto left=boundary(l,1),right=boundary(r,0);
        CHECK(left.size()==(id==70?4:2) && left.size()==right.size());
        for(auto p:left)
            CHECK(std::any_of(right.begin(),right.end(),[&](Point q){return p.y==q.y && p.z==q.z;}));
        l.at(1,0,0)=232;
        CHECK(boundary(l,1).empty());
    }
    cell.at(0,-1,-1)=62;
    cell.at(0,1,-1)=81;
    b.build(cell,1,front);
    for(const auto& q:b.faces) for(int i=0;i<4;++i)
    {
        CHECK(std::abs(q.mix[i]/128-(1-q.p[i].y)*127.f)<.51f);
        CHECK(std::abs(q.mix[i]%128-q.p[i].y*127.f)<.51f);
    }
    cell.at(0,-1,-1)=cell.at(0,1,-1)=0;
    cell.at(0,0,0)=58;
    cell.at(1,0,0)=62;
    b.build(cell,1,top);
    for(const auto& q:b.faces) for(int i=0;i<4;++i)
    {
        CHECK(std::abs(q.mix[i]/128-q.p[i].x*127.f)<.51f);
        CHECK(q.mix[i]%128==0);
    }
    cell.at(0,0,0)=70;
    cell.at(1,0,0)=232;
    b.build(cell,1,front);
    CHECK(b.faces.size()>50);
    for(const auto& q:b.faces) if(q.kind==Beam)
        for(auto p:q.p) CHECK(p.x<=1.f && p.x>=0);
    cell.at(1,0,0)=0;
    cell.mode=Enabled;
    b.build(cell,1,front);
    CHECK(b.faces.size()==1);
    const uint32_t light[4]={0x00102017,0x40102017,0x80102017,0xc0102017};
    CHECK(faceLight(light,-.1f,0)==light[0]);
    CHECK(faceLight(light,1,1.2f)==light[2]);
    CHECK(faceLight(light,.5f,.5f)==0x60102017);
    {
        struct VertexLight { float position[3]; uint32_t color; };
        VertexLight vertices[9];
        for(int i=0;i<8;++i)
            vertices[i]={{float(14+(i&1)),float(9+(i>>2)),float(3+((i>>1)&1))},
                         0x00102017u+uint32_t(i)*0x20000000u};
        vertices[8]=vertices[0];
        vertices[8].color=0x20002017;
        TrunkLight t;
        t.gather(vertices,9,{14,9,3});
        CHECK(t.sample({0,0,0})==0x10082017);
        CHECK(t.sample({0,1,1})==0xc0102017);
        CHECK(t.sample({1,1,1})==0xe0102017);
        CHECK(t.sample({1,.5f,.5f})==0x80102017);
        t.gather(vertices,4,{14,9,3});
        CHECK(t.sample({1,1,0})==0x30102017);
    }
    cell=Cell{0,0,0,Enabled|Near};
    // A plank across a section seam must have matching height and
    // rounded lips on both halves, including the outermost rows.
    {
        Cell left{19199,11,19200,Enabled|High|Near},right{19200,11,19200,Enabled|High|Near};
        left.at(0,0,0)=left.at(1,0,0)=right.at(-1,0,0)=right.at(0,0,0)=81;
        Builder l,r;
        l.build(left,1,top);
        r.build(right,1,top);
        CHECK(l.faces.size()==20 && r.faces.size()==20);
        int matches=0;
        for(const auto& q:l.faces) for(auto p:q.p) if(p.x==1 && p.y>1)
        {
            bool found=false;
            for(const auto& f:r.faces) for(auto v:f.p)
                if(!v.x && p.z==v.z && p.y==v.y) found=true;
            CHECK(found && p.y<1.014f);
            ++matches;
        }
        CHECK(matches>=8);
        left.mode=Enabled;
        l.build(left,1,top);
        CHECK(l.faces.size()==1);
    }
    cell.at(0,0,0)=cell.at(0,1,0)=81;
    CHECK(cell.timberPost());
    cell.at(1,0,0)=cell.at(-1,0,0)=81;
    CHECK(!cell.timberPost());
    cell=Cell{10,10,10,Enabled|Near|High};
    cell.at(0,-1,0)=68;
    CHECK(build(68)>30);
    cell.at(1,1,0)=68;
    CHECK(build(68)<30);
    cell=Cell{15,10,10,Enabled|Near|High};
    cell.at(0,0,0)=62;
    cell.at(1,0,0)=51;
    auto mix=corner(cell,{1,1,1},{0,1,0}).mix;
    CHECK(mix/128==63 && mix%128==63);
    cell=Cell{10,10,10,Enabled|Near|High};
    cell.at(0,0,0)=160;
    cell.at(0,1,1)=95;
    cell.at(0,0,1)=70;
    cell.at(0,-1,0)=62;
    auto slab=[](int){auto q=top(0);for(auto& v:q.p)v.y=.5f;return q;};
    b.build(cell,1,slab);
    CHECK(b.faces.size()>20);
    CHECK(std::count_if(b.faces.begin(),b.faces.end(),[](const Quad& q){return q.kind==Blossom;})==36);
    CHECK(std::count_if(b.faces.begin(),b.faces.end(),[](const Quad& q){return q.kind==Rosette;})==96);
    cell.at(0,1,0)=232;
    b.build(cell,1,slab);
    CHECK(b.faces.size()==1);
    // Optional looks: reshape plain blocks, leave partial shapes alone, and
    // keep canopy vertices shared between neighbouring blocks.
    CHECK(styled(Enabled|Paper) && styled(Enabled|Craft) && !styled(Enabled|High|Near|Ray));
    for(int look : {int(Paper),int(Craft)})
    {
        StyleBuilder s;
        Cell plain{10,10,10,Enabled|Near|look};
        plain.at(0,0,0)=10;
        s.build(plain,1,top);
        CHECK(s.faces.size()==(look==Paper ? 4u : 9u) && s.faces[0].kind==Plain);
        // The pieces must cover one texture tile in the original winding,
        // even when the tile is flipped or occupies only part of an atlas.
        auto coversFace=[&]() {
            float area=0;
            for(const auto& q:s.faces)
            {
                if(!q.hasFaceUV) return false;
                for(int j=0;j<4;++j)
                {
                    auto a=s.facePoint(q,j),b=s.facePoint(q,(j+1)%4);
                    if(a.x<0 || a.x>1 || a.y<0 || a.y>1) return false;
                    area+=a.x*b.y-a.y*b.x;
                }
            }
            return std::abs(area-2)<1.e-5f;
        };
        CHECK(coversFace());
        if(look==Paper)
        {
            struct Vertex { float texcoord[2]; };
            Vertex tile[]={{{.75f,.5f}},{{.75f,.25f}},{{.5f,.25f}},{{.5f,.5f}}};
            for(int i=0;i<4;++i)
            {
                auto a=s.facePoint(s.faces[i],0),b=s.facePoint(s.faces[i],2);
                auto cornerUV=faceUV(tile,a.x,a.y),centerUV=faceUV(tile,b.x,b.y);
                CHECK(cornerUV.x==tile[i].texcoord[0] && cornerUV.y==tile[i].texcoord[1]);
                CHECK(centerUV.x==.625f && centerUV.y==.375f);
            }
        }
        for(const auto& q:s.faces) for(auto p:q.p)
            CHECK(p.x>=0 && p.x<=1 && p.z>=0 && p.z<=1 && p.y<=1 && p.y>.85f);
        s.build(plain,1,[](int){auto q=top(0);for(auto& v:q.p)v.y=.5f;return q;});
        CHECK(s.faces.empty());
        plain.at(0,0,0)=95;
        s.build(plain,1,front);
        CHECK(s.faces.empty()); // preserve textured glass
        if(look==Paper)
        {
            plain.at(0,0,0)=62;
            for(int x : {10,11})
            {
                plain.x=x;
                s.build(plain,1,top);
                CHECK(s.faces.size()==2 && coversFace());
            }
        }
        for(int id : {86,91})
        {
            Cell l{20,30,40,Enabled|Near|look},r{21,30,40,Enabled|Near|look};
            l.at(0,0,0)=l.at(1,0,0)=r.at(0,0,0)=r.at(-1,0,0)=id;
            s.build(l,1,top);
            CHECK(s.faces.size()==4 && coversFace());
            Point n{};
            for(float z : {0.f,1.f})
            {
                Point a=StyleBuilder::canopy(l,{1,1,z},look==Paper,id==91,n);
                Point c=StyleBuilder::canopy(r,{0,1,z},look==Paper,id==91,n);
                CHECK(std::abs(a.x-c.x-1)<1e-5f && std::abs(a.y-c.y)<1e-5f && std::abs(a.z-c.z)<1e-5f);
            }
        }
    }
    std::puts("RealWorld surface, layout, reconstruction, cache and geometry tests passed");
}
