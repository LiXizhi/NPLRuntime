// CPU camera for articulated scenes. No display context or solver access.
// All geometry, viewpoints and surface parameters come from the caller.
#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <locale>
#include <sstream>
#include <string>
#include <vector>

namespace ParaEngine { namespace Optics {

constexpr float pi = 3.14159265359f;

struct V {
    float x = 0, y = 0, z = 0;
    V operator+(V b) const { return {x+b.x,y+b.y,z+b.z}; }
    V operator-(V b) const { return {x-b.x,y-b.y,z-b.z}; }
    V operator*(V b) const { return {x*b.x,y*b.y,z*b.z}; }
    V operator*(float f) const { return {x*f,y*f,z*f}; }
};

inline float dot(V a,V b) { return a.x*b.x+a.y*b.y+a.z*b.z; }
inline V cross(V a,V b) { return {a.y*b.z-a.z*b.y,a.z*b.x-a.x*b.z,a.x*b.y-a.y*b.x}; }
inline V unit(V a) { return a*(1.f/std::sqrt(std::max(1.e-30f,dot(a,a)))); }
inline float sat(float x) { return std::max(0.f,std::min(1.f,x)); }
inline float sq(float x) { return x*x; }
inline float mix(float a,float b,float t) { return a+(b-a)*t; }
inline V mix(V a,V b,float t) { return a+(b-a)*t; }
inline bool bounded(V p,float l,float h) {
    return p.x>=l && p.x<=h && p.y>=l && p.y<=h && p.z>=l && p.z<=h;
}
inline std::istream& operator>>(std::istream& in,V& v) { return in>>v.x>>v.y>>v.z; }

struct Pose {
    V origin,x{1,0,0},y{0,1,0},z{0,0,1};
    V dir(V a) const { return x*a.x+y*a.y+z*a.z; }
    V local(V a) const { return {dot(a,x),dot(a,y),dot(a,z)}; }
    V point(V a) const { return origin+dir(a); }
    Pose transform(const Pose& b) const { return {point(b.origin),dir(b.x),dir(b.y),dir(b.z)}; }

    bool look(V p,V a,V up) {
        origin=p; z=unit(a-p);
        x=unit(cross(z,up)); y=cross(x,z);
        return dot(y,y)>.999f;
    }
    bool orient(float w,V v) {
        float n=w*w+dot(v,v);
        if (!(n>.98f && n<1.02f)) return false;
        auto rotate=[&](V r){ return r+cross(v,cross(v,r)+r*w)*(2/n); };
        x=rotate({1,0,0}); y=rotate({0,1,0}); z=rotate({0,0,1});
        return true;
    }
};

struct Material {
    V base;
    float roughness=.5f, metal=0, luminous=0, texture=0, frequency=0;
};
struct Vertex { V p,n; };
struct Triangle { unsigned a,b,c; };

struct Solid {
    int body=0;
    Pose anchor;
    Material material;
    std::vector<Vertex> mesh;
    std::vector<Triangle> indices;

    void quad(unsigned a,unsigned b,unsigned c,unsigned d) {
        indices.push_back({a,b,c});
        indices.push_back({a,c,d});
    }

    // Project six patches to a rounded cuboid. A bevel affects lighting
    // and silhouette without changing the collision shape.
    void box(V h,float r) {
        V sizes[3]={{h.x,0,0},{0,h.y,0},{0,0,h.z}};
        for (int axis=0;axis<3;++axis) {
            V u=sizes[(axis+1)%3],v=sizes[(axis+2)%3],s=sizes[axis];
            float a=1-r/std::sqrt(dot(u,u)),b=1-r/std::sqrt(dot(v,v));
            float xs[]={-1,-a,a,1},ys[]={-1,-b,b,1};
            unsigned size=r>0 ? 4 : 2;
            for(float sign: {-1.f,1.f}) {
                V outward=unit(s)*sign;
                for(unsigned j=0;j<size;++j)
                    for(unsigned i=0;i<size;++i) {
                        float t=r ? xs[i] : 2.f*i-1, k=r ? ys[j] : 2.f*j-1;
                        V pos=s*sign+u*t+v*k;
                        V core=s*sign-outward*r+u*std::max(-a,std::min(a,t))+v*std::max(-b,std::min(b,k));
                        V n=r ? unit(pos-core) : outward;
                        mesh.push_back({core+n*r,n});
                        if(i && j) {
                            unsigned last=(unsigned)mesh.size()-1;
                            quad(last-size-1,last-size,last,last-1);
                        }
                    }
            }
        }
    }
    void round(float radius,float half,float bevel,unsigned steps) {
        auto ring=[&](float z,float r,float nz,float nr){
            unsigned first=(unsigned)mesh.size();
            for(unsigned i=0;i<steps;++i) {
                float ang=2*pi*i/steps,c=std::cos(ang),s=std::sin(ang);
                mesh.push_back({{r*c,r*s,z},{nr*c,nr*s,nz}});
                if(first) {
                    unsigned k=first+i,l=first+(i+1)%steps;
                    quad(k-steps,l-steps,l,k);
                }
            }
        };
        float inner=radius-bevel;
        for(float sign: {-1.f,1.f}) {
            if(sign<0 && inner>0) ring(-half,0,-1,0);
            int count=inner>0 ? 1 : 5;
            for(int i=0;i<=count;++i) {
                float f=(sign<0 ? count-i : i)*(.5f*pi/count);
                float y=std::sin(f),x=std::cos(f);
                ring(sign*(half-bevel+bevel*y),inner+bevel*x,sign*y,x);
            }
            if(sign>0 && inner>0) ring(half,0,1,0);
        }
    }
};

#include "CameraSensor.inl"

struct Lens {
    Pose axes;
    int w=0,h=0;
    float pitch=0,nearPlane=.001f;
    bool parallel=false;
    // Physical lengths use the same units as the camera pose. Positive
    // shifts move the principal point toward the local +X and +Y axes.
    float focus=1,diameter=0,falloff=0,shiftX=0,shiftY=0;
    V exposure{1,1,1};
    CameraSensor sensor;

