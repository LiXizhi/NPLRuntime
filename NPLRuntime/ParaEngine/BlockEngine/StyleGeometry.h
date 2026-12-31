#pragma once
#include "RealWorldGeometry.h"

// Opt-in handmade looks. Both reuse the RealWorld section builder, its cache
// and the pack's own textures. Shapes depend only on the 27 surrounding cells,
// so neighbouring sections agree on every shared vertex.
namespace ParaEngine { namespace RealWorld {
// Any ordinary cube without a RealWorld class, such as a color block.
constexpr Kind Plain = Kind(24);
inline bool styled(int mode) { return (mode & (Paper|Craft)) != 0; }

struct StyleBuilder : Builder
{
    static bool solid(int id) { return id && id!=75 && id!=76; }
    static bool leafy(const Cell& c,int i,int j,int k) { return c.kind(i,j,k)==Crown; }

    // Keep the original face parameterization through folds and bevels.
    // Two bytes per corner, with exact halves and quarters for shared edges.
    static void mapFace(Quad& q,int j,float s,float t)
    {
        q.hasFaceUV=true;
        q.mix[j]=uint16_t(int(s*252+.5f)*256+int(t*252+.5f));
    }
    static PackedUV facePoint(const Quad& q,int j)
    {
        return {(q.mix[j]>>8)/252.f,(q.mix[j]&255)/252.f};
    }
    void fold(Kind k,int src,Point a,Point b,Point c,int edge)
    {
        quad(k,src,a,b,c,c);
        for(int j=0;j<4;++j)
        {
            auto uv=j<2 ? groundUV(0,(edge+j)%4) : PackedUV{.5f,.5f};
            mapFace(faces.back(),j,uv.x,uv.y);
        }
    }

    // Round the canopy by the leaves around a lattice point. Every incident
    // face computes the same position.
    static Point canopy(const Cell& c,Point p,bool paper,bool spruce,Point& normal)
    {
        int x=int(p.x),y=int(p.y),z=int(p.z),count=0;
        Point out{};
        for(int i=0;i<8;++i)
        {
            int u=i&1,v=(i>>1)&1,w=i>>2;
            if(!leafy(c,x+u-1,y+v-1,z+w-1)) continue;
            out=out+Point{1.f-2*u,1.f-2*v,1.f-2*w};
            ++count;
        }
        if(dot(out,out)<.01f) return p;
        normal=unit(out);
        static constexpr float inset[]={0,-.40f,-.25f,-.12f,0,.10f,.16f,.20f,0};
        float move=inset[count];
        if(paper)
        {
            // Alternate mountain and valley folds. A spruce gets pleated tiers.
            bool ridge=((c.x+x+c.z+z+(spruce ? 0 : c.y+y))&1)!=0;
            move+=ridge ? .13f : -.11f;
            if(spruce) move+=((c.y+y)&1) ? .11f : -.13f;
        }
        else move+=.05f*((hash(c.x+x,c.y+y,c.z+z)&255)/255.f-.5f);
        Point d=normal*move;
        auto bound=[](float f){return (std::max)(-.42f,(std::min)(.42f,f));};
        return p+Point{bound(d.x),bound(d.y),bound(d.z)};
    }

