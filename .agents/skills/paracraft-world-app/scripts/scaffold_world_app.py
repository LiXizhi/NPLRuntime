#!/usr/bin/env python3
"""Zero-dependency scaffolder for Self-Contained Paracraft World Apps.

Creates worlds/<slug>/ with world.json, .paraignore, AGENTS.md, README.md,
minimal Paracraft world files (copied from --template-world if supplied),
modular app/*.lua (Scene3D + headless game.lua + MCML2 UI + audio), and test/game_test.lua.
"""
import argparse
import json
import os
import re
import shutil
import sys

DEFAULT_PARAIGNORE = """# Paracraft publish & packaging ignore rules (.paraignore)
# Honored by Keepwork WorldShare publish (pid), /worldapp pack, and pack_world_app.py

.git/
.codeblock/
.vscode/
.DS_Store
Thumbs.db
backups/
stats/

# Dev-only tests, docs & scratch files
test/
docs/
dist/
AGENTS.md
README.md
*.bak
*.tmp
*.log
*.writing
"""

STARTER_AGENTS_MD = """# {title} — Paracraft World App (`{slug}`)

This folder is a **Self-Contained Paracraft World App** (NPL + `Scene3D` + MCML2 UI).

## AI Skill & Official Reference
- **Built-in Paracraft CLI Wiki:** Call `read_official_wiki({{path:"world-app.md"}})` (and `scene3d.md`, `index.md`) via the `paracraft_cli` MCP tool or `POST http://127.0.0.1:8099/ajax/paracraft_cli` with `{{"action":"read_official_wiki","params":{{"path":"world-app.md"}}}}`.
- **Agent Skill (`paracraft-world-app`, includes `references/paracraft-cli.md`):**
  - https://github.com/LiXizhi/ParacraftDemoWorlds/tree/main/.agents/skills/paracraft-world-app
  - https://github.com/LiXizhi/NPLRuntime/tree/unified-crossplatform/.agents/skills/paracraft-world-app

## Editing & Testing Loop
1. Keep pure simulation logic in `app/game.lua` (no engine globals) so `test/game_test.lua` runs headlessly via `fengari`.
2. Keep `Scene3D` visuals in `app/visuals.lua`, MCML2 HUD in `app/ui.lua`, audio in `app/audio.lua`, and lifecycle glue in `app/main.lua`.
3. Never put game logic inside the bootstrap CodeBlock (`worldapp_main`); it must stay `include("app/main.lua")`.
4. Hot-reload live in Desktop `paracraft-cli`: `/worldapp reload`.
5. Control Keepwork `pid` & `.zip` publish exclusions in `.paraignore`.
"""

STARTER_README_MD = """# {title}

{tagline}

## Controls
- `A` / `D` or `Left` / `Right`: Move
- `Space`: Action / Start
- `R`: Restart

## Run Locally
- **Desktop Paracraft:** `/loadworld <path-to-this-folder>`
- **Local WebParacraft:** Mount the parent `worlds/` directory via `serve_webparacraft.py --worldroot <worlds-dir>` and open `?world=worlds/DemoWorlds/{slug}`.
"""

STARTER_CONFIG_LUA = """-- Tunable constants for {title}
return {{
    title = "{title}",
    arenaRadius = 14,
    playerSpeed = 10,
}}
"""

STARTER_GAME_LUA = """-- Pure headless simulation for {title} (zero engine globals -> unit testable)
local M = {{}}

function M.new(cfg)
    cfg = cfg or {{ arenaRadius = 14, playerSpeed = 10 }}
    return {{
        cfg = cfg,
        phase = "title",
        time = 0,
        score = 0,
        bestScore = 0,
        px = 0,
        pz = 0,
    }}
end

function M.start(state)
    state.phase = "playing"
    state.time = 0
    state.score = 0
    state.px = 0
    state.pz = 0
end

function M.step(state, input, dt)
    dt = math.min(math.max(dt or 0.016, 0.001), 0.05)
    if state.phase ~= "playing" then
        if input and input.start then M.start(state) end
        return
    end
    state.time = state.time + dt
    local mx = (input and input.right and 1 or 0) - (input and input.left and 1 or 0)
    state.px = math.max(-state.cfg.arenaRadius, math.min(state.cfg.arenaRadius, state.px + mx * state.cfg.playerSpeed * dt))
    state.score = math.floor(state.time * 10)
    if state.score > state.bestScore then state.bestScore = state.score end
end

return M
"""

