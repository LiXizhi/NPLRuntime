// Evaluate in a disposable Project 530 WebGL2 tab after loading the world.
// Returns a promise. The test changes the camera, time and shader for this session.
(async () => {
    const npl = code => new Promise((resolve, reject) => {
        const timer = setTimeout(() => reject(Error("NPL timed out")), 12000);
        EmscriptenInstance.ExecuteLuaCode(code, {}, response => {
            clearTimeout(timer);
            if (response.success) resolve(response.result);
            else reject(Error(JSON.stringify(response)));
        });
    });
    const world = await npl("return ParaWorld.GetWorldDirectory()");
    if (!/CodeBlockTest|530/.test(world)) throw Error("Expected Project 530");
    const gl = document.querySelector("#canvas").getContext("webgl2");
    const labels = new WeakMap();
    const saved = {};
    let frame = {};
    const tick = () => new Promise(requestAnimationFrame);
    const result = [];
    async function measure(kind, count, daylight = false) {
        await npl(`GameLogic.RunCommand('/time ${daylight ? 0 : 0.65}')
            for i,o in ipairs(_G.testDeferredLights) do
                o:SetField("LightType",${kind})
                o:SetVisible(i<=${count})
            end
            return true`);
        for (let i = 0; i < 6; ++i) await tick();
        let peak = {};
        for (let i = 0; i < 8; ++i) {
            frame = {};
            await tick();
            for (const key in frame) peak[key] = Math.max(peak[key] || 0, frame[key]);
        }
        result.push({kind, count, daylight, ...peak});
        function check(name, low, high) {
            const value = peak[name] || 0;
            if (value < low || value > high)
                throw Error(`${name} expected ${low}..${high} ${JSON.stringify(result)}`);
        }
        const active = count > 0 && !daylight;
        if (kind === 5) {
            check("RoadPS", +active, +active);
            check("StreetGlarePS", +active, active ? 4 : 0);
        } else {
            check(kind === 1 ? "MainPS" : "SpotColorPS", active ? Math.min(8, count) : 0, active ? 32 : 0);
            check("BeamPS", +(active && kind === 4), active && kind === 4 ? 4 : 0);
        }
    }
    try {
        let name;
        saved.useProgram = gl.useProgram;
        gl.useProgram = function(program) {
            saved.useProgram.call(this, program);
            if (program && !labels.has(program)) {
                const text = gl.getAttachedShaders(program).map(s => gl.getShaderSource(s)).join(" ");
                const match = text.match(/\b(RoadPS|StreetGlarePS|BeamPS|SpotColorPS|MainPS)\(/);
                labels.set(program, match && (match[1] !== "MainPS" || text.includes("light_diffuse")) ? match[1] : null);
            }
            name = labels.get(program);
        };
        for (const method of ["drawArrays", "drawElements"]) {
            saved[method] = gl[method];
            gl[method] = function(...args) {
                if (name) frame[name] = (frame[name] || 0) + 1;
                return saved[method].apply(this, args);
            };
        }
        await npl(`local player=GameLogic.EntityManager.GetPlayer()
            player:SetBlockPos(19150,83,19195)
            player:ToggleFly(true)
            ParaCamera.SetEyePos(0.01,0.06,0)
            GameLogic.RunCommand('/shader 9')
            _G.testDeferredLights={}
            for i=1,1024 do
                local j=(i*173)%1024
                local x,y,z=GameLogic.BlockEngine:real(19163+math.floor(j/16),87,19195+(j%16)-8)
                local o=ParaScene.CreateObject("CLightObject","testBudget"..i,x,y,z)
                o:SetAttribute(0x8000,true)
                o:SetField("IsDeferredLightOnly",true)
                o:SetField("RenderDistance",150)
                o:SetField("Range",12)
                o:SetField("Diffuse",{0.26,0.19,0.12})
                o:SetField("Theta",0.4)
                o:SetField("Phi",1.2)
                o:SetField("Pitch",1.57)
                o:SetVisible(false)
                ParaScene.Attach(o)
                _G.testDeferredLights[i]=o
            end
            return true`);
        for (const kind of [1, 2, 4, 5]) {
            for (const count of [8, 128, 1024]) await measure(kind, count);
        }
        await measure(5, 1024, true);
        await measure(4, 0);
        return result;
    } finally {
        Object.assign(gl, saved);
        await npl(`for _,o in ipairs(_G.testDeferredLights or {}) do ParaScene.Delete(o) end
            _G.testDeferredLights=nil
            return true`);
    }
})()
