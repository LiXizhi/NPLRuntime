// A Three.js implementation of the same Film lighting and animated geometry.
// Only the editable NPL input data crosses over from Paracraft.
import * as T from "three";
import {FXAAShader} from "three/addons/shaders/FXAAShader.js";
import * as film from "./film_shaders.js";

const W=1786, H=782, unit=1.04167;
const uniform = value => ({value});
function target(w=W,h=H,count=1) {
    return new T.WebGLRenderTarget(w,h,{count,type:T.HalfFloatType,depthBuffer:count>1});
}

function instances(data, scene, material) {
    const twoSided=material.clone();
    twoSided.uniforms=material.uniforms;
    twoSided.side=T.DoubleSide;
    const batches=new Map(), world=[new T.Matrix4()], local=[], moving=[], tracks=[];
    const animated=new Map(data.clips.map(clip=>[clip[0],clip]));
    for (const row of data.nodes) {
        const [id,parent,geo]=row;
        const pose=row.slice(3,12), rotation=new T.Euler(0,0,0,"ZXY");
        const q=new T.Quaternion(), xyz=new T.Vector3(), scale=new T.Vector3();
        const compose=()=>local[id].compose(xyz.fromArray(pose),q.setFromEuler(
            rotation.set(pose[3],pose[4],pose[5],"ZXY")),scale.fromArray(pose,6));
        local[id]=new T.Matrix4();
        compose();
        world[id]=new T.Matrix4().multiplyMatrices(world[parent],local[id]);
        const clip=animated.get(id);
        if (clip) {
            const [,duration,speed,phase,,channels]=clip;
            tracks.push(t=>{
                const progress=(phase+t*speed/duration)%1;
                for (const keys of channels) {
                    const u=progress*(keys.length-2), k=Math.floor(u);
                    pose[keys[0]-1]=T.MathUtils.lerp(keys[1+k],keys[2+k],u-k);
                }
                compose();
            });
        }
        if (clip || moving[parent]) moving[id]=parent+1;
        if (!geo) continue;
        const key=geo*2+row[22];
        if (!batches.has(key)) batches.set(key,[]);
        batches.get(key).push(row);
    }
    const updates=[];
    for (const rows of batches.values()) {
        const [vertices,indices,closed]=data.geometry[rows[0][2]-1];
        const g=new T.BufferGeometry();
        const v=new T.InterleavedBuffer(new Float32Array(vertices),6);
        g.setAttribute("position",new T.InterleavedBufferAttribute(v,3,0));
        g.setAttribute("normal",new T.InterleavedBufferAttribute(v,3,3));
        g.setIndex(indices);
        const mesh=new T.InstancedMesh(g,closed?material:twoSided,rows.length);
        mesh.frustumCulled=false;
        const base=[],surface=[],coat=[];
        rows.forEach((r,i)=>{
            mesh.setMatrixAt(i,world[r[0]]);
            base.push(...r.slice(15,18).map(c=>c**2.2),r[19]);
            surface.push(...r.slice(27,30),r[20]);
            coat.push(...r.slice(30,34).map(c=>Math.round(c*31)/31));
        });
        for (const [name,values] of Object.entries({base,surface,coat}))
            g.setAttribute(name,new T.InstancedBufferAttribute(new Float32Array(values),4));
        if (rows.some(r=>moving[r[0]])) {
            mesh.instanceMatrix.setUsage(T.DynamicDrawUsage);
            const matrices=rows.map(r=>world[r[0]]);
            updates.push(()=>{
                for (let i=0;i<matrices.length;++i) mesh.setMatrixAt(i,matrices[i]);
                mesh.instanceMatrix.needsUpdate=true;
            });
        }
        if (!rows[0][22]) mesh.layers.set(1);
        scene.add(mesh);
    }
    const dynamic=[];
    moving.forEach((p,i)=>dynamic.push([world[i],world[p-1],local[i]]));
    return t=>{
        for (const sample of tracks) sample(t);
        for (let i=0;i<dynamic.length;++i) {
            const d=dynamic[i];
            d[0].multiplyMatrices(d[1],d[2]);
        }
        for (const update of updates) update();
    };
}