    void leaves(const Cell& c,const Quad& q,bool paper)
    {
        Point n=q.n[0];
        if(leafy(c,int(n.x),int(n.y),int(n.z))) return;
        bool spruce=c.at(0,0,0)==91;
        Point p[4],m[4],center{},normal{};
        for(int j=0;j<4;++j)
        {
            m[j]=n;
            p[j]=canopy(c,q.p[j],paper,spruce,m[j]);
            center=center+p[j]*.25f;
            normal=normal+m[j]*.25f;
        }
        normal=unit(normal+n*.2f);
        center=center+n*(paper ? .15f : .13f);
        if(paper)
        {
            for(int j=0;j<4;++j) fold(Crown,q.source,p[j],p[(j+1)%4],center,j);
            return;
        }
        // A padded felt tuft with continuous normals.
        for(int j=0;j<4;++j)
        {
            int l=(j+3)%4,r=(j+1)%4;
            Point a=(p[l]+p[j])*.5f,b=(p[j]+p[r])*.5f;
            Point na=unit(m[l]+m[j]),nb=unit(m[j]+m[r]);
            a=a+na*.05f; b=b+nb*.05f;
            quad(Crown,q.source,a,p[j],b,center);
            Quad& f=faces.back();
            f.n[0]=na; f.n[1]=m[j]; f.n[2]=nb; f.n[3]=normal;
            auto left=groundUV(0,l),mid=groundUV(0,j),right=groundUV(0,r);
            mapFace(f,0,(left.x+mid.x)*.5f,(left.y+mid.y)*.5f);
            mapFace(f,1,mid.x,mid.y);
            mapFace(f,2,(right.x+mid.x)*.5f,(right.y+mid.y)*.5f);
            mapFace(f,3,.5f,.5f);
        }
    }

    // One facet per triangle. The diagonal alternates like a folded sheet.
    void sheet(const Cell& c,const Quad& q)
    {
        Point p[4];
        for(int j=0;j<4;++j)
        {
            Corner s=corner(c,q.p[j],q.n[0]);
            p[j]=s.p;
        }
        int turn=(c.x+c.y+c.z)&1;
        for(int t=0;t<2;++t)
        {
            int i[]={turn,(turn+1+t)%4,(turn+2+t)%4};
            quad(q.kind,q.source,p[i[0]],p[i[1]],p[i[2]],p[i[2]]);
            Quad& f=faces.back();
            f.variation=q.variation;
            for(int j=0;j<4;++j)
            {
                auto uv=groundUV(0,i[(std::min)(j,2)]);
                mapFace(f,j,uv.x,uv.y);
            }
        }
    }

    // Color blocks become modular paper units: four flaps meet in a dimple.
    void pinwheel(const Quad& q,float depth)
    {
        Point center=(q.p[0]+q.p[1]+q.p[2]+q.p[3])*.25f-q.n[0]*depth;
        for(int j=0;j<4;++j) fold(q.kind,q.source,q.p[j],q.p[(j+1)%4],center,j);
    }

    // Soften exposed edges and leave a fine joint between flush blocks.
    void rounded(const Cell& c,const Quad& q,float radius)
    {
        Point n=q.n[0],o=q.p[0],u=q.p[1]-o,v=q.p[3]-o;
        Point edge[]={v*-1.f,u,v,u*-1.f};
        float dip[4],pull[4];
        for(int i=0;i<4;++i)
        {
            Point e=edge[i];
            int x=int(e.x),y=int(e.y),z=int(e.z);
            bool side=solid(c.at(x,y,z)),front=solid(c.at(x+int(n.x),y+int(n.y),z+int(n.z)));
            dip[i]=front ? 0 : side ? radius*.42f : radius;
            pull[i]=!front && !side ? radius : 0;
        }
        const float s[]={0,radius*2.4f,1-radius*2.4f,1};
        auto vertex=[&](int i,int j,Point& normal) {
            float down=0;
            Point p=o+u*s[i]+v*s[j];
            normal=n;
            auto apply=[&](int e){
                down=(std::max)(down,dip[e]);
                p=p-edge[e]*pull[e];
                normal=normal+edge[e]*(pull[e]>0 ? 1.f : dip[e]>0 ? .5f : 0.f);
            };
            if(j==0) apply(0);
            if(i==3) apply(1);
            if(j==3) apply(2);
            if(i==0) apply(3);
            normal=unit(normal);
            return p-n*down;
        };
        for(int j=0;j<3;++j) for(int i=0;i<3;++i)
        {
            Point m[4],a=vertex(i,j,m[0]),b=vertex(i+1,j,m[1]),d=vertex(i+1,j+1,m[2]),e=vertex(i,j+1,m[3]);
            quad(q.kind,q.source,a,b,d,e);
            std::copy_n(m,4,faces.back().n);
            mapFace(faces.back(),0,s[i],s[j]);
            mapFace(faces.back(),1,s[i+1],s[j]);
            mapFace(faces.back(),2,s[i+1],s[j+1]);
            mapFace(faces.back(),3,s[i],s[j+1]);
        }
    }

