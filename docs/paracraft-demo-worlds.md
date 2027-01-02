# Paracraft Demo Worlds (`ParacraftDemoWorlds`)

**ParacraftDemoWorlds** is the companion repository of self-contained **Paracraft World Apps** (NPL + `Scene3D` + MCML2 UI + glTF/GLB assets) ported from open-source 3D web games and interactive demos for 1-click play in **WebParacraft** and **Desktop Paracraft**.

- **GitHub Repository:** <https://github.com/LiXizhi/ParacraftDemoWorlds>
- **Live Showcase Portal (GitHub Pages):** <https://lixizhi.github.io/ParacraftDemoWorlds/>
- **Three.js-Aligned Scene3D Examples Studio:** <https://lixizhi.github.io/ParacraftDemoWorlds/scene3d/>
- **Local Sibling Checkout:** `../ParacraftDemoWorlds` (on Windows dev machines: `C:\lxzsrc\ParacraftDemoWorlds`)

---

## Repository Layout

```text
ParacraftDemoWorlds/
├── worlds/<slug>/              # Self-contained world app (e.g. slop-newyork, kelp-forest, erosion, quarantine, ...)
│   ├── world.json              # App metadata, controls, upstream credit, optional Keepwork projectId
│   ├── .paraignore             # Unified publish exclusions (Keepwork WorldShare, /worldapp pack, pack_worlds.py)
│   ├── preview.jpg             # 16:9 in-engine showcase screenshot
│   ├── blockWorld.lastsave/    # Minimal stage + powered CodeBlock `worldapp_main` running `include("app/main.lua")`
│   ├── assets/                 # World-local .glb models, textures, audio, geodata, LICENSE_UPSTREAM.txt
│   ├── app/                    # Modular NPL scripts (main.lua, config.lua, game.lua, visuals.lua, shaders.lua, ui.lua, audio.lua)
│   └── test/game_test.lua      # Headless NPL regression tests (fengari)
├── shared/lib/                 # Shared runtime helpers (app_runtime.lua, glb_loader.lua, sfx.lua)
├── tools/
│   ├── new_world_app.py        # Scaffold a new self-contained world app
│   ├── pack_worlds.py          # Sync shared libs, pack portable .zip archives, update catalog & verify
│   ├── pack_scene3d.py         # Package the Scene3D examples studio
│   └── run_local_portal.ps1    # Launch local WebParacraft (:8088) mounting worlds/ live + portal at /demos/
└── docs/                       # GitHub Pages portal, catalog.json, previews/, videos/, dist/<slug>.zip
```

---

## Find, Build, Test & Run Workflow

Authoring rules and conventions are defined in [`.agents/skills/paracraft-world-app/SKILL.md`](../.agents/skills/paracraft-world-app/SKILL.md) and `ParacraftDemoWorlds/AGENTS.md`.

### 1. Live Iteration in Desktop Paracraft (`paracraft-cli`)

1. Start Desktop Paracraft with HTTP CLI enabled on `127.0.0.1:8099` (from the sibling `ParaWorld` checkout):
   ```bat
   cd ..\ParaEngine\ParaWorld
   bin\paracraft-cli-530.bat
   ```
   Wait until `GET http://127.0.0.1:8099/ajax/paracraft_cli?action=health` reports `worldEntered: true`.
2. Open any demo world directly from disk (no copying into `DesignHouse/`):
   ```json
   POST http://127.0.0.1:8099/ajax/paracraft_cli
   {"action": "open_world", "params": {"path": "C:/lxzsrc/ParacraftDemoWorlds/worlds/<slug>"}}
   ```
3. After editing `worlds/<slug>/app/*.lua`, hot-reload in place without reopening the world:
   ```json
   {"action": "run_command", "params": {"command": "/worldapp reload"}}
   ```
4. Inspect logs (`GET ?action=tail_log`), run NPL verification (`run_npl_code`), and capture visual evidence (`screenshot`).

### 2. Local WebParacraft Portal (`:8088`)

Mount `ParacraftDemoWorlds/worlds/` directly into `NPLRuntimeUnified`'s local WebParacraft server (`scripts/serve_webparacraft.py`) with live disk refresh:

```powershell
# From C:\lxzsrc\ParacraftDemoWorlds
.\tools\run_local_portal.ps1
```

Or invoke `scripts/serve_webparacraft.py` directly from `NPLRuntimeUnified`:

```sh
python -u scripts/serve_webparacraft.py --port 8088 --host 127.0.0.1 \
  --searchroot "C:/lxzsrc/ParaEngine/ParaWorld" \
  --worldroot "C:/lxzsrc/ParacraftDemoWorlds/worlds" \
  --worldmount "worlds/DemoWorlds" \
  --portal-dir "C:/lxzsrc/ParacraftDemoWorlds/docs"
```

Open `http://127.0.0.1:8088/demos/` (or directly `http://127.0.0.1:8088/npl/webparacraft/index.html?searchroot=C:/lxzsrc/ParaEngine/ParaWorld/&searchpath=script/&world=worlds/DemoWorlds/<slug>`).

### 3. Headless NPL Tests & Packaging

Run from `ParacraftDemoWorlds`:

```powershell
# Run headless NPL simulation test for a single world
npx --yes --package fengari-node-cli fengari worlds\<slug>\test\game_test.lua

# Run all world tests
foreach ($t in Get-ChildItem worlds\*\test\*_test.lua) { npx --yes --package fengari-node-cli fengari $t.FullName }

# Pack portable .zip archives under docs/dist/ and verify manifests & catalog
python tools/pack_worlds.py --verify

# Optional: stage a clean copy into ParaWorld/worlds/DesignHouse/ for Keepwork pid publishing
python tools/pack_worlds.py --stage <slug> --designhouse C:/lxzsrc/ParaEngine/ParaWorld/worlds/DesignHouse
```

### 4. Deep Links & Online Playback

- **WebParacraft (`.zip`):** `https://webparacraft.keepwork.com/?worldfile=https://lixizhi.github.io/ParacraftDemoWorlds/dist/<slug>.zip`
- **Desktop Paracraft:** `paracraft://cmd/loadworld/https://lixizhi.github.io/ParacraftDemoWorlds/dist/<slug>.zip`