export async function createGame(count,layout) {
    const response=await fetch("/build/scene3d/film/"+count+".json");
    if(!response.ok) throw new Error("Run tests/scene3d/export_film.py first");
    const data=await response.json();
    const renderer=new T.WebGLRenderer({antialias:false});
    renderer.setSize(W,H);
    document.body.appendChild(renderer.domElement);
    const scene=new T.Scene();
    const camera=new T.PerspectiveCamera(.83*180/Math.PI,W/H,.02,140);
    camera.layers.enable(1);
    const pitch=layout>12?.6:.215, distance=(layout>12?9.65:8.5)/unit, height=1.41705/unit;
    camera.position.set(0,height+distance*Math.sin(pitch),distance*Math.cos(pitch));
    camera.lookAt(0,height,0);
    camera.updateMatrixWorld();
    const sunlight=new T.Vector3(-Math.sin(.87965)*Math.cos(.3),Math.cos(.87965),Math.sin(.87965)*Math.sin(.3));
    const sun=new T.OrthographicCamera(-15,15,15,-15,.1,60);
    sun.position.copy(sunlight).multiplyScalar(30);
    sun.lookAt(0,0,0);
    sun.updateMatrixWorld();
    const shadow=new T.WebGLRenderTarget(2048,2048,{depthTexture:new T.DepthTexture(2048,2048)});
    const shadowShader=new T.MeshBasicMaterial({colorWrite:false});
    const openShadow=new T.MeshBasicMaterial({colorWrite:false,side:T.DoubleSide});
    const gbuffer=target(W,H,2), lit=target(), volume=target(Math.ceil(W/4),Math.ceil(H/4));
    const low=target(W/2,H/2), combined=target(), bloom=target(Math.ceil(W/2),Math.ceil(H/2));
    const final=new T.WebGLRenderTarget(W,H,{depthBuffer:false});
    const uniforms={
        lightVP:uniform(new T.Matrix4().multiplyMatrices(sun.projectionMatrix,sun.matrixWorldInverse)),
        shadowTex:uniform(shadow.depthTexture),sunDir:uniform(sunlight),
        lamps:uniform(data.lamps.map(l=>new T.Vector4(l[0],l[1],l[2],1/l[6]))),
        colors:uniform(data.lamps.map(l=>new T.Vector3().fromArray(l,3))),
        sky:uniform(new T.Vector3().fromArray(data.environment)),
        ground:uniform(new T.Vector3().fromArray(data.environment,3)),
        frameSize:uniform(new T.Vector2(W,H)), invView:uniform(camera.matrixWorld),
        radiance:uniform(gbuffer.textures[0]),normals:uniform(gbuffer.textures[1]),
        lighting:uniform(lit.texture), scatter:uniform(volume.texture),
        low:uniform(low.texture),resolved:uniform(combined.texture), glow:uniform(bloom.texture)
    };
    const physical=new T.ShaderMaterial({uniforms,vertexShader:film.vertex,fragmentShader:film.physical,
        glslVersion:T.GLSL3, side:T.FrontSide});
    const update=instances(data,scene,physical);
    const casters=scene.children.filter(mesh=>mesh.layers.test(sun.layers))
        .map(mesh=>[mesh,mesh.material,mesh.material.side===T.DoubleSide?openShadow:shadowShader]);
    const quad=new T.Mesh(new T.PlaneGeometry(2,2));
    quad.frustumCulled=false;
    function pass(fragmentShader,output) {
        const material=new T.ShaderMaterial({uniforms,vertexShader:film.screen,fragmentShader,
            glslVersion:T.GLSL3,depthTest:false,depthWrite:false});
        return ()=>{renderer.setRenderTarget(output);quad.material=material;renderer.render(quad,camera);};
    }
    const ao=pass(film.occlusion,lit), shafts=pass(film.volume,volume),
        gather=pass(film.gather,low), indirect=pass(film.indirect,combined), halo=pass(film.bloom,bloom), grade=pass(film.grade,final);
    const fxaa=new T.ShaderMaterial({...FXAAShader,vertexShader:"varying vec2 vUv;void main(){vUv=vec2(1.-uv.x,uv.y);gl_Position=vec4(position.xy,0.,1.);}",depthTest:false,depthWrite:false});
    fxaa.uniforms.tDiffuse.value=final.texture;
    fxaa.uniforms.resolution.value.set(1/W,1/H);
    window.filmStats={birds:count,parts:data.parts,triangles:0};
    let frozen=false;
    window.freezeFilm=()=>{frozen=true;};
    return {renderer,frame(t) {
        update(frozen?1:t);
        renderer.setRenderTarget(shadow);
        for(const [mesh,,depth] of casters) mesh.material=depth;
        renderer.render(scene,sun);
        for(const [mesh,color] of casters) mesh.material=color;
        renderer.setRenderTarget(gbuffer);
        renderer.render(scene,camera);
        window.filmStats.triangles=renderer.info.render.triangles;
        // Film rejects category 255 (moving shapes) from temporal history.
        // This reference contains only these shapes, so use current radiance.
        ao(); shafts(); gather(); indirect(); halo(); grade();
        renderer.setRenderTarget(null);
        quad.material=fxaa;
        renderer.render(quad,camera);
    }};
}