    bool setup(int width,int height,float fov,bool ortho=false) {
        if(width<1 || height<1 || width>4096 || height>4096 || width>4194304/height ||
           !(fov>.0001f && fov<(ortho ? 10000.f : 175.f))) return false;
        w=width; h=height; parallel=ortho;
        pitch=(ortho ? fov : 2*std::tan(fov*pi/360))/h;
        return true;
    }
    V at(int x,int y,float depth) const {
        float step=parallel ? pitch : pitch*depth;
        return axes.point({(x+.5f-w*.5f-shiftX)*step,(h*.5f-y-.5f-shiftY)*step,depth});
    }
    V project(V p) const {
        float r=1/(parallel ? pitch : p.z*pitch);
        return {w*.5f+p.x*r-.5f+shiftX,h*.5f-p.y*r-.5f-shiftY,parallel ? p.z : 1/p.z};
    }
};

struct Hit {
    V normal;
    int shape=-1;
};

// Screen-space triangle conversion. The shadow pass stores only depth.
struct Buffer {
    Lens cam;
    std::vector<float> depth;
    std::vector<Hit> hits;
    std::vector<Vertex> projected;
    uint64_t budget=0;
    V clipNormal;
    float clipOffset=0;
    bool oblique=false;

    void start(Lens lens,bool shadow) {
        cam=lens;
        oblique=false;
        depth.assign(cam.w*cam.h,1.e15f);
        if(!shadow) hits.resize(depth.size());
        budget=60000000ull+static_cast<uint64_t>(depth.size())*160;
    }
    float plane(V v,int side) const {
        if(!side) return v.z-cam.nearPlane;
        if(side==5) return dot(v,clipNormal)+clipOffset;
        float extent=(cam.parallel ? 1.f : v.z)*cam.pitch*.5f;
        if(side<3) {
            float x=v.x+2*extent*cam.shiftX;
            return cam.w*extent+(side==1 ? x : -x);
        }
        float y=v.y+2*extent*cam.shiftY;
        return cam.h*extent+(side==3 ? y : -y);
    }
    template<bool Shadow>
    bool triangle(const Vertex& va,const Vertex& vb,const Vertex& vc,int index) {
        V a=cam.project(va.p), b=cam.project(vb.p), c=cam.project(vc.p);
        float left=std::max(0.f,std::min({a.x,b.x,c.x})),right=std::min(cam.w-1.f,std::max({a.x,b.x,c.x}));
        float top=std::max(0.f,std::min({a.y,b.y,c.y})),bottom=std::min(cam.h-1.f,std::max({a.y,b.y,c.y}));
        if(left>right || top>bottom) return true;
        int x0=(int)std::ceil(left),y0=(int)std::ceil(top), x1=(int)right,y1=(int)bottom;
        if(x0>x1 || y0>y1) return true;
        V e=b-a, f=c-a;
        float det=e.x*f.y-e.y*f.x;
        if(std::abs(det)<1.e-8f) return true;
        float dx=f.y/det,dy=-f.x/det,ex=-e.y/det,ey=e.x/det;
        uint64_t work=(x1-x0+1)*(y1-y0+1);
        if(work>budget) return false;
        budget-=work;
        for(int y=y0;y<=y1;++y) {
            float u0=(y-a.y)*dy,v0=(y-a.y)*ey;
            for(int x=x0;x<=x1;++x) {
                float u=u0+(x-a.x)*dx,v=v0+(x-a.x)*ex,w=1-u-v;
                if(u<-.00001f || v<-.00001f || w<-.00001f) continue;
                float z=w*a.z+u*b.z+v*c.z;
                int k=y*cam.w+x;
                float d=cam.parallel ? z : 1/z;
                if(d>=depth[k] || !(d>0)) continue;
                depth[k]=d;
                if(!Shadow) {
                    if(!cam.parallel) { u*=b.z; v*=c.z; w*=a.z; }
                    hits[k]={unit(va.n*w+vb.n*u+vc.n*v),index};
                }
            }
        }
        return true;
    }
    template<bool Shadow>
    bool render(const Solid& shape,const Pose& pose,int index) {
        projected.clear();
        const int planes=oblique ? 6 : 5;
        unsigned outside=(1u<<planes)-1,partial=0;
        for(const auto& v:shape.mesh) {
            V p=cam.axes.local(pose.point(v.p)-cam.axes.origin);
            unsigned mask=0;
            for(int i=0;i<planes;++i)
                if(plane(p,i)<0) mask|=1u<<i;
            outside&=mask; partial|=mask;
            projected.push_back({p,pose.dir(v.n)});
        }
        if(outside) return true;
        for(const auto& f:shape.indices) {
            auto& a=projected[f.a]; auto& b=projected[f.b]; auto& c=projected[f.c];
            if(!partial) {
                if(!triangle<Shadow>(a,b,c,index)) return false;
            } else {
                // Clip in camera space. Distant wall triangles crossing the
                // focal plane otherwise project millions of pixels away,
                // leaving holes and unstable edges in single precision.
                Vertex buffers[2][12];
                int n=3;
                Vertex* poly=buffers[0];
                Vertex* out=buffers[1];
                poly[0]=a; poly[1]=b; poly[2]=c;
                for(int i=0;i<planes && n>=3;++i) {
                    if(!(partial&(1u<<i))) continue;
                    int count=0;
                    Vertex prev=poly[n-1];
                    float last=plane(prev.p,i);
                    for(int j=0;j<n;++j) {
                        Vertex cur=poly[j];
                        float next=plane(cur.p,i);
                        if((next>=0)!=(last>=0)) {
                            float t=last/(last-next);
                            out[count++]={mix(prev.p,cur.p,t),mix(prev.n,cur.n,t)};
                        }
                        if(next>=0) out[count++]=cur;
                        if(count>9) return false;
                        prev=cur; last=next;
                    }
                    n=count;
                    std::swap(poly,out);
                }
                for(int i=2;i<n;++i)
                    if(!triangle<Shadow>(poly[0],poly[i-1],poly[i],index)) return false;
            }
        }
        return true;
    }
};

// Stable object-space surface finish. Values are generated independently of
// camera pose, image location, time and shape index.
inline float noise(int i,int j) {
    uint32_t h=static_cast<uint32_t>(i)*0x9e3779b1u+static_cast<uint32_t>(j)*0x27d4eb2du;
    h^=h>>16; h*=0x85ebca6bu; h^=h>>13;
    return (h&65535)*(1/65535.f);
}
inline float texture(float a,float b) {
    a=std::fmod(a,1048576.f); b=std::fmod(b,1048576.f);
    int x=(int)std::floor(a),y=(int)std::floor(b);
    float dx=a-x,dy=b-y;
    dx=dx*dx*(3-2*dx); dy=dy*dy*(3-2*dy);
    return mix(mix(noise(x,y),noise(x+1,y),dx),mix(noise(x,y+1),noise(x+1,y+1),dx),dy)-.5f;
}
inline float finish(const Material& m,V p) {
    if(!m.texture) return 1;
    float x=p.x*m.frequency, y=(p.y+p.z)*m.frequency;
    if(m.texture>0)
        return 1+m.texture*(texture(x,y)+.42f*texture(x*4.2f,y*4.2f));
    // Long fibres along the surface tangent, varying in direction and tone.
    float t=y+texture(.055f*x,.063f*y)*2.3f+texture(.015f*x,.01f*y)*5.f;
    float fibre=texture(.07f*x,1.7f*t)+.62f*texture(.024f*x,.68f*t);
    float band=std::sin(t*1.6f+fibre*2)*.2f;
    return 1-m.texture*(fibre+band+.5f*texture(.025f*x,.125f*t));
}

// One opt-in, finite-roughness planar interface. Anchor and normal are local
// to the receiver. Only points on that body's plane are coated. The reflected
// view never alters the primary depth, shadow maps, physics or camera pose.
struct Coating {
    int body=-1;
    V anchor,axis,normal,centre;
    float normalIncidence=0,spread=0;
    bool active=false;
    Lens reflected;
    std::vector<float> distance;
    struct Layer {
        int w=0,h=0;
        std::vector<V> rgb;
        void reset(int width,int height) {
            w=width;h=height;rgb.resize(w*h);
        }
        V bilinear(float x,float y) const {
            x=std::max(0.f,std::min(x,w-1.f)); y=std::max(0.f,std::min(y,h-1.f));
            int a=(int)x,b=(int)y,c=std::min(w-1,a+1),d=std::min(h-1,b+1);
            return mix(mix(rgb[b*w+a],rgb[b*w+c],x-a),mix(rgb[d*w+a],rgb[d*w+c],x-a),y-b);
        }
    };
    std::vector<Layer> mip;