STARTER_VISUALS_LUA = """-- Scene3D visuals for {title}
local M = {{}}

function M.build(scene, cfg)
    scene:environment("#87ceeb", "#4b5563", 0.35)
    local floor = scene:box(cfg.arenaRadius * 2.2, 0.4, cfg.arenaRadius * 2.2,
        scene:physical({{color = "#1f2937", roughness = 0.65, metalness = 0.1}})):position(0, -0.2, 0)
    local player = scene:sphere(0.65, scene:physical({{color = "#f59e0b", roughness = 0.25, clearcoat = 0.8}})):position(0, 0.65, 0)
    return {{ floor = floor, player = player }}
end

function M.sync(vis, state)
    vis.player:position(state.px, 0.65 + math.abs(math.sin(state.time * 4)) * 0.25, state.pz)
end

return M
"""

STARTER_UI_LUA = """-- MCML2 HUD for {title}
local M = {{}}

function M.create(title, onAction)
    local env = {{
        title = title,
        status = "Press SPACE or click Start",
        scoreText = "SCORE 0",
        showOverlay = true,
        onStartClick = function() onAction("start") end,
    }}
    local markup = [[
<div style="position:relative;width:100%;height:100%;background:transparent;">
  <div style="position:absolute;left:16px;top:14px;padding:8px 14px;background-color:#0f172acc;border-radius:10px;color:#f8fafc;font-size:15px;font-weight:bold;">
    <%=scoreText%>
  </div>
  <pe:if condition="<%=showOverlay%>">
    <div style="position:absolute;left:50%;top:36%;margin-left:-160px;width:320px;padding:20px;background-color:#0f172ae6;border-radius:14px;color:#f8fafc;text-align:center;">
      <div style="font-size:22px;font-weight:bold;color:#fbbf24;margin-bottom:8px;"><%=title%></div>
      <div style="font-size:13px;color:#cbd5e1;margin-bottom:16px;"><%=status%></div>
      <input type="button" value="PLAY" onclick="onStartClick" style="width:120px;height:36px;background-color:#f59e0b;color:#111827;font-weight:bold;border-radius:8px;" />
    </div>
  </pe:if>
</div>
]]
    local wnd = window(markup, "_fi", 0, 0, 0, 0, 18, env)
    return {{ wnd = wnd, env = env, lastSig = "" }}
end

function M.sync(ui, state)
    local sig = state.phase .. ":" .. tostring(state.score)
    if sig == ui.lastSig then return end
    ui.lastSig = sig
    ui.env.scoreText = "SCORE " .. tostring(state.score) .. "  |  BEST " .. tostring(state.bestScore)
    ui.env.showOverlay = (state.phase ~= "playing")
    if ui.wnd then ui.wnd:Refresh(0) end
end

return M
"""

STARTER_AUDIO_LUA = """-- Reactive audio helper for {title}
local M = {{}}
function M.playStart()
    if playNote then playNote("1", 0.1) end
end
return M
"""

