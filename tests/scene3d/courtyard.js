// Readable Three.js comparison. One block is one scene unit.
import * as THREE from "three";
import { EffectComposer } from "three/addons/postprocessing/EffectComposer.js";
import { RenderPass } from "three/addons/postprocessing/RenderPass.js";
import { SSAOPass } from "three/addons/postprocessing/SSAOPass.js";
import { UnrealBloomPass } from "three/addons/postprocessing/UnrealBloomPass.js";
import { OutputPass } from "three/addons/postprocessing/OutputPass.js";

const scene = new THREE.Scene();
const camera = new THREE.PerspectiveCamera(60, 16/9, .02, 140);
const renderer = new THREE.WebGLRenderer({antialias:false});
renderer.setSize(1280,720);
renderer.shadowMap.enabled = true;
renderer.shadowMap.autoUpdate = false;
renderer.shadowMap.type = THREE.PCFShadowMap;
renderer.toneMapping = THREE.ReinhardToneMapping;
document.body.appendChild(renderer.domElement);

const sun = new THREE.DirectionalLight(0xffedd3, 2.35);
sun.position.set(-6,9,3);
sun.castShadow = true;
sun.shadow.mapSize.set(2048,2048);
Object.assign(sun.shadow.camera,{left:-14,right:14,top:14,bottom:-14,near:.1,far:40});
sun.shadow.normalBias = .015;
scene.add(sun, new THREE.HemisphereLight(0xffeef2,0xb77e72,1.45));
const light = new THREE.PointLight(0xffae87,12,7);
light.position.set(0,3,1);
scene.add(light);

const composer = new EffectComposer(renderer);
composer.addPass(new RenderPass(scene,camera));
const ao = new SSAOPass(scene,camera,1280,720,8);
ao.kernelRadius = .35;
ao.minDistance = .0002;
ao.maxDistance = .02;
composer.addPass(ao);
composer.addPass(new UnrealBloomPass(new THREE.Vector2(1280,720),.28,.52,.86));
composer.addPass(new OutputPass());

function group(parent,x=0,y=0,z=0) {
    const g = new THREE.Group();
    g.position.set(x,y,z);
    parent.add(g);
    return g;
}
const palette = new Map();
function material(color,roughness=.72,emissive=0,intensity=0) {
    const key = [color,roughness,emissive,intensity].join("/");
    if (!palette.has(key)) palette.set(key,new THREE.MeshStandardMaterial({
        color, roughness, emissive, emissiveIntensity:intensity
    }));
    return palette.get(key);
}
const boxGeometry = new THREE.BoxGeometry(1,1,1);
const cylinderGeometry = new THREE.CylinderGeometry(1,1,1,16);
const sphereGeometry = new Map([6,8,16,24].map(n=>[n,new THREE.SphereGeometry(1,n,n===24?16:Math.ceil(n/2))]));
function mesh(parent,geometry,paint,x,y,z) {
    const obj = new THREE.Mesh(geometry, paint.isMaterial ? paint : material(paint));
    obj.position.set(x,y,z);
    obj.castShadow = obj.receiveShadow = true;
    parent.add(obj);
    return obj;
}
function box(parent,w,h,d,paint,x,y,z) {
    const m = mesh(parent,boxGeometry,paint,x,y,z);
    m.scale.set(w,h,d);
    return m;
}
function oval(parent,a,b,c,paint,x=0,y=0,z=0,n=16) {
    const m = mesh(parent,sphereGeometry.get(n),paint,x,y,z);
    m.scale.set(a,b,c);
    return m;
}
function cylinder(parent,r,h,paint,x,y,z) {
    const m = mesh(parent,cylinderGeometry,paint,x,y,z);
    m.scale.set(r,h,r);
    return m;
}
function lathe(parent,profile,paint,x,y,z,n=16) {
    const geometry = new THREE.LatheGeometry(profile.map(([r,h])=>new THREE.Vector2(r,h)),n);
    return mesh(parent,geometry,paint,x,y,z);
}