    template<class Lookup>
    bool setup(std::istream& in,Lookup lookup) {
        std::string name;
        if(body>=0 || !(in>>name>>anchor>>axis>>normalIncidence>>spread) ||
           name.size()>256 || !bounded(anchor,-10000,10000) || !bounded(axis,-10,10) ||
           !(dot(axis,axis)>1.e-8f && normalIncidence>0 && normalIncidence<=1 &&
             spread>=0 && spread<=1)) return false;
        axis=unit(axis);
        body=lookup(name);
        return body>=0;
    }
    // Reflect the whole basis, preserving pixel handedness across the
    // interface. Clip in the virtual camera so intersecting triangles and
    // objects on the far side of the interface cannot cover the reflection.
    bool start(Lens primary,const Pose& receiver,Buffer& buffer,int quality) {
        active=false;
        centre=receiver.point(anchor);
        normal=unit(receiver.dir(axis));
        float height=dot(normal,primary.axes.origin-centre);
        if(!(height>.0001f)) return false;
        auto reflect=[&](V a){return a-normal*(2*dot(a,normal));};
        primary.axes={primary.axes.origin-normal*(2*height),reflect(primary.axes.x),
                      reflect(primary.axes.y),reflect(primary.axes.z)};
        int cap=quality==0 ? 256 : quality==1 ? 512 : 1024;
        float factor=std::max(1.f,std::max(primary.w,primary.h)/(float)cap);
        primary.w=(int)std::ceil(primary.w/factor);
        primary.h=(int)std::ceil(primary.h/factor);
        primary.pitch*=factor;primary.shiftX/=factor;primary.shiftY/=factor;
        reflected=primary;
        buffer.start(reflected,false);
        buffer.clipNormal=reflected.axes.local(normal);
        buffer.clipOffset=-height-.00005f;
        buffer.oblique=true;
        buffer.hits.assign(buffer.depth.size(),Hit{});
        return true;
    }
    void reduce() {
        int w=reflected.w,h=reflected.h;
        size_t k=1;
        while(w>1 || h>1) {
            if(mip.size()==k) mip.emplace_back();
            Layer& next=mip[k];
            const Layer& last=mip[k-1];
            w=(w+1)/2;h=(h+1)/2;
            next.reset(w,h);
            for(int y=0;y<h;++y) for(int x=0;x<w;++x)
                next.rgb[y*w+x]=last.bilinear(2*x+.5f,2*y+.5f);
            ++k;
        }
        mip.resize(k);
        active=true;
    }
    V sample(V base,V p,float nv) const {
        V a=reflected.axes.local(p-reflected.axes.origin);
        if(a.z<reflected.nearPlane) return base;
        V q=reflected.project(a);
        if(q.x<-.5f || q.y<-.5f || q.x>reflected.w-.5f || q.y>reflected.h-.5f) return base;
        int x=std::min(reflected.w-1,(int)(q.x+.5f)),y=std::min(reflected.h-1,(int)(q.y+.5f));
        float z=distance[y*reflected.w+x];
        // Roughness expands the reflected footprint with distance from
        // the surface. A touching object always keeps a sharp contact.
        float separation=std::max(0.f,z-a.z);
        float radius=spread*separation/(reflected.pitch*(reflected.parallel ? 1.f : z));
        float lod=std::min((float)(mip.size()-1),std::log2(1+radius));
        int i=(int)lod;
        auto read=[&](int m) {
            float r=1.f/(1<<m);
            return mip[m].bilinear((q.x+.5f)*r-.5f,(q.y+.5f)*r-.5f);
        };
        V reflection=read(i);
        if(i+1<(int)mip.size()) reflection=mix(reflection,read(i+1),lod-i);
        float fresnel=mix(normalIncidence,1.f,sq(sq(1-nv))*(1-nv));
        return mix(base,reflection,fresnel);
    }
};

#include "OpticalBounce.inl"

struct Scene {
    Coating coating;
    Bounce bounce;
    std::vector<Solid> shapes;
    V direction=unit({-.7f,.35f,1}),sun{.86f,.8f,.72f};
    V sky{.44f,.51f,.58f},ground{.26f,.23f,.22f};
    V centre;
    float radius=1,angle=.1f,nearPlane=.001f;
    std::vector<Pose> poses;
    Buffer shade,view;
    // One finite area source in addition to the directional light. Intensities
    // specify linear irradiance at unit distance. Its perspective depth buffer
    // and its penumbra are independent of the viewing camera.
    struct Emitter {
        Pose pose;
        V flux;
        float radius=0,fov=0;
        Buffer shadow;
        bool setup(std::istream& in) {
            V p,t;
            if(radius>0 || !(in>>p>>t>>flux>>radius>>fov) ||
               !bounded(p,-10000,10000) || !bounded(t,-10000,10000) || !bounded(flux,0,1000) ||
               !(radius>=.0001f && radius<=100 && fov>=1 && fov<=160) ||
               dot(t-p,t-p)<1.e-8f) return false;
            V up=std::abs(unit(t-p).z)<.99f ? V{0,0,1} : V{0,1,0};
            return pose.look(p,t,up);
        }
        bool start(int resolution) {
            Lens cam;
            if(!cam.setup(resolution,resolution,fov)) return false;
            cam.axes=pose;
            cam.nearPlane=std::max(.0001f,.1f*radius);
            shadow.start(cam,true);
            return true;
        }
    } emitter;
    // Visibility of the two light sources and local ambient occlusion.
    // Filter these terms independently of surface colour and specular detail.
    std::vector<V> irradiance,scratch;


