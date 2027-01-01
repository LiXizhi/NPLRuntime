---
name: paracraft-world-app
description: Create, iterate, test, package, and distribute Self-Contained Paracraft World Apps (3D games, Three.js-style experiences, interactive apps) with AI, Scene3D, MCML2 UI, paracraft-cli, and local WebParacraft. Supports Keepwork Project ID (pid) publishing with .paraignore and portable .zip distribution without global Mod/ installs.
---

# Build Self-Contained Paracraft World Apps

Use **NPL (Neural Parallel Language)** for all world scripts, documentation, and examples.

## 1. Choose World App vs. Global Mod

| What you are building | Recommended format |
| --- | --- |
| Standalone 3D game, Three.js-style demo, interactive mini-app, courseware | **Self-Contained World App** (`worlds/<slug>/` + `app/*.lua` + 1-line bootstrap CodeBlock) |
| Cross-world block/item toolkit shared across arbitrary user worlds | **Global / Per-World Mod** (`Mod/<Name>/` + `mod.json`) |

Use **Scene3D** (`createScene3D()`) for smooth 60 FPS parametric/procedural 3D graphics, PBR materials, procedural textures, dynamic lights, instancing, and raycast picking. Combine with native blocks (`createScene()`) when players should also edit voxel structures.

## 2. Standard Directory Layout

Every World App lives in a single self-contained folder inside any Git repository (never split across `worlds/DesignHouse/` and `Mod/`):

```text
worlds/<slug>/
├── world.json              # App manifest (id, slug, title, projectId, entry, controls, tags)
├── .paraignore             # Unified publish exclusions (Keepwork WorldShare, /worldapp pack, pack scripts)
├── AGENTS.md               # World-local instructions & skill links for AI coding agents
├── README.md               # Controls, screenshots, 1-click Web & Desktop launch links
├── preview.jpg             # 16:9 in-engine screenshot (Paracraft world list, Keepwork cover, web portal)
├── tag.xml / worldconfig.txt / flat.txt / revision.xml / entity.xml / attribute.db / NPC.db
├── blockWorld.lastsave/    # Minimal stage + 1 powered CodeBlock `worldapp_main` running `include("app/main.lua")`
├── app/
│   ├── main.lua            # Entry point: lifecycle, camera, Scene3D + UI + audio wiring, cleanup
│   ├── config.lua          # Tunable constants, palette, camera & difficulty settings
│   ├── game.lua            # Pure headless simulation/physics/scoring (zero engine globals -> unit testable)
│   ├── visuals.lua         # Scene3D meshes, procedural :dataTexture, instancedMesh, lights & FX
│   ├── ui.lua              # MCML2 HUD / title / game-over / touch overlays via window()
│   └── audio.lua           # Reactive sound effects via playNote() / playSound()
├── blocktemplates/         # Optional world-local .bmax / .glb assets (packed automatically)
└── test/                   # Ignored on publish via .paraignore
    └── game_test.lua       # Headless logic unit tests (fengari & run_npl_code)
```

### Universal Bootstrap CodeBlock (`worldapp_main`)
Place one powered CodeBlock in the world containing strictly:

```lua
include("app/main.lua")
```

- `include("app/...")` resolves relative to `GameLogic.GetWorldDirectory()`, works in both unpacked folders and `.zip` archives on Desktop and WebParacraft, and returns module tables (`local Game = include("app/game.lua")`).
- Any `createScene3D()` scene and `window()` overlay created by `app/main.lua` auto-disposes when the CodeBlock stops or the player exits the world.

## 3. End-to-End AI Build Workflow

### Step 1 — Scaffold the World App
Use the bundled zero-dependency scaffolder (supplying `--template-world` if you have a minimal base world with `blockWorld.lastsave/`):

```sh
python scripts/scaffold_world_app.py my-game --title "My 3D Game" --genre Arcade --out ./worlds
```

If creating inside an active Paracraft client instead, call `paracraft-cli` `run_command` with `params.world = {operation="create", name="my-game", block_size=1}` (which auto-seeds `AGENTS.md`), open it, place a powered CodeBlock `worldapp_main` running `include("app/main.lua")`, and save once.

### Step 2 — Implement Modular NPL (`app/*.lua`)
- **Pure simulation (`app/game.lua`):** Zero references to `ParaScene`/`GameLogic`/`createScene3D`. Export `M.new(config)`, `M.step(state, input, dt)`, `M.reset(state)`. Test deterministically with `npx --yes --package fengari-node-cli fengari worlds/<slug>/test/game_test.lua`.
- **Scene3D visuals (`app/visuals.lua`):** Build reusable geometry/materials once during init, pool dynamic objects or use `:instancedMesh`, clamp `dt <= 0.05` inside `scene:onUpdate`, and use `:dataTexture(...)` for crisp procedural textures. To prevent ParaScene's world skybox, fog, volumetric scattering, weather, or terrain from clashing with custom Three.js-style skies/studios, call `scene:paraScene(false)` (or granular `scene:paraScene({sky=false, fog=false, scattering=false, weather=false, terrain=false, renderDist=180})`) or `scene:background("#f3cdb8")`; calling `scene:fog(...)` or painting with `:skyMaterial(...)` also suppresses conflicting ParaScene fog/sky automatically and restores everything on `scene:dispose()`.
- **MCML2 HUD (`app/ui.lua`):** Render title screen, live HUD counters, touch controls, and restart overlays via `window(mcml, alignment, ...)`. Hide Paracraft's default quickbar while playing (`cmd("/hide quickselectbar")`) and restore it on `registerStopEvent`.
- **NPL syntax rules:** Use `getfenv`/`setfenv`; never use Lua 5.2+ `_ENV` or `goto`. Avoid `continue` (not in Lua 5.1/NPL).

