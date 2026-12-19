// Included from OpticalScene.h inside ParaEngine::Optics.
// One extra surface interaction in world space, including off-camera surfaces.
// Local triangle trees are immutable. Moving a body only rebuilds the top level.
struct Bounce {
    struct Ray {
        V p, d, inv;
        static float reciprocal(float a) {
            return std::abs(a)<1.e-20f ? std::copysign(1.e20f,a) : 1.f/a;
        }
        Ray(V origin,V direction) : p(origin),d(direction),
            inv{reciprocal(d.x),reciprocal(d.y),reciprocal(d.z)} {}
    };

    struct Box {
        V lo{1.e30f,1.e30f,1.e30f}, hi{-1.e30f,-1.e30f,-1.e30f};
        void include(V v) {
            lo={std::min(lo.x,v.x),std::min(lo.y,v.y),std::min(lo.z,v.z)};
            hi={std::max(hi.x,v.x),std::max(hi.y,v.y),std::max(hi.z,v.z)};
        }
        Box world(const Pose& t) const {
            Box result;
            for(int i=0;i<8;++i)
                result.include(t.point({i&1 ? hi.x : lo.x,i&2 ? hi.y : lo.y,i&4 ? hi.z : lo.z}));
            return result;
        }
        float centre(int axis) const {
            V v=hi+lo;
            return axis==0 ? v.x : axis==1 ? v.y : v.z;
        }
        bool overlaps(const Ray& ray,float farT) const {
            V a=(lo-ray.p)*ray.inv,b=(hi-ray.p)*ray.inv;
            float start=std::max(std::min(a.x,b.x),std::max(std::min(a.y,b.y),std::min(a.z,b.z)));
            float end=std::min(std::max(a.x,b.x),std::min(std::max(a.y,b.y),std::max(a.z,b.z)));
            return start<=std::min(farT,end) && end>=0;
        }
    };

    // Nodes are stored in preorder. A missed node skips all its descendants
    // in one jump. A ray needs no stack and allocates no temporary memory.
    struct Tree {
        struct Node {
            Box box;
            int first=0,last=0,skip=0;
        };
        std::vector<int> indices;
        std::vector<Node> nodes;
        void split(int start,int end,int capacity,const std::vector<Box>& boxes) {
            int k=(int)nodes.size();
            nodes.emplace_back();
            Box bb;
            for(int i=start;i<end;++i) {
                const Box& a=boxes[indices[i]];
                bb.include(a.lo);
                bb.include(a.hi);
            }
            nodes[k].box=bb;
            if(end-start<=capacity) {
                nodes[k].first=start;
                nodes[k].last=end;
            } else {
                V span=bb.hi-bb.lo;
                int axis=span.x>=span.y ? (span.x>=span.z ? 0 : 2) : (span.y>=span.z ? 1 : 2);
                int mid=(start+end)/2;
                std::nth_element(indices.begin()+start,indices.begin()+mid,indices.begin()+end,
                    [&](int i,int j) {
                        float a=boxes[i].centre(axis),b=boxes[j].centre(axis);
                        return a<b || (a==b && i<j);
                    });
                split(start,mid,capacity,boxes);
                split(mid,end,capacity,boxes);
            }
            nodes[k].skip=(int)nodes.size();
        }
        void build(const std::vector<Box>& boxes,int capacity) {
            nodes.clear();
            indices.resize(boxes.size());
            for(int i=0;i<(int)boxes.size();++i) indices[i]=i;
            split(0,(int)boxes.size(),capacity,boxes);
        }
        template<class Visit>
        void walk(const Ray& ray,float& farT,uint64_t& budget,Visit visit) const {
            int k=0;
            while(k<(int)nodes.size()) {
                if(!budget) return;
                --budget;
                const Node& node=nodes[k];
                if(!node.box.overlaps(ray,farT)) { k=node.skip; continue; }
                for(int j=node.first;j<node.last;++j) visit(indices[j]);
                ++k;
            }
        }
    };

    struct Return {
        V indirect,reflected;
        float cover=0,gloss=0;
        void add(const Return& other,float weight) {
            indirect=indirect+other.indirect*weight;
            reflected=reflected+other.reflected*weight;
            cover+=other.cover*weight;
            gloss+=other.gloss*weight;
        }
        void divide(float total) {
            float f=1/total;
            indirect=indirect*f;
            reflected=reflected*f;
            cover=sat(cover*f);
            gloss=sat(gloss*f);
        }
    };