    // Text is accepted once, during setup. Each subsequent exposure reads only
    // current rigid transforms. Parsing and allocation are bounded for shared worlds.
    template<class Lookup>
    bool parse(const std::string& text,Lookup body) {
        if(text.size()>1048576 || text.find('\0')!=std::string::npos) return false;
        std::istringstream input(text);
        input.imbue(std::locale::classic());
        std::string kind;
        size_t size=0;
        while(input>>kind) {
            if(kind=="sun") {
                if(!(input>>direction>>sun>>centre>>radius>>angle) ||
                   !bounded(direction,-10,10) || dot(direction,direction)<1.e-8f ||
                   !bounded(sun,0,12) || !bounded(centre,-10000,10000) ||
                   !(radius>.001f && radius<=1000 && angle>=0 && angle<=.6f)) return false;
                direction=unit(direction);
                continue;
            }
            if(kind=="panel") {
                if(!emitter.setup(input)) return false;
                continue;
            }
            if(kind=="bounce") {
                if(!bounce.setup(input)) return false;
                continue;
            }
            if(kind=="coat") {
                if(!coating.setup(input,body)) return false;
                continue;
            }
            if(kind=="ambient") {
                if(!(input>>sky>>ground) || !bounded(sky,0,8) || !bounded(ground,0,8)) return false;
                continue;
            }
            if(kind=="near") {
                if(!(input>>nearPlane) || !(nearPlane>=.0001f && nearPlane<=1000)) return false;
                continue;
            }
            if(shapes.size()>=4096) return false;
            std::string name;
            Solid s;
            Material& m=s.material;
            V axis,h;
            float w=0,r=0;
            int sides=0;
            if(!(input>>name>>s.anchor.origin>>w>>axis>>h>>r>>sides>>m.base>>
                 m.roughness>>m.metal>>m.luminous>>m.texture>>m.frequency)) return false;
            if(name.size()>256 || (s.body=body(name))<0 || !s.anchor.orient(w,axis) ||
               !bounded(s.anchor.origin,-10000,10000) || !bounded(h,1.e-6f,1000) ||
               !(r>=0 && r<=std::min({h.x,h.y,h.z})) || sides<6 || sides>64 ||
               !bounded(m.base,0,1) || !(m.roughness>=.04f && m.roughness<=1 &&
               m.metal>=0 && m.metal<=1 && m.luminous>=0 && m.luminous<=20 &&
               m.texture>=-1 && m.texture<=1 && m.frequency>=0 && m.frequency<=100000)) return false;
            m.base=m.base*m.base;
            if(kind=="box") s.box(h,r);
            else if(kind=="cylinder") s.round(h.x,h.z,r,sides);
            else if(kind=="capsule" && h.z>=h.x) s.round(h.x,h.z,h.x,sides);
            else if(kind=="sphere") s.round(h.x,h.x,h.x,sides);
            else return false;
            size+=s.mesh.size();
            if(size>400000) return false;
            shapes.push_back(std::move(s));
        }
        poses.resize(shapes.size());
        return !shapes.empty();
    }