STARTER_MAIN_LUA = """-- World App entry point for {title} (loaded by bootstrap CodeBlock `worldapp_main`)
local Config = include("app/config.lua")
local Game = include("app/game.lua")
local Visuals = include("app/visuals.lua")
local UI = include("app/ui.lua")
local Audio = include("app/audio.lua")

local _ParaCamera = commonlib and commonlib.getfield and commonlib.getfield("ParaCamera")
local state = Game.new(Config)
local origin = {{ 19200.5, 5.0, 19200.5 }}
if GameLogic and GameLogic.GetPlayer then
    local p = GameLogic.GetPlayer()
    if p and p.GetPosition then
        local px, py, pz = p:GetPosition()
        origin = {{ px, py, pz }}
    end
end

cmd("/hide quickselectbar")
local scene = createScene3D({{ name = "{slug}", origin = origin, unit = 1 }})
local vis = Visuals.build(scene, Config)
local pendingStart = false
local ui = UI.create(Config.title, function(act)
    if act == "start" then pendingStart = true end
end)

local camAttr = _ParaCamera and _ParaCamera.GetAttributeObject and _ParaCamera.GetAttributeObject()
local function updateCamera()
    local p = GameLogic and GameLogic.GetPlayer and GameLogic.GetPlayer()
    if p and p.SetPosition then p:SetPosition(origin[1], origin[2] - 0.5, origin[3]) end
    if camAttr then
        camAttr:SetField("EnableBlockCollision", false)
        camAttr:SetField("BlockInput", true)
    end
    if _ParaCamera and _ParaCamera.SetEyePos then
        _ParaCamera.SetEyePos(16, 0.48, -math.pi * 0.5)
    end
end

registerStopEvent(function()
    if camAttr then
        camAttr:SetField("EnableBlockCollision", true)
        camAttr:SetField("BlockInput", false)
    end
    cmd("/show quickselectbar")
end)

scene:onUpdate(function(t, dt)
    local startNow = pendingStart or isKeyPressed("space")
    pendingStart = false
    if startNow and state.phase ~= "playing" then Audio.playStart() end
    Game.step(state, {{
        left = isKeyPressed("a") or isKeyPressed("left"),
        right = isKeyPressed("d") or isKeyPressed("right"),
        start = startNow,
    }}, dt)
    Visuals.sync(vis, state)
    UI.sync(ui, state)
    updateCamera()
end)
"""

STARTER_TEST_LUA = """-- Headless logic test for {slug}
local root = debug.getinfo(1, "S").source:match("^@?(.*[/\\\\])") or "./"
local Config = dofile(root .. "../app/config.lua")
local Game = dofile(root .. "../app/game.lua")

local s = Game.new(Config)
assert(s.phase == "title")
Game.step(s, {{ start = true }}, 0.016)
assert(s.phase == "playing")
for _ = 1, 60 do
    Game.step(s, {{ right = true }}, 1 / 60)
end
assert(s.px > 0 and s.score >= 9)
print("{slug} logic test passed")
"""

MINIMAL_WORLDCONFIG = """-- Auto generated by scaffold_world_app.py
type = lattice
TileSize = 533.333333
(0,0) = flat.txt
"""

MINIMAL_FLAT_TXT = """-- Auto generated flat terrain descriptor
Height = 0.000000
"""

MINIMAL_TAG_XML = """<pe:mcml><pe:world name="{title}" create_date="2027-01-01" world_generator="superflat" block_size="1" /></pe:mcml>
"""


def slugify(raw: str) -> str:
    s = re.sub(r"[^a-z0-9-]+", "-", raw.strip().lower()).strip("-")
    if not s:
        raise ValueError("Invalid slug")
    return s


