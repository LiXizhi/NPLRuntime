// WebGL 2 counterpart to scene3d.fx and the Film 9 composite stages.
// Positions and lighting stay in scene units until the view-space passes.
export const vertex = `
in vec4 base, surface, coat;
out vec3 world, n;
flat out vec4 albedo, finish, layer;
void main(){
    world=(instanceMatrix*vec4(position,1.)).xyz;
    mat3 m=mat3(instanceMatrix);
    n=m*(normal/vec3(dot(m[0],m[0]),dot(m[1],m[1]),dot(m[2],m[2])));
    albedo=base; finish=surface; layer=coat;
    gl_Position=projectionMatrix*viewMatrix*vec4(world,1.);
}`;

const common = `
uniform vec3 sunDir;
uniform mat4 lightVP;
uniform sampler2D shadowTex;
float sat(float a){return clamp(a,0.,1.);}
vec2 disk(int i, float total){
    float a=2.39996323*float(i);
    return vec2(cos(a),sin(a))*sqrt((float(i)+.5)/total);
}
vec3 shadowCoord(vec3 p){return (lightVP*vec4(p,1.)).xyz*.5+.5;}
`;
export const physical = common + `
in vec3 world,n;
flat in vec4 albedo,finish,layer;
layout(location=0) out vec4 hdr;
layout(location=1) out vec4 geom;
uniform vec3 sky,ground,colors[4];
uniform vec4 lamps[4];
float lobe(float nh,float rough){
    float a=max(.035,rough*rough),a2=a*a;
    float d=nh*nh*(a2-1.)+1.;
    return a2/max(.00001,3.141593*d*d);
}
vec3 light(vec3 N, vec3 V, vec3 L, vec3 f0){
    vec3 H=normalize(L+V);
    float nl=dot(N,L),nv=max(.06,sat(dot(N,V))),nh=sat(dot(N,H));
    float k=(albedo.a+1.)*(albedo.a+1.)*.125;
    float visibility=.25*sat(nl)/(mix(sat(nl),1.,k)*mix(nv,1.,k));
    float g=1.-sat(dot(V,H)), f=g*g*g*g*g;
    vec3 spec=mix(f0,vec3(1.),f)*lobe(nh,albedo.a)+layer.x*(.04+.96*f)*lobe(nh,layer.y);
    float wrap=.05+layer.z*.48;
    return albedo.rgb*(1.-finish.a)*sat((nl+wrap)/(1.+wrap))+min(vec3(5.),spec*visibility);
}
float shadow(vec3 N){
    float nl=sat(dot(N,sunDir));
    vec3 s=shadowCoord(world+N*((.18+.35*sqrt(1.-nl*nl))*30./2048.));
    float receiver=s.z;
    s.z-=mix(.0011,.00032,nl);
    const vec2 taps[8]=vec2[8](vec2(0.),vec2(.433,.25),vec2(-.433,.25),vec2(0.,-.5),
        vec2(.9659,.2588),vec2(-.2588,.9659),vec2(-.9659,-.2588),vec2(.2588,-.9659));
    float angle=6.2831853*fract(52.9829189*fract(dot(floor(s.xy*2048.),vec2(.06711056,.00583715))));
    vec2 axis=vec2(cos(angle),sin(angle));
    mat2 rot=mat2(axis,vec2(-axis.y,axis.x));
    float blockers=0.,depth=0.;
    for(int i=0;i<8;i++){
        float z=texture(shadowTex,s.xy+rot*taps[i]*(5.95/2048.)).r;
        if(z<s.z){blockers++;depth+=z;}
    }
    if(blockers==0.)return 1.;
    float radius=mix(.82,5.2,smoothstep(0.,.06,receiver-depth/blockers));
    float lit=0.;
    for(int i=0;i<16;i++)
        lit+=step(s.z,texture(shadowTex,s.xy+rot*disk(i,16.)*(radius/2048.)).r);
    return lit/16.;
}
void main(){
    vec3 N=normalize(n),V=normalize(cameraPosition-world);
    vec3 fill=mix(ground,sky,N.y*.5+.5);
    vec3 env=mix(ground,sky,smoothstep(-.28,.26,reflect(-V,N).y));
    vec3 f0=mix(vec3(.04),albedo.rgb,finish.a);
    float edge=1.-sat(dot(N,V));edge*=edge;
    float rim=edge*edge;
    vec3 ambient=albedo.rgb*(1.-finish.a)*fill;
    ambient+=env*(mix(f0,vec3(1.),rim)*(1.-.85*albedo.a)+layer.x*(.04+.48*rim)*(1.-layer.y));
    ambient+=sqrt(albedo.rgb)*layer.z*edge*fill;
    vec3 sun=light(N,V,sunDir,f0)*vec3(1.12,1.01,.92);
    vec3 total=ambient+finish.rgb+sun;
    for(int i=0;i<4;i++){
        vec3 d=lamps[i].xyz-world;
        float dist=length(d),fade=sat(1.-dist*lamps[i].w);
        if(fade>0.)total+=light(N,V,d/max(.0001,dist),f0)*colors[i]*fade*fade;
    }
    const vec3 weights=vec3(.2126,.7152,.0722);
    float fraction=dot(sun,weights)/max(.0001,dot(total,weights));
    if(fraction>0.)total*=mix(1.,shadow(N),fraction);
    hdr=vec4(min(total,vec3(8.)),-(viewMatrix*vec4(world,1.)).z);
    geom=vec4(mat3(viewMatrix)*N,round(layer.w*31.)*8.+round(albedo.a*7.));
}`;
export const screen=`
out vec2 tc;
void main(){tc=uv;gl_Position=vec4(position.xy,0.,1.);}`;
const post=common+`
in vec2 tc;
out vec4 result;
uniform vec2 frameSize;
uniform sampler2D radiance,normals,lighting,scatter,resolved,glow,low;
uniform mat4 invView;
const vec2 frustum=vec2(1786./782.,1.)*tan(.415);
vec3 pos(vec2 uv,float z){return vec3((uv*2.-1.)*frustum,-1.)*z;}
float edge(vec2 uv){return max(abs(uv.x-.5),abs(uv.y-.5));}
`;
export const occlusion=post+`
void main(){
    vec4 c=texture(radiance,tc);
    vec3 n=texture(normals,tc).xyz,p=pos(tc,c.a);
    vec2 radius=min(.039,.42/(c.a*frustum.y))*vec2(782./1786.,1.);
    float ao=0.;
    for(int i=0;i<12;i++){
        vec2 uv=tc+radius*disk(i,12.);
        vec3 d=pos(uv,texture(radiance,uv).a)-p;
        float dd=dot(d,d), bias=max(.012,c.a*.0015);
        if(dd>bias*bias&&edge(uv)<.5)
            ao+=sat(dot(n,d)*inversesqrt(dd)-.10)*sat(1.-dd/1.44);
    }
    result=vec4(c.rgb*sat(1.-1.92*ao/12.),c.a);
}`;
export const volume=post+`
void main(){
    vec3 dir=mat3(invView)*pos(tc,texture(radiance,tc).a);
    vec3 start=shadowCoord(invView[3].xyz),ray=mat3(lightVP)*dir*.5;
    float lit=0.;
    for(int i=0;i<16;i++){
        float t=(float(i)+.5)/16.;
        vec3 s=start+ray*t;
        lit+=step(s.z-.0006,texture(shadowTex,s.xy).r)*exp(-t*1.25);
    }
    float phase=.08+.92*pow(max(dot(normalize(dir),sunDir),0.),6.);
    result=vec4(vec3(1.,.9,.8)*lit/16.*(1.-exp(-length(dir)*.036))*phase*.26,texture(radiance,tc).a);
}`;
const trace=post+`
vec3 bounce(vec2 uv,vec3 p,vec3 n){
    vec3 sum=vec3(0.);
    for(int i=0;i<16;i++){
        vec2 at=uv+disk(i,16.)*.85/(-p.z*frustum);
        if(edge(at)>.5)continue;
        vec4 sampleLight=texture(lighting,at);
        vec3 d=pos(at,sampleLight.a)-p;
        float dd=dot(d,d);
        if(dd<.0004||dd>4.)continue;
        d*=inversesqrt(dd);
        float r=sat(dot(n,d));
        if(r<=.001)continue;
        float w=r*sat(-dot(d,texture(normals,at).xyz));
        sum+=min(sampleLight.rgb,vec3(3.))*w*(1.-smoothstep(.41,.5,edge(at)))*(1.-dd*.25)/(1.+dd*.35);
    }
    return sum*.2;
}
vec2 project(vec3 p){return .5-.5*p.xy/(p.z*frustum);}
vec3 reflection(vec3 p,vec3 n,vec3 c,float strength,float rough){
    vec3 dir=reflect(normalize(p),n);
    float stride=.1;
    vec3 q=p;
    for(int i=0;i<64;i++){
        vec3 last=q;
        q+=dir*stride;
        vec2 uv=project(q);
        if(q.z>=-.02||edge(uv)>.5)break;
        float gap=-q.z-texture(lighting,uv).a;
        if(gap>0.&&gap<stride+.30){
            for(int j=0;j<7;j++){
                vec3 m=(last+q)*.5;
                if(-m.z>texture(lighting,project(m)).a)q=m;else last=m;
            }
            uv=project(q);
            if(-q.z-texture(lighting,uv).a>max(.30,-q.z*.01)){stride*=1.14;continue;}
            vec2 r=rough*rough*.018*frameSize.y/frameSize;
            vec2 a=r*vec2(.92,.38),b=r*vec2(-.38,.92);
            vec3 color=texture(lighting,uv).rgb*.2;
            color+=.2*(texture(lighting,uv+a).rgb+texture(lighting,uv-a).rgb+
                        texture(lighting,uv+b).rgb+texture(lighting,uv-b).rgb);
            float f=1.-sat(dot(n,-normalize(p)));
            return mix(c,color,strength*(1.-rough*rough)*mix(.38,1.,f*f*f)*(1.-smoothstep(.38,.5,edge(uv))));
        }
        stride*=1.14;
    }
    return c;
}
bool broad(float s,float r){return s>0.&&s<.25&&r>=.4;}
`;
export const gather=trace+`
void main(){
    vec2 uv=(floor(tc*frameSize)+.5)/frameSize;
    vec4 c=texture(lighting,uv),g=texture(normals,uv);
    vec3 p=pos(uv,c.a);
    float s=floor(g.a/8.)/31.,r=mod(g.a,8.)/7.;
    vec3 light=bounce(uv,p,g.xyz);
    if(broad(s,r)){
        vec3 lit=c.rgb+light*sqrt(clamp(c.rgb+.045,0.,1.));
        result=vec4(reflection(p,g.xyz,lit,s,r)-c.rgb,-c.a);
    }else result=vec4(light,c.a);
}`;
export const indirect=trace+`
void main(){
    vec4 c=texture(lighting,tc),g=texture(normals,tc);
    vec3 p=pos(tc,c.a);
    float s=floor(g.a/8.)/31.,r=mod(g.a,8.)/7.;
    bool combine=broad(s,r);
    float z=combine?-c.a:c.a;
    vec2 grid=tc*frameSize*.5-.5,f=fract(grid);
    vec4 sum=vec4(0.);
    for(int i=0;i<4;i++){
        vec2 side=vec2(i%2,i/2);
        vec4 tap=texture(low,(floor(grid)+side+.5)*2./frameSize);
        vec2 w=mix(1.-f,f,side);
        sum+=vec4(tap.rgb,1.)*w.x*w.y*sat(1.-abs(tap.a-z)/max(.045,c.a*.009));
    }
    vec3 b=sum.a>.01?sum.rgb/sum.a:bounce(tc,p,g.xyz);
    if(combine&&sum.a>.01)c.rgb+=b;
    else{
        c.rgb+=b*sqrt(clamp(c.rgb+.045,0.,1.));
        if(s>0.)c.rgb=reflection(p,g.xyz,c.rgb,s,r);
    }
    // Depth-aware upsampling keeps the shafts behind silhouettes.
    vec2 size=vec2(textureSize(scatter,0));
    grid=tc*size-.5;f=fract(grid);
    sum=vec4(0.);
    for(int i=0;i<4;i++){
        vec2 side=vec2(i%2,i/2);
        vec4 tap=texture(scatter,(floor(grid)+side+.5)/size);
        vec2 w=mix(1.-f,f,side);
        sum+=vec4(tap.rgb,1.)*w.x*w.y/(1.+abs(tap.a-c.a)*6./max(.25,.04*c.a));
    }
    result=vec4(c.rgb+sum.rgb/max(.05,sum.a),1.);
}`;
const atlas=post+`
const vec3 tiles[5]=vec3[5](vec3(0.,0.,4.),vec3(0.,.3125,8.),vec3(.1875,.3125,16.),
                            vec3(.3125,0.,32.),vec3(.3125,.09375,64.));
float peak(vec3 c){return max(c.x,max(c.y,c.z));}
`;
export const bloom=atlas+`
vec3 tap(vec2 uv){
    vec3 c=texture(resolved,uv).rgb;
    float p=peak(c),k=sat(p-.5);
    return c*(max(p-1.,.5*k*k)/max(p,.0001));
}
void main(){
    vec2 uv=tc*.5;
    vec3 tile=tiles[uv.y>.28125?(uv.x<.15625?1:2):(uv.x<.28125?0:(uv.y<.0625?3:4))];
    vec2 p=(uv-tile.xy)*tile.z,d=tile.z/frameSize;
    if(any(greaterThan(abs(p-.5),.5+1.5*d))){result=vec4(0.);return;}
    vec2 x=vec2(1.4*d.x,0.),y=vec2(0.,1.4*d.y),a=x+y,b=x-y;
    result=vec4(.125*(tap(p)+tap(p+a*.5)+tap(p-a*.5)+tap(p+b*.5)+tap(p-b*.5))+
        .0625*(tap(p+x)+tap(p-x)+tap(p+y)+tap(p-y))+
        .03125*(tap(p+a)+tap(p-a)+tap(p+b)+tap(p-b)),1.);
}`;
export const grade=atlas+`
void main(){
    const float weights[5]=float[5](2.8,2.2,1.6,1.1,.7);
    vec3 halo=vec3(0.);
    for(int i=0;i<5;i++)halo+=weights[i]*texture(glow,2.*(tc/tiles[i].z+tiles[i].xy)).rgb;
    vec3 c=texture(resolved,tc).rgb+.022*.85*halo;
    vec3 v=pow(max(c,vec3(0.)),vec3(1.1))*(.127*7.*.73);
    vec3 m=v*(2.51*v+.03)/(v*(2.43*v+.59)+.14);
    m=mix(m,v*peak(m)/max(peak(v),.001),.19*smoothstep(.32,2.5,peak(v)));
    vec3 e=max(m-.82,vec3(0.));
    c=pow(min(m,vec3(.82))+.18*e/(.18+e),vec3(1./2.2));
    float l=dot(c,vec3(.2126,.7152,.0722));
    vec3 tone=mix(vec3(-.14,.045,.12),vec3(.16,.035,-.13),smoothstep(.2,.8,l));
    result=vec4(mix(vec3(l),c,1.06)+4.*l*(1.-l)*.12*(tone+vec3(.14,.025,-.16)),1.);
}`;