    // A disk of taps for percentage closer filtering and local occlusion.
    struct Tap { float x,y; };
    std::array<Tap,24> taps;
    Scene() {
        for(int i=0;i<(int)taps.size();++i) {
            float a=i*2.39996323f, r=std::sqrt((i+.5f)/taps.size());
            taps[i]={r*std::cos(a),r*std::sin(a)};
        }
    }

    float visibility(V p,V normal,float cosine,int quality) const {
        const Lens& l=shade.cam;
        V q=l.project(l.axes.local(p-l.axes.origin));
        if(q.x<0 || q.x>=l.w-1 || q.y<0 || q.y>=l.h-1) return 1;
        V a=l.axes.local(normal);
        float xSlope=a.x/std::max(.12f,cosine),ySlope=-a.y/std::max(.12f,cosine);
        float bias=l.pitch*(.47f+.24f/(cosine+.13f));
        // Receiver plane depth at the actual sample, not just its centre.
        auto probe=[&](float x,float y) {
            int i=(int)(q.x+x+.5f),j=(int)(q.y+y+.5f);
            if(i<0 || i>=l.w || j<0 || j>=l.h) return -1.f;
            float delta=(i-q.x)*xSlope+(j-q.y)*ySlope;
            return q.z+l.pitch*delta-shade.depth[j*l.w+i]-bias;
        };
        float disk=1.1f;
        if(angle>0) {
            float scale=std::min(28.f,.5f*angle*l.h),hits=0,blocker=0;
            for(int i=0;i<6;++i) {
                float off=i==0 ? 0 : scale;
                float gap=probe(taps[i].x*off,taps[i].y*off);
                if(gap>0) { hits+=1; blocker+=gap; }
            }
            if(hits>0) disk+=std::min(38.f,angle*blocker/(l.pitch*hits));
        }
        // Random rotation is per texel on the light, so it is stationary
        // relative to the surface when the optical mount turns.
        float rot=noise((int)q.x,(int)q.y)*2*pi;
        int n=quality==0 ? 8 : 24;
        float k=disk*std::sqrt(24.f/n),xx=k*std::cos(rot),yy=k*std::sin(rot);
        float sum=0;
        for(int j=0;j<n;++j) {
            auto t=taps[j];
            float v=probe(xx*t.x-yy*t.y,yy*t.x+xx*t.y);
            sum+=sat(.5f-v/l.pitch);
        }
        float edge=std::min({q.x,q.y,l.w-1-q.x,l.h-1-q.y});
        return mix(1.f,sum/n,sat(edge/(.085f*l.w)));
    }

    float occlusion(int x,int y,V p,V n,float depth,int quality) const {
        const Lens& lens=view.cam;
        float pixel=lens.pitch*(lens.parallel ? 1.f : depth);
        float reach=radius*.09f, k=std::min(90.f,reach/pixel),sum=0;
        int count=quality ? 18 : 8;
        for(int i=0;i<count;++i) {
            float r=(i+.5f)/count;
            float scale=(1.6f+k*r*r)*std::sqrt(24.f/(i+.5f));
            auto t=taps[i];
            int u=x+(int)std::round(t.x*scale),v=y+(int)std::round(t.y*scale);
            if(u<0 || v<0 || u>=lens.w || v>=lens.h) continue;
            float z=view.depth[v*lens.w+u];
            if(std::abs(z-depth)>reach) continue;
            V d=lens.at(u,v,z)-p;
            float f=dot(n,d)-pixel*.20f;
            if(f<=0) continue;
            float len=dot(d,d);
            sum+=f*(1/sqrtf(len+1.e-15f))*sat(1-len/(reach*reach));
        }
        return std::max(.24f,1-1.94f*sum/count);
    }

