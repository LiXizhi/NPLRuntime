# Paracraft World App Architecture & Scene3D Reference

## 1. `world.json` Manifest Schema

```json
{
  "schemaVersion": 1,
  "id": "paracraft.demo.wrong_way_chicken",
  "slug": "wrong-way-chicken",
  "title": "Wrong Way Chicken Run",
  "tagline": "Sprint against oncoming highway traffic over the chicken's beak.",
  "genre": "Arcade",
  "inspiredBy": {
    "title": "Wrong Way Chicken Run",
    "url": "https://wrongwaychicken.ohscene.com/"
  },
  "projectId": null,
  "entry": "app/main.lua",
  "ignoreFile": ".paraignore",
  "cover": "preview.jpg",
  "controls": ["A/D or Left/Right: Lane", "Space/W: Jump", "S/Ctrl: Duck", "R: Restart"],
  "tags": ["arcade", "runner", "scene3d", "webparacraft"]
}
```

- Set `"projectId"` to a positive integer once published to Keepwork; keep `null` before publication.

## 2. `.paraignore` Pattern Specification

Honored identically by `Mod/WorldShare` (`Compare:IgnoreFiles` & `LocalService:ScanUpload`), `/worldapp pack`, and `pack_world_app.py`:

- Blank lines and `#` comments are ignored.
- Built-in defaults always skip `.git/`, `.codeblock/`, and `.vscode/`.
- Trailing `/` matches directories anywhere (`test/`, `backups/`, `stats/`).
- Leading `/` anchors to world root (`/docs/`, `/README.md`).
- Glob wildcards `*` (single segment), `?` (single char), and `**` (recursive segments) are supported (`*.log`, `*.tmp`, `app/**/*.spec.lua`).
- Leading `!` re-includes a previously excluded path (`!app/README.md`).

Never ignore required world files: `worldconfig.txt`, `tag.xml`, `revision.xml`, `flat.txt`, `blockWorld.lastsave/`, `app/`.

## 3. Scene3D 60 FPS WebGL2 Patterns

### Camera Control (Zero-Flicker `EntityCamera` Pattern)
Inside a CodeBlock / `app/main.lua` (`CodeEnv`), `commonlib`, `GameLogic`, `ParaScene`, and `Camera` are exposed directly; obtain `ParaCamera` via `commonlib.getfield("ParaCamera")`.

**Critical:** Never move the default `EntityPlayer` into midair to position the camera—ParaEngine's player gravity and `MaxAllowedYShift` will pull it downward every frame, causing vertical camera flicker. Instead, spawn a non-persistent, invisible `EntityCamera` with `AlwaysFlying = true`, `SetDensity(0)`, `MaxAllowedYShift = 0`, `ControlBiped = false`, and `EnableBlockCollision = false`, and focus `ParaCamera` on it:

```lua
local ParaCamera = commonlib.getfield("ParaCamera")
NPL.load("(gl)script/apps/Aries/Creator/Game/Entity/EntityCamera.lua")
local EntityCamera = commonlib.gettable("MyCompany.Aries.Game.EntityManager.EntityCamera")
local EntityManager = commonlib.gettable("MyCompany.Aries.Game.EntityManager")

local camEnt = EntityCamera:Create({ x = origin[1], y = origin[2], z = origin[3], item_id = 206 })
camEnt:SetPersistent(false); camEnt:SetAlwaysHidden(true); camEnt:SetDummy(true)
camEnt:Attach(); camEnt:HideCameraModel(); camEnt:SetFocus()
local obj = camEnt:GetInnerObject()
obj:SetField("CanFly", true); obj:SetField("AlwaysFlying", true); obj:SetDensity(0)

local camAttr = ParaCamera.GetAttributeObject()
camAttr:SetField("EnableBlockCollision", false)
camAttr:SetField("EnableTerrainCollision", false)
camAttr:SetField("BlockInput", true)
camAttr:SetField("ControlBiped", false)
camAttr:SetField("MaxAllowedYShift", 0)

-- Position camera by explicit scene-local eye & lookAt points (offset from origin).
-- Verified against AutoCamera.cpp: forward = (cos(lift)*cos(yaw), -sin(lift), -cos(lift)*sin(yaw)).
-- EntityCamera PhysicsHeight = 0.5 -> headHeight = 0.5 * 0.875 = 0.4375.
local function setEyeAndLookAt(origin, ex, ey, ez, lx, ly, lz, fov)
    local dx, dz, dy = lx - ex, lz - ez, ey - ly
    local horiz = math.max(0.0001, math.sqrt(dx * dx + dz * dz))
    local dist = math.max(0.15, math.sqrt(dx * dx + dy * dy + dz * dz))
    local yaw = math.atan2(-dz, dx)
    local lift = math.atan2(dy, horiz)
    camEnt:SetPosition(origin[1] + lx, origin[2] + ly - 0.4375, origin[3] + lz)
    obj:SetField("VerticalSpeed", 0)
    if fov then camAttr:SetField("FieldOfView", fov) end
    ParaCamera.SetEyePos(dist, lift, yaw)
end
```