function pigeon(flock,index) {
    const bird = group(flock);
    const body = group(bird,0,.85,0);
    const head = group(body,0,.54,.13);
    const bellies = [0xb6a6b2,0xfff0d1,0x958591,0xb5805d];
    const crown = index%4===1 ? 0xf4dbbf : index%4===3 ? 0x834a3e : 0x65596f;
    oval(body,.67,.69,.72,bellies[index%4]);
    oval(body,.62,.24,.64,0xae4562,0,.22,.05);
    oval(body,.63,.24,.63,0x318680,0,.35,.08);
    oval(head,.61,.6283,.5978,crown,0,0,0,24);
    oval(head,.17,.09,.16,0xe36537,0,-.12,.63);
    oval(head,.17,.075,.17,0xffb569,0,-.05,.64);
    const wings = [];
    for (const side of [-1,1]) {
        const eye = group(head,.36*side,.042,.46);
        eye.rotation.y = .48*side;
        oval(eye,.183,.2,.08,0xffdbb4);
        oval(eye,.158,.174,.08,0xba5c27,0,0,.034);
        oval(eye,.133,.133,.133,material(0x24182a,.13),0,0,.076);
        oval(eye,.047,.047,.047,0xfffafa,.045,.06,.186);
        oval(eye,.019,.019,.019,0xffecd0,-.046,-.034,.2);
        oval(head,.084,.18,.084,0x978396,.082*side,.61,-.06).rotation.set(-.4,0,-side*.32);
        const wing = group(body,side*.53,.27,0);
        wings.push(wing);
        oval(wing,.17,.4,.49,0x807488,.058*side,-.28,-.12).rotation.x = .38;
        for (let j=1;j<=3;++j)
            oval(wing,.09,.14,.35,j===1?0x776579:0x66566e,.16*side,-.18-j*.092,-.32+j*.1).rotation.x = .45;
        const foot = group(body,.26*side,-.755,.08);
        for (let j=-1;j<=1;++j)
            oval(foot,.047,.05,.14,0xe96935,j*.071,0,.045).rotation.y = j*.37;
    }
    let flying = false, blend = 0;
    bird.userData.click = ()=>{ flying = !flying; };
    function update(t,dt) {
        const phase = (index*.173+t/1.6)%1;
        const idle = 1-Math.abs(2*phase-1);
        const flap = 1-Math.abs(2*((t/.44)%1)-1);
        blend = THREE.MathUtils.clamp(blend+(flying?dt/.22:-dt/.18),0,1);
        body.position.y = THREE.MathUtils.lerp(.85+.04*idle,1.65+.18*flap,blend);
        head.rotation.y = (-.12+.34*idle)*(1-blend);
        wings[1].rotation.z = THREE.MathUtils.lerp(.18*idle,.14+1.76*flap,blend);
        wings[0].rotation.z = -wings[1].rotation.z;
    }
    return {bird,update};
}