    float areaVisibility(V p,V n,int quality) const {
        const Lens& l=emitter.shadow.cam;
        V q=l.axes.local(p-l.axes.origin);
        if(q.z<=l.nearPlane) return 0;
        V uv=l.project(q);
        float edge=std::min({uv.x,uv.y,l.w-1-uv.x,l.h-1-uv.y});
        if(!(edge>0)) return 0;
        V a=l.axes.local(n);
        float plane=dot(a,q);
        if(plane>=0) return 0;
        float pixel=q.z*l.pitch;
        float bias=pixel*(.38f+.2f/(.12f-plane/q.z));
        // On a tilted receiver a neighbouring shadow texel may lie on the
        // receiver itself. Intersect that ray with the local tangent plane.
        auto probe=[&](float dx,float dy) {
            int i=(int)(uv.x+dx+.5f),j=(int)(uv.y+dy+.5f);
            if(i<0 || i>=l.w || j<0 || j>=l.h) return -1.f;
            float slope=(i-uv.x)*a.x-(j-uv.y)*a.y;
            float denominator=plane+pixel*slope;
            if(denominator>.25f*plane) return -1.f;
            float d=q.z*plane/denominator-emitter.shadow.depth[j*l.w+i]-bias;
            return d;
        };
        float spread=std::min(44.f,.45f*emitter.radius/pixel),hits=0,depth=0;
        for(int i=0;i<7;++i) {
            float k=i==0 ? 0 : spread;
            float gap=probe(k*taps[i].x,k*taps[i].y);
            if(gap>0) { ++hits;depth+=gap; }
        }
        float disk=1.12f;
        if(hits>0) {
            float gap=depth/hits;
            disk+=std::min(58.f,emitter.radius*gap/(pixel*std::max(l.nearPlane,q.z-gap)));
        }
        float rot=2*pi*noise((int)uv.x,(int)uv.y);
        int count=quality ? 24 : 8;
        float r=disk*std::sqrt(24.f/count),c=r*std::cos(rot),s=r*std::sin(rot);
        float total=0;
        for(int i=0;i<count;++i) {
            auto u=taps[i];
            total+=sat(.5f-probe(c*u.x-s*u.y,s*u.x+c*u.y)/l.pitch/q.z);
        }
        float t=sat(edge/(l.w*.16f));
        return (total/count)*t*t*(3-2*t);
    }

    // A small depth- and normal-aware reconstruction for the sparse light
    // samples. Work in linear light. The raw colour image is never blurred.
    void prepareLight(int quality,int samples) {
        const Lens& cam=view.cam;
        irradiance.resize(view.depth.size());
        scratch.resize(view.depth.size());
        for(int y=0;y<cam.h;++y) for(int x=0;x<cam.w;++x) {
            int i=y*cam.w+x;
            const Hit& hit=view.hits[i];
            if(hit.shape<0) { irradiance[i]={}; continue; }
            float d=view.depth[i];
            V p=cam.at(x,y,d),n=hit.normal;
            if(dot(n,cam.parallel ? cam.axes.z : p-cam.axes.origin)>0) n=n*(-1);
            float nl=dot(n,direction);
            irradiance[i]={nl>0 ? visibility(p,n,nl,quality) : 0,
                           areaVisibility(p,n,quality),occlusion(x,y,p,n,d,quality)};
        }
        auto smooth=[&](bool horizontal,int stride) {
            for(int y=0;y<cam.h;++y) for(int x=0;x<cam.w;++x) {
                int i=y*cam.w+x;
                const Hit& hit=view.hits[i];
                if(hit.shape<0) { scratch[i]={};continue; }
                float d=view.depth[i];
                float radius=2.4f*stride*cam.pitch*(cam.parallel ? 1.f : d);
                V sum=irradiance[i]*6;
                float weight=6;
                for(int j=-2;j<=2;++j) {
                    if(!j) continue;
                    int u=x+(horizontal ? j*stride : 0), v=y+(horizontal ? 0 : j*stride);
                    if(u<0 || v<0 || u>=cam.w || v>=cam.h) continue;
                    int k=v*cam.w+u;
                    if(view.hits[k].shape!=hit.shape) continue;
                    float s=dot(hit.normal,view.hits[k].normal);
                    float z=(d-view.depth[k])/radius;
                    float w=(std::abs(j)==1 ? 4.f : 1.f)*sat((s-.78f)*5.f)/(1+z*z);
                    sum=sum+irradiance[k]*w;
                    weight+=w;
                }
                scratch[i]=sum*(1/weight);
            }
            scratch.swap(irradiance);
        };
        smooth(true,1);smooth(false,1);
        if(quality) { smooth(true,2*samples);smooth(false,2*samples); }
    }

    // Incident light from a visible secondary hit. Bound the path here.
    // Evaluate both light sources using the very same rigid shadow maps.
    V indirectHit(int index,V p,V n) const {
        const Material& m=shapes[index].material;
        V diffuse=mix(ground,sky,.5f+.5f*n.z);
        float nl=sat(dot(n,direction));
        if(nl>0) diffuse=diffuse+sun*(nl*visibility(p,n,nl,0));
        if(emitter.radius>0) {
            V axis=emitter.pose.origin-p;
            float attenuation=1/(dot(axis,axis)+sq(emitter.radius));
            axis=unit(axis);
            float power=sat(dot(n,axis))*sat(-dot(axis,emitter.pose.z));
            if(power>0) diffuse=diffuse+emitter.flux*(power*attenuation*areaVisibility(p,n,0));
        }
        // Use the average albedo of the patch at the secondary interaction.
        // Fine surface texture remains in the camera-facing material.
        return m.base*(diffuse*(1-m.metal)+V{1,1,1}*m.luminous);
    }