    std::vector<Tree> local;
    Tree top;
    Buffer guide;
    std::vector<Return> signal,scratch;
    float radius=0,diffuse=0,gloss=0;
    uint64_t budget=0;
    bool active=false;

    bool setup(std::istream& s) {
        return !radius && (s>>radius>>diffuse>>gloss) &&
            radius>=.001f && radius<=100.f && diffuse>=0 && diffuse<=1 &&
            gloss>=0 && gloss<=1 && (diffuse>0 || gloss>0);
    }

    void build(const std::vector<Solid>& shapes,const std::vector<Pose>& poses) {
        std::vector<Box> boxes;
        if(local.empty()) {
            local.resize(shapes.size());
            for(size_t i=0;i<shapes.size();++i) {
                const auto& shape=shapes[i];
                boxes.clear();
                for(auto f:shape.indices) {
                    Box box;
                    box.include(shape.mesh[f.a].p);
                    box.include(shape.mesh[f.b].p);
                    box.include(shape.mesh[f.c].p);
                    boxes.push_back(box);
                }
                local[i].build(boxes,6);
            }
        }
        boxes.resize(shapes.size());
        for(size_t i=0;i<shapes.size();++i) boxes[i]=local[i].nodes.front().box.world(poses[i]);
        top.build(boxes,2);
    }

    // Intersect the same triangles and interpolate the same normals as the
    // primary camera. All supported primitives are convex, so the outward
    // ray can exclude the solid that emitted it.
    Hit nearest(const Ray& world,int sender,const std::vector<Solid>& shapes,
                const std::vector<Pose>& poses,float& distance) {
        Hit found;
        top.walk(world,distance,budget,[&](int index) {
            if(index==sender) return;
            const Solid& s=shapes[index];
            const Pose& t=poses[index];
            Ray r(t.local(world.p-t.origin),t.local(world.d));
            local[index].walk(r,distance,budget,[&](int i) {
                auto f=s.indices[i];
                const Vertex& v=s.mesh[f.a];
                const Vertex& a=s.mesh[f.b];
                const Vertex& b=s.mesh[f.c];
                V e=a.p-v.p,h=b.p-v.p,q=cross(r.d,h);
                float det=dot(e,q);
                if(std::abs(det)<1.e-20f) return;
                V d=r.p-v.p;
                float u=dot(d,q)/det;
                if(u<0 || u>1) return;
                V k=cross(d,e);
                float w=dot(r.d,k)/det;
                if(w<0 || u+w>1) return;
                float length=dot(h,k)/det;
                if(length<=1.e-6f || length>=distance) return;
                distance=length;
                found.shape=index;
                V n=t.dir(unit(v.n*(1-u-w)+a.n*u+b.n*w));
                found.normal=dot(n,world.d)>0 ? n*(-1) : n;
            });
        });
        return found;
    }

    static V tangent(V axis) {
        return unit(cross(axis,std::abs(axis.z)<.9f ? V{0,0,1} : V{0,1,0}));
    }

    // All finite-aperture samples use the same world-space light field.
    // Filter only the secondary signal, never the primary image or albedo.
    void smooth(bool horizontal,int step) {
        auto& cam=guide.cam;
        for(int y=0;y<cam.h;++y) for(int x=0;x<cam.w;++x) {
            int k=y*cam.w+x;
            const auto& hit=guide.hits[k];
            if(hit.shape<0) { scratch[k]={};continue; }
            Return total;
            total.add(signal[k],6);
            float mass=6;
            float width=step*cam.pitch*(cam.parallel ? 1.f : guide.depth[k])*2.5f;
            for(int j=-2;j<=2;++j) {
                if(!j) continue;
                int i=x+(horizontal ? j*step : 0),r=y+(horizontal ? 0 : j*step);
                if(i<0 || i>=cam.w || r<0 || r>=cam.h) continue;
                int m=r*cam.w+i;
                const auto& other=guide.hits[m];
                if(other.shape!=hit.shape) continue;
                float weight=(std::abs(j)==1 ? 4.f : 1.f)*sat((dot(hit.normal,other.normal)-.86f)*10.f);
                weight/=1+sq((guide.depth[m]-guide.depth[k])/width);
                total.add(signal[m],weight);
                mass+=weight;
            }
            total.divide(mass);
            scratch[k]=total;
        }
        signal.swap(scratch);
    }