def write_text(path: str, content: str):
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with open(path, "w", encoding="utf-8", newline="\n") as fh:
        fh.write(content)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("slug", help="Kebab-case world folder name (e.g. my-arcade-game)")
    parser.add_argument("--title", default="", help="Human-readable game title")
    parser.add_argument("--tagline", default="A Self-Contained Paracraft World App built with Scene3D.", help="Short summary")
    parser.add_argument("--genre", default="Arcade", help="Genre tag (Arcade, Racing, Action, Sandbox)")
    parser.add_argument("--out", default="./worlds", help="Output parent directory (default: ./worlds)")
    parser.add_argument("--template-world", default="", help="Optional base Paracraft world directory with blockWorld.lastsave/")
    parser.add_argument("--force", action="store_true", help="Overwrite existing destination folder")
    args = parser.parse_args()

    slug = slugify(args.slug)
    title = args.title.strip() or slug.replace("-", " ").title()
    dest = os.path.abspath(os.path.join(args.out, slug))

    if os.path.exists(dest):
        if not args.force:
            raise SystemExit(f"Destination already exists: {dest} (pass --force to overwrite)")
        shutil.rmtree(dest)

    if args.template_world:
        tpl = os.path.abspath(args.template_world)
        if not os.path.isdir(tpl):
            raise SystemExit(f"Template world directory not found: {tpl}")
        shutil.copytree(tpl, dest)
        tag_path = os.path.join(dest, "tag.xml")
        if os.path.isfile(tag_path):
            with open(tag_path, "r", encoding="utf-8", errors="replace") as fh:
                xml = fh.read()
            safe_title = title.replace('"', "")
            safe_desc = args.tagline.replace('"', "")
            xml = re.sub(r'name="[^"]*"', f'name="{safe_title}"', xml, count=1)
            xml = re.sub(r'desc="[^"]*"', f'desc="{safe_desc}"', xml, count=1)
            write_text(tag_path, xml)
    else:
        os.makedirs(dest, exist_ok=True)
        write_text(os.path.join(dest, "worldconfig.txt"), MINIMAL_WORLDCONFIG)
        write_text(os.path.join(dest, "flat.txt"), MINIMAL_FLAT_TXT)
        write_text(os.path.join(dest, "tag.xml"), MINIMAL_TAG_XML.format(title=title))
        write_text(os.path.join(dest, "revision.xml"), "1\n")

    manifest = {
        "schemaVersion": 1,
        "id": f"paracraft.app.{slug.replace('-', '_')}",
        "slug": slug,
        "title": title,
        "tagline": args.tagline,
        "genre": args.genre,
        "projectId": None,
        "entry": "app/main.lua",
        "ignoreFile": ".paraignore",
        "cover": "preview.jpg",
        "controls": ["A/D or Left/Right: Move", "Space: Start / Action", "R: Restart"],
        "tags": [args.genre.lower(), "scene3d", "world-app"],
    }

    write_text(os.path.join(dest, "world.json"), json.dumps(manifest, indent=2, ensure_ascii=False) + "\n")
    write_text(os.path.join(dest, ".paraignore"), DEFAULT_PARAIGNORE)
    write_text(os.path.join(dest, "AGENTS.md"), STARTER_AGENTS_MD.format(title=title, slug=slug))
    write_text(os.path.join(dest, "README.md"), STARTER_README_MD.format(title=title, tagline=args.tagline, slug=slug))
    write_text(os.path.join(dest, "app", "config.lua"), STARTER_CONFIG_LUA.format(title=title))
    write_text(os.path.join(dest, "app", "game.lua"), STARTER_GAME_LUA.format(title=title))
    write_text(os.path.join(dest, "app", "visuals.lua"), STARTER_VISUALS_LUA.format(title=title))
    write_text(os.path.join(dest, "app", "ui.lua"), STARTER_UI_LUA.format(title=title))
    write_text(os.path.join(dest, "app", "audio.lua"), STARTER_AUDIO_LUA.format(title=title))
    write_text(os.path.join(dest, "app", "main.lua"), STARTER_MAIN_LUA.format(title=title, slug=slug))
    write_text(os.path.join(dest, "test", "game_test.lua"), STARTER_TEST_LUA.format(slug=slug))

    print(f"Scaffolded Paracraft World App at: {dest}")
    if not args.template_world:
        print("Note: Pass --template-world <base_world_dir> or open in Paracraft to attach a powered `worldapp_main` CodeBlock.")


if __name__ == "__main__":
    main()