    V shadePixel(int x,int y,int quality) const {
        const Lens& cam=view.cam;
        int k=y*cam.w+x;
        auto hit=view.hits[k];
        if(hit.shape<0) return mix(sky,ground,(y+.5f)/cam.h);
        const Material& m=shapes[hit.shape].material;
        const Pose& model=poses[hit.shape];
        float z=view.depth[k];
        V p=cam.at(x,y,z);
        V n=hit.normal;
        V v=cam.parallel ? cam.axes.z*(-1) : unit(cam.axes.origin-p);
        if(dot(n,v)<0) n=n*(-1);
        float nl=sat(dot(n,direction)),nv=sat(dot(n,v));
        float ao=emitter.radius>0 ? irradiance[k].z : occlusion(x,y,p,n,z,quality);
        float vis=emitter.radius>0 ? irradiance[k].x : (nl>0 ? visibility(p,n,nl,quality) : 0);
        V base=m.base*finish(m,model.local(p-model.origin));
        V ambient=mix(ground,sky,.5f+.5f*n.z)*ao;
        V light=sun*(vis*nl);
        V diffuse=base*(ambient+light)*(1-m.metal);
        V half=unit(direction+v);
        float nh=sat(dot(n,half)),vh=sat(dot(v,half));
        V f0=mix({.032f,.032f,.032f},base,m.metal);
        V white={1,1,1};
        float a2=sq(sq(m.roughness))+.0015f;
        float distribution=a2/sq(1+(a2-1)*nh*nh);
        float g=.125f*sq(m.roughness+1);
        float shadow=1/(4*(nv*(1-g)+g)*(nl*(1-g)+g));
        V fresnel=mix(f0,white,sq(sq(1-vh))*(1-vh));
        V reflected=n*(2*nv)-v;
        float rim=sq(sq(1-nv))*(1-nv);
        V gloss=mix(f0,white,rim*(1-m.roughness));
        V fill=mix(ground,sky,sat(.5f+.5f*reflected.z));
        // Broad reflected softboxes. Narrower highlights on polished surfaces.
        float spread=.016f+.24f*sq(m.roughness);
        float a=std::max(0.f,1-dot(reflected,{-0.8427f,-.2408f,.4815f}));
        float b=std::max(0.f,1-dot(reflected,{.712f,.606f,.354f}));
        float lobes=1.8f*sq(spread/(spread+a))+.92f*sq(spread/(spread+b));
        V incoming=fill+white*lobes;
        if(bounce.active) {
            const auto secondary=bounce.sample(p,n,hit.shape);
            // Intercept part of the distant ambient field instead of adding
            // the entire near return on top of the distant illumination.
            ambient=ambient*(1-secondary.cover)+secondary.indirect;
            diffuse=base*(ambient+light)*(1-m.metal);
            incoming=incoming*(1-secondary.gloss)+secondary.reflected;
        }
        V environment=incoming*gloss*((1-.53f*m.roughness)*ao);
        V colour=diffuse+environment+light*fresnel*(distribution*shadow)+base*m.luminous;
        if(emitter.radius>0 && irradiance[k].y>0) {
            V diff=emitter.pose.origin-p;
            float distance2=dot(diff,diff);
            V axis=unit(diff);
            float facing=sat(-dot(axis,emitter.pose.z));
            float cosI=sat(dot(n,axis));
            float attenuation=1/(distance2+sq(emitter.radius));
            V power=emitter.flux*(cosI*facing*attenuation*irradiance[k].y);
            V bisect=unit(axis+v);
            float nh2=sat(dot(n,bisect)),vh2=sat(dot(v,bisect));
            // Approximate the finite emitter by broadening the specular lobe
            // according to its subtended angle, not by clipping highlights.
            float alpha=std::min(1.f,a2+sq(emitter.radius)*attenuation*.25f);
            float ndf=alpha/sq(1+(alpha-1)*sq(nh2));
            float mask=1/(4*(nv*(1-g)+g)*(cosI*(1-g)+g));
            V fr=mix(f0,white,sq(sq(1-vh2))*(1-vh2));
            colour=colour+power*(base*(1-m.metal)+fr*(mask*ndf));
        }
        if(coating.active && shapes[hit.shape].body==coating.body &&
           dot(n,coating.normal)>.9999f && std::abs(dot(p-coating.centre,coating.normal))<.00005f)
            colour=coating.sample(colour,p,nv);
        return colour;
    }

    // Compute secondary colour once at the chief ray, before the primary
    // pupil integration. Keep the plane projection continuous across taps.
    bool reflectScene(Lens camera,const Pose& receiver,int quality) {
        if(!coating.start(camera,receiver,view,quality)) return true;
        for(int i=0;i<(int)shapes.size();++i)
            if(!view.render<false>(shapes[i],poses[i],i)) return false;
        if(emitter.radius>0) prepareLight(quality,1);
        coating.distance=view.depth;
        if(coating.mip.empty()) coating.mip.emplace_back();
        auto& image=coating.mip.front();
        image.reset(view.cam.w,view.cam.h);
        for(int j=0;j<image.h;++j) for(int i=0;i<image.w;++i)
            image.rgb[j*image.w+i]=shadePixel(i,j,quality);
        coating.reduce();
        return true;
    }

