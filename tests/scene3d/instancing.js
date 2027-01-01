// Performance-only adapter. Keep original nodes for animation and raycasts.
import * as THREE from "three";

export function batch({scene,root}) {
    root.removeFromParent();
    const groups = new Map();
    root.traverse(node => {
        if(!node.isMesh) return;
        const m = node.material;
        const key = [node.geometry.id,m.roughness,m.metalness,m.emissive.getHex(),m.emissiveIntensity].join("/");
        if(!groups.has(key)) groups.set(key,[]);
        groups.get(key).push(node);
    });
    const batches = [];
    for(const nodes of groups.values()) {
        const m = nodes[0].material.clone();
        m.color.set(0xffffff);
        const instances = new THREE.InstancedMesh(nodes[0].geometry,m,nodes.length);
        instances.castShadow = instances.receiveShadow = true;
        instances.frustumCulled = false;
        instances.instanceMatrix.setUsage(THREE.DynamicDrawUsage);
        nodes.forEach((node,i)=>instances.setColorAt(i,node.material.color));
        scene.add(instances);
        batches.push({nodes,instances});
    }
    return function submit() {
        root.updateMatrixWorld();
        for(const {nodes,instances} of batches) {
            for(let i=0;i<nodes.length;++i) instances.setMatrixAt(i,nodes[i].matrixWorld);
            instances.instanceMatrix.needsUpdate=true;
        }
    };
}