    template<class Lighting>
    bool gather(Lens camera,int quality,const std::vector<Solid>& shapes,const std::vector<Pose>& poses,
                Lighting radiance) {
        build(shapes,poses);
        // Keep the field bounded even for a large film exposure.
        int limit=quality==0 ? 160 : quality==1 ? 288 : 432;
        float scale=std::min(1.f,float(limit)/std::max(camera.w,camera.h));
        camera.w=std::max(1,(int)(camera.w*scale+.5f));
        camera.h=std::max(1,(int)(camera.h*scale+.5f));
        camera.pitch/=scale;
        camera.shiftX*=scale;camera.shiftY*=scale;
        guide.start(camera,false);
        guide.hits.assign(guide.depth.size(),Hit{});
        for(int i=0;i<(int)shapes.size();++i)
            if(!guide.render<false>(shapes[i],poses[i],i)) return false;
        size_t size=guide.hits.size();
        signal.assign(size,Return{});
        scratch.resize(size);
        int samples=quality==0 ? 4 : quality==1 ? 8 : 16;
        budget=16000000ull+uint64_t(size)*samples*384;
        for(int y=0;y<camera.h;++y) for(int x=0;x<camera.w;++x) {
            int k=y*camera.w+x;
            const Hit& h=guide.hits[k];
            if(h.shape<0) continue;
            V p=camera.at(x,y,guide.depth[k]);
            V v=camera.parallel ? camera.axes.z*(-1) : unit(camera.axes.origin-p);
            V n=dot(h.normal,v)<0 ? h.normal*(-1) : h.normal;
            V start=p+n*std::min(.00002f,radius*.0005f);
            float roughness=shapes[h.shape].material.roughness;
            float jitter=2*pi*noise(x,y);
            auto trace=[&](V axis,int count,bool spec) {
                V a=tangent(axis),b=cross(axis,a);
                for(int i=0;i<count;++i) {
                    float t=(i+.5f)/count,angle=jitter+2.39996323f*i;
                    V disk=a*std::cos(angle)+b*std::sin(angle);
                    V d;
                    if(spec) {
                        // Sample a rough reflection cone about the mirror ray.
                        d=unit(axis+disk*(sq(roughness)*std::sqrt(t/(1-t))));
                        if(dot(d,n)<=0) continue;
                    } else {
                        // Cosine-weighted hemispherical sampling.
                        d=n*std::sqrt(1-t)+disk*std::sqrt(t);
                    }
                    float length=radius;
                    Hit other=nearest(Ray(start,d),h.shape,shapes,poses,length);
                    if(other.shape<0) continue;
                    float w=sq(sat(1-sq(length/radius)))/count;
                    V light=radiance(other.shape,start+d*length,other.normal);
                    auto& dest=signal[k];
                    if(spec) {
                        dest.reflected=dest.reflected+light*(w*gloss);
                        dest.gloss+=w*gloss;
                    } else {
                        dest.indirect=dest.indirect+light*(w*diffuse);
                        dest.cover+=w*diffuse;
                    }
                }
            };
            if(diffuse>0) trace(n,samples,false);
            if(gloss>0) trace(n*(2*dot(n,v))-v,samples/2,true);
            if(!budget) return false;
        }
        for(int i=1;i<=2;i*=2) { smooth(true,i);smooth(false,i); }
        active=true;
        return true;
    }

    // Reproject surface points after lens displacement. Reject thin
    // foreground occluders and surfaces around sharp corners.
    Return sample(V p,V n,int shape) const {
        const Lens& lens=guide.cam;
        V q=lens.axes.local(p-lens.axes.origin);
        if(q.z<lens.nearPlane) return {};
        V uv=lens.project(q);
        if(!(uv.x>-1 && uv.y>-1 && uv.x<lens.w && uv.y<lens.h)) return {};
        int x=(int)std::floor(uv.x),y=(int)std::floor(uv.y);
        float width=lens.pitch*(lens.parallel ? 1.f : q.z)*2.5f;
        Return total;
        float mass=0;
        for(int j=0;j<2;++j) for(int i=0;i<2;++i) {
            int u=x+i,v=y+j;
            if(u<0 || v<0 || u>=lens.w || v>=lens.h) continue;
            int k=v*lens.w+u;
            const auto& hit=guide.hits[k];
            if(shape!=hit.shape) continue;
            float w=(1-std::abs(uv.x-u))*(1-std::abs(uv.y-v));
            w*=sat(10.f*(std::abs(dot(hit.normal,n))-.8f))/(1+sq((guide.depth[k]-q.z)/width));
            total.add(signal[k],w);
            mass+=w;
        }
        total.divide(std::max(.5f,mass));
        return total;
    }
};