    static unsigned char encode(float value) {
        if(!(value>0)) return 0;
        // Keep mid tones linear, compress only the shoulder of the response.
        if(value>.66f) value=1-.1156f/(value-.32f);
        return static_cast<unsigned char>(255*std::sqrt(value)+.5f);
    }

    // Integrate radiance across the entrance pupil. Translate the viewpoint
    // WITHOUT toe-in, and shift the frustum to hold the focal plane fixed.
    // Pairs of opposite taps preserve the chief ray. Visibility and specular
    // reflections are recomputed per tap; the light buffers are shared.
    static Lens pupil(Lens lens,int i,int count,int quality) {
        if(count==1) return lens;
        int k=i/2;
        float angle=.39269908f+2.39996323f*k;
        float radius=lens.diameter*.5f*std::sqrt((2*k+1.f)/count);
        if(i%2) radius=-radius;
        float x=radius*std::cos(angle),y=radius*std::sin(angle);
        lens.axes.origin=lens.axes.origin+lens.axes.x*x+lens.axes.y*y;
        lens.shiftX=x/(lens.focus*lens.pitch);
        lens.shiftY=y/(lens.focus*lens.pitch);
        if(quality==2) {
            // Interleave subpixel coverage with aperture sampling. Each
            // opposite pair also has zero mean offset on the pixel.
            float j=i%2 ? -.25f : .25f;
            lens.shiftX+=k%2 ? -j : j;
            lens.shiftY+=k%4<2 ? j : -j;
        }
        return lens;
    }

    template<class Transform>
    std::string render(Lens camera,int quality,Transform current) {
        if(shapes.empty() || quality<0 || quality>2 || camera.w<1 || camera.h<1) return {};
        int w=camera.w,h=camera.h;
        int count=camera.diameter>0 ? (quality==2 ? 12 : quality==1 ? 6 : 4) : 1;
        int samples=quality==2 && count==1 ? 2 : 1;
        if(quality==2 && w>1048576/h) return {};
        if(camera.sensor.mosaic && (w<2 || h<2)) return {};
        if(samples>1) {
            camera.w*=2;camera.h*=2;camera.pitch*=.5f;
        }
        Lens map;
        int res=quality==0 ? 320 : (quality==1 ? 768 : 1200);
        V up=std::abs(direction.z)<.99f ? V{0,0,1} : V{0,1,0};
        if(!map.setup(res,res,2*radius,true) || !map.axes.look(centre+direction*(2*radius),centre,up)) return {};
        shade.start(map,true);
        if(emitter.radius>0 && !emitter.start(std::max(res,512))) return {};
        for(int i=0;i<(int)shapes.size();++i) {
            auto& shape=shapes[i];
            Pose t;
            if(!current(shape.body,t)) return {};
            Pose world=t.transform(shape.anchor);
            if(!bounded(world.origin,-20000,20000)) return {};
            poses[i]=world;
            if(emitter.radius>0 && !emitter.shadow.render<true>(shape,world,i)) return {};
            if(!shade.render<true>(shape,world,i)) return {};
        }
        bounce.active=false;
        if(coating.body>=0) {
            Pose receiver;
            if(!current(coating.body,receiver) || !reflectScene(camera,receiver,quality)) return {};
        }
        if(bounce.radius>0 && !bounce.gather(camera,quality,shapes,poses,
                [&](int i,V p,V n) { return indirectHit(i,p,n); })) return {};
        std::string data(3*w*h,0);
        std::vector<V> integral;
        if(count>1 || camera.sensor.active) integral.resize(w*h);
        for(int a=0;a<count;++a) {
            view.start(pupil(camera,a,count,quality),false);
            view.hits.assign(view.depth.size(),Hit{});
            for(int i=0;i<(int)shapes.size();++i)
                if(!view.render<false>(shapes[i],poses[i],i)) return {};
            if(emitter.radius>0) prepareLight(quality,samples);
            for(int j=0;j<h;++j) for(int i=0;i<w;++i) {
                V c;
                if(samples==1) c=shadePixel(i,j,quality);
                else {
                    for(int y=2*j;y<=2*j+1;++y) for(int x=2*i;x<=2*i+1;++x)
                        c=c+shadePixel(x,y,quality)*.25f;
                }
                int pixel=j*w+i;
                if(count>1) {
                    integral[pixel]=integral[pixel]+c;
                    if(a+1<count) continue;
                    c=integral[pixel]*(1.f/count);
                }
                if(camera.falloff>0) {
                    float r2=(sq(i+.5f-w*.5f)+sq(j+.5f-h*.5f))*sq(camera.pitch*samples);
                    c=c*mix(1.f,1.f/sq(1+r2),camera.falloff);
                }
                c=c*camera.exposure;
                if(camera.sensor.active) {
                    integral[pixel]=c;
                    continue;
                }
                int k=3*pixel;
                data[k]=encode(c.x); data[k+1]=encode(c.y); data[k+2]=encode(c.z);
            }
        }
        if(camera.sensor.active) camera.sensor.readout(integral,w,h,data,encode);
        return data;
    }
};
}} // namespace ParaEngine::Optics