Always set `allowFastMode="true"` on the bootstrap `EntityCode` (`worldapp_main`) so tight loops (`:dataTexture`, `.glb` loading, 60 FPS `onUpdate`) never trigger `CodeCompiler` auto-yield aborts inside `include()`. Always restore camera fields, refocus `EntityManager.GetPlayer()`, destroy `camEnt`, and call `cmd("/show quickselectbar")` inside `registerStopEvent(...)`.

### Loading Real `.glb` Models & Textures in Scene3D (Desktop + WebParacraft)
To match Three.js visual fidelity, drop uncompressed glTF 2.0 `.glb` models and `.png`/`.jpg` textures into `assets/` and load them with `app/lib/glb_loader.lua` (which reads binary files via `ParaIO:ReadString(-1)` + `NPL.FromJson`, unpacks IEEE-754 float32 buffers into 1-based `:bufferGeometry`, preserves node names and `KHR_texture_transform`, and caches GPU geometries per scene). Always use explicit `width:...px` on `position:absolute` MCML2 HUD containers.

### Input Polling (Keyboard + Mouse + Touch)
- Continuous movement/steering inside `scene:onUpdate`: use `isKeyPressed("a")`, `isKeyPressed("d")`, `isKeyPressed("w")`, `isKeyPressed("s")`, `isKeyPressed("left")`, `isKeyPressed("right")`, `isKeyPressed("up")`, `isKeyPressed("down")`, `isKeyPressed("space")`, `isKeyPressed("lshift")`, `isKeyPressed("lcontrol")`, `isMouseDown(1)`.
- Discrete triggers (jump, attack, restart, start): track previous-frame key state inside `onUpdate` (edge detection: `down and not prevDown`) **or** use `registerKeyPressedEvent("r", fn)` plus MCML2 button clicks for touch/mouse accessibility.

### Procedural PBR Textures (`:dataTexture`)
Generate crisp asphalt lanes, sand ripples, wood grain, and neon skyscraper windows in RAM with zero external `.png` dependencies:

```lua
local roadTex = scene:dataTexture("road_asphalt", 64, 64, function(x, y, w, h)
    local u = x / w
    local isEdge = (u < 0.06 or u > 0.94)
    local isDash = (math.abs(u - 0.5) < 0.025) and ((y % 16) < 9)
    if isEdge or isDash then return 245, 225, 140, 255 end
    local grain = ((x * 37 + y * 17) % 19) - 9
    return 36 + grain, 38 + grain, 44 + grain, 255
end)
local roadMat = scene:physical({color = "#ffffff", map = roadTex, roughness = 0.28, reflection = 0.3, uvRepeat = {1, 12}})
```

### Custom HLSL Shaders (`onBeforeCompile` / `:shaderMaterial`)
All Scene3D shader positions (`x.w, y.w, z.w`, `wp`, `i.worldU.xyz`, `shapesEye.xyz`, `shapesLightPos0..7`, and `shapesClipPlane0..3`) stay in **Scene3D's fixed Three.js-style origin-relative space** (`sceneLocal * shapesTime.w`, identical to `sceneLocal` when `unit = 1`). ParaEngine's floating camera origin is handled internally (keeping full vertex projection precision even 100+ km from `origin`) without shifting application shader coordinates. Use `ShapesWorldToClip(pos)` / `ShapesWorldToViewZ(pos)` if a `#HOOK_VS_END` displaces vertices in huge worlds, and `shapesOrigin.xyz` (`origin`) / `shapesOrigin.w` (`1 / unit`) for ParaEngine world coordinates or unscaled local units.

### Performance Guardrails for Single-Thread WebParacraft (WASM/WebGL2)
1. **Pool dynamic objects or use `:instancedMesh`:** Pre-allocate obstacle/particle/building pools during `visuals.init()` and hide unused slots with `:visible(false)` or scale `0`. Never call `:box()`/`:sphere()`/`:dispose()` inside `onUpdate`.
2. **Keep lights tight:** Batch moving lights into a single `scene:pointLights(flatArray)` call (keep <= 8–16 active lights with tight radii).
3. **Clamp delta time:** `dt = math.min(math.max(dt or 0.016, 0.001), 0.05)` so browser tab-switches never explode physics.
4. **Throttle MCML2 HUD refreshes:** Refresh HUD windows only when displayed text/numbers actually change or at ~10–15 Hz, never every 60 FPS frame with unchanged strings.

## 4. MCML2 HUD Pattern (`window()`)

```lua
local hud = window([[
<div style="position:relative;width:100%;height:100%;background:transparent;">
  <div style="position:absolute;left:18px;top:14px;padding:8px 14px;background-color:#111827cc;border-radius:10px;color:#f8fafc;font-size:15px;">
    <span style="font-weight:bold;color:#fbbf24;"><%=scoreText%></span>
  </div>
</div>
]], "_fi", 0, 0, 0, 0, 15, hudEnv)
```

- Use `hud:Refresh(0)` after mutating fields on `hudEnv`.
- Set `zorder` in `10..25` and use non-blocking top/bottom bars during active gameplay so the 3D viewport receives clicks and drags cleanly.