    // Accordion folds over the pitched side of a stair roof.
    void pleats(size_t first)
    {
        const size_t end=faces.size();
        for(size_t i=first;i<end;++i)
        {
            Quad q=faces[i];
            if(q.kind!=Roof || std::abs(q.n[0].y)<.5f || std::abs(q.n[0].y)>.9f) continue;
            Point across=q.p[1]-q.p[0],lift=q.n[0]*.12f;
            for(int j=0;j<4;++j)
            {
                float a=j*.25f,b=a+.25f;
                Point l=(j&1)?lift:Point{},r=(j&1)?Point{}:lift;
                Point p0=q.p[0]+across*a+l,p1=q.p[0]+across*b+r,p2=q.p[3]+across*b+r,p3=q.p[3]+across*a+l;
                if(j==0) { faces[i]=Quad{}; Point n=unit(cross(p1-p0,p3-p0)); faces[i]={{p0,p1,p2,p3},{n,n,n,n},Roof,q.source}; }
                else quad(Roof,q.source,p0,p1,p2,p3);
                auto& strip=j==0 ? faces[i] : faces.back();
                mapFace(strip,0,a,0); mapFace(strip,1,b,0);
                mapFace(strip,2,b,1); mapFace(strip,3,a,1);
            }
        }
    }

    template<class Source> void build(const Cell& c,int count,Source source)
    {
        const bool paper=(c.mode & Paper)!=0;
        Kind k=c.kind(0,0,0);
        faces.clear();
        if(!count) return;
        // Keep the pack's own glass and frame, including the alpha mask.
        if(k==Pane) return;
        if(k==Roof || k==Brick || k==Bark || k==Lantern || c.at(0,0,0)==160 || c.at(0,0,0)==101)
        {
            // The shared builder recognizes roofs, ridges and trees.
            Cell plain=c;
            if(paper) plain.mode&=~Near;
            Builder::build(plain,count,source);
            if(k!=Brick || (!faces.empty() && faces.front().kind==Roof))
            {
                if(paper && k==Roof) pleats(0);
                return;
            }
            faces.clear();
        }
        for(int f=0;f<count;++f)
        {
            Quad q=source(f);
            for(const auto& p:q.p)
                if((p.x!=0 && p.x!=1) || (p.y!=0 && p.y!=1) || (p.z!=0 && p.z!=1))
                { faces.clear(); return; }
            q.source=f;
            q.kind=k==Original ? Plain : k;
            if(k==Crown) { leaves(c,q,paper); continue; }
            if(terrain(k))
            {
                q.variation=c.waterLine();
                if(k==Grass && q.n[0].y<-.5f) q.kind=Soil;
                if(paper) { sheet(c,q); continue; }
                Quad pieces[4];
                const Quad* patches=ground(c,q,pieces) ? pieces : nullptr;
                if(k==Grass && q.n[0].y>.9f && c.nearDetail() && !c.at(0,1,0))
                {
                    Random random{hash(c.x,c.y,c.z)};
                    meadow(c,random,q,patches);
                }
                continue;
            }
            if(paper)
            {
                if(k==Original) pinwheel(q,.085f);
                else { q.mix[0]=cardUV(0); q.mix[1]=cardUV(1); q.mix[2]=cardUV(2); q.mix[3]=cardUV(3); faces.push_back(q); }
            }
            else rounded(c,q,k==Original ? .06f : .05f);
        }
    }
};
}}