function courtyard(root) {
    const wood = 0x581f2a, red = 0xbf3523, gold = 0xe29b46;
    const paper = material(0xffcd93,.72,0xffae4a,.46);
    box(root,28,.22,25,0x4b313a,0,-.08,0);
    for (let i=-5;i<=5;i++) for (let j=-4;j<=5;j++)
        box(root,2.39,.09,1.98,(i+j)%3===0?0x976558:0x855851,i*2.4,.01,j*2);
    box(root,32,10,.28,wood,0,4,-6.3);
    for (let i=-4;i<=4;i++) {
        const x = i*2.48;
        box(root,2.13,4.3,.12,paper,x,2.6,-6.06);
        for (let j=-1;j<=1;j++) box(root,.046,4.35,.2,wood,x+j*.53,2.6,-5.94);
    }
    for (let j=0;j<8;j++) box(root,25,.06,.14,wood,0,.53+j*.59,-5.92);
    for (let i=-2;i<=2;i++) {
        const x = i*4.96;
        cylinder(root,.36,5,red,x,2.5,-5.44);
        cylinder(root,.35,.55,0x322033,x,.32,-5.44);
        cylinder(root,.35,.1,gold,x,.65,-5.44);
        const lamp = group(root,x+1.6,3.85,-4.15);
        lathe(lamp,[[0,-.65],[.32,-.58],[.52,-.23],[.52,.23],[.32,.58],[0,.65]],
            material(0xfe4825,.72,0xff5718,.62),0,0,0);
        for (let j=-2;j<=2;j++) cylinder(lamp,.548-.018*j*j,.025,red,0,j*.18,0);
        for (const d of [-1,1]) cylinder(lamp,.24,.14,wood,0,.63*d,0);
        cylinder(lamp,.033,.5,gold,0,.88,0);
        cylinder(lamp,.043,.33,red,0,-.84,0);
    }
    box(root,26,.46,1.9,wood,0,5.12,-4.65);
    box(root,26,.07,1.94,gold,0,4.92,-4.65);
    for (const side of [-1,1]) {
        const post=group(root,5.3*side,0,-.9);
        cylinder(post,.32,5.8,red,0,2.9,0);
        cylinder(post,.42,.6,0x251b27,0,.3,0);
        cylinder(post,.43,.07,gold,0,.62,0);
        const lamp=group(root,4.7*side,0,.36);
        box(lamp,.72,.17,.72,wood,0,.15,0);
        box(lamp,.33,.98,.33,wood,0,.64,0);
        box(lamp,.84,.84,.84,paper,0,1.48,0);
        for (const d of [-1,1]) {
            box(lamp,.98,.1,.98,wood,0,1.48+.45*d,0);
            for (const f of [-1,1]) box(lamp,.06,.9,.06,wood,.42*d,1.48,.42*f);
        }
        lathe(lamp,[[.78,0],[.39,.18],[.08,.38]],wood,0,1.96,0,4);
        oval(lamp,.1,.1,.1,gold,0,2.38,0);
    }
    for(let i=1;i<=32;i++) {
        const x = Math.sin(13*i)*2.1+5;
        oval(root,.55,.37,.43,i%2===0?0xd06b84:0xffadbb,x,3.7+.72*Math.sin(i*6.8)+.23*(5-x),Math.cos(i)*.8,8);
    }
    cylinder(root,.145,4,wood,5,3.5,.05).rotation.z=1.23;
    for (let j=1;j<=2;j++) box(root,24,.12,.14,red,0,j*.48,-3.7);
    for (let i=-5;i<=5;i++) {
        box(root,.16,1.15,.16,red,i*2.23,.59,-3.7);
        oval(root,.12,.12,.12,gold,i*2.23,1.2,-3.7);
    }
    const petals=[];
    for(let i=1;i<=84;i++) {
        const p=oval(root,.046,.016,.095,i%2===0?0xffadb6:0xffe0cf,Math.sin(7*i)*6,.076,Math.cos(i*3.7)*4,6);
        p.rotation.y=i;
        if(i<=28) petals.push(p);
    }
    return t=>petals.forEach((p,j)=>{
        const a=(t/5+(j+1)/29)%1;
        p.position.y=5*(1-a);
        p.rotation.x=4*a;
        p.rotation.z=7*a;
    });
}

export function createGame(count,layout=count) {
    const root=group(scene);
    renderer.domElement.style.transform="scaleX(-1)"; // Match the block world camera convention.
    const fall=courtyard(root);
    const birds=[];
    const scale=Math.min(1,Math.sqrt(12/count));
    const flock=group(root,0,.055*(1-scale),0);
    flock.scale.setScalar(scale);
    const cols=Math.ceil(Math.sqrt(count*1.5));
    for(let i=1;i<=count;++i) {
        const p=pigeon(flock,i);
        let x=((i-1)%cols-(cols-1)/2)*1.84;
        let z=(Math.floor((i-1)/cols)-(Math.ceil(count/cols)-1)/2)*1.9;
        if(count===12) {
            x=((i-1)%4-1.5)*2.35;
            z=(Math.floor((i-1)/4)-1)*2.15;
            if(i===6) [x,z]=[0,1.63];
            if(i===7) [x,z]=[1.92,-.42];
            if(i===10) [x,z]=[-2.25,2.85];
            if(i===11) [x,z]=[2.18,3.23];
            if(i===9||i===12) [x,z]=[x*1.24,2.1];
        }
        p.bird.position.set(x,0,z);
        p.bird.rotation.y=i===6?0:Math.sin(8*i)*1.12;
        birds.push(p);
    }
    const pitch=layout>12?.56:.225, distance=8/1.04167, target=1.65705/1.04167;
    camera.position.set(0,target+distance*Math.sin(pitch),distance*Math.cos(pitch));
    camera.lookAt(0,target,0);
    const ray=new THREE.Raycaster();
    renderer.domElement.onclick=e=>{
        ray.setFromCamera(new THREE.Vector2(e.offsetX/640-1,1-e.offsetY/360),camera);
        const hit=ray.intersectObject(root,true)[0];
        for(let node=hit?.object;node;node=node.parent) {
            if(node.userData.click) { node.userData.click(); break; }
        }
    };
    return {scene,camera,renderer,root,frame(t,dt,submit) {
        fall(t);
        for(const bird of birds) bird.update(t,dt);
        if(submit) submit();
        renderer.shadowMap.needsUpdate=true;
        composer.render(dt);
    }};
}