See [references/architecture.md](references/architecture.md) for camera control, input polling, `Scene3D` 60 FPS budgets, and MCML2 HUD templates.

### Step 3 — Live Iteration (Desktop `paracraft-cli` & Local WebParacraft)
- **How to invoke `paracraft-cli`:** Use the **`paracraft_cli` MCP tool** if Keepwork MCP is connected, **or** call Desktop Paracraft's embedded HTTP endpoint directly at **`http://127.0.0.1:8099/ajax/paracraft_cli`** (`GET ?action=health` / `POST` JSON `{"action": "...", "params": {...}}`, no MCP required). See [references/paracraft-cli.md](references/paracraft-cli.md) for full `curl`, PowerShell, MCP, and WASM `postMessage` examples.
- **Desktop (`http://127.0.0.1:8099/ajax/paracraft_cli`):**
  1. Launch with `debug="main"` via `bin/paracraft-cli-530.bat` (or `ParaEngineClient.exe mc="true" debug="main" noupdate="true"`) and wait until `GET http://127.0.0.1:8099/ajax/paracraft_cli?action=health` returns `worldEntered: true`.
  2. Read built-in official docs anytime:
     ```sh
     curl -s -X POST http://127.0.0.1:8099/ajax/paracraft_cli -H "Content-Type: application/json" \
       -d '{"action":"read_official_wiki","params":{"path":"world-app.md"}}'
     ```
  3. Open an external repo world directly (`path`, not `worldPath`):
     ```json
     {"action": "open_world", "params": {"path": "C:/path/to/worlds/<slug>"}}
     ```
  4. Edit `app/*.lua` on disk, then hot-reload without reopening the world:
     ```json
     {"action": "run_command", "params": {"command": "/worldapp reload"}}
     ```
  5. Verify zero errors via `GET ?action=tail_log`, check `{"action":"scene3d","params":{"operation":"list"}}` (confirm zero leaked scenes across reloads), and capture `preview.jpg` via `{"action":"screenshot","params":{"width":1280,"height":720}}`.
- **Local WebParacraft (`:8088`, zero copy into `DesignHouse/`):**
  ```sh
  python -u scripts/serve_webparacraft.py --port 8088 --host 127.0.0.1 \
    --searchroot "C:/lxzsrc/ParaEngine/ParaWorld" \
    --worldroot "C:/path/to/worlds" \
    --portal-dir "C:/path/to/docs"
  ```
  Open `http://127.0.0.1:8088/npl/webparacraft/index.html?searchroot=C:/lxzsrc/ParaEngine/ParaWorld/&searchpath=script/&world=worlds/DemoWorlds/<slug>`. Refresh the browser after editing any `.lua` file.

### Step 4 — Configure `.paraignore` & Distribute Everywhere
Every world's `.paraignore` controls exclusions identically across **Keepwork Project Publish (`pid`)**, **`/worldapp pack`**, and **`scripts/pack_world_app.py`**.

1. **Pack portable `.zip` (for GitHub Pages / jsDelivr CORS hosting):**
   ```sh
   python scripts/pack_world_app.py --world ./worlds/<slug> --out ./docs/dist/<slug>.zip --verify
   ```
   - WebParacraft URL: `https://webparacraft.keepwork.com/?worldfile=<cors-zip-url>`
   - Desktop Deep Link: `paracraft://cmd/loadworld/<cors-zip-url>`
2. **Publish as an Official Paracraft / Keepwork Project (`pid`):**
   ```sh
   python scripts/pack_world_app.py --world ./worlds/<slug> --stage-designhouse "C:/lxzsrc/ParaEngine/ParaWorld/worlds/DesignHouse"
   ```
   Open the staged copy in Desktop Paracraft, run `/upload` (or Share UI)—`Mod/WorldShare` honors `.paraignore` automatically—then record the assigned ID:
   ```sh
   python scripts/pack_world_app.py --world ./worlds/<slug> --set-pid <projectId>
   ```
   - WebParacraft URL: `https://webparacraft.keepwork.com/?pid=<projectId>`
   - Desktop Deep Link: `paracraft://cmd/loadworld/<projectId>`

See [references/distribution.md](references/distribution.md) for full Keepwork staging, CORS rules, and GitHub Actions CI setup.
