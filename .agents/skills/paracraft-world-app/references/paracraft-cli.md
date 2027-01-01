# Invoking `paracraft-cli` (MCP, Direct Desktop HTTP, and WASM)

`paracraft-cli` is **not** a standalone shell binary on `PATH`—it is an action dispatcher built into Paracraft itself. Every action (`read_official_wiki`, `open_world`, `run_command`, `run_npl_code`, `scene3d`, `screenshot`, `tail_log`, etc.) uses the exact same `{ "action": "...", "params": { ... } }` payload across all three transports.

## 1. Choose Your Transport

| Environment | How to call `paracraft-cli` |
| --- | --- |
| **Keepwork MCP connected** (AIChat, MCP-enabled IDE/CLI) | Call the **`paracraft_cli` MCP tool** with `{ "action": "<name>", "params": { ... } }` (optional `clientId` when multiple clients are open). Keepwork's MCP hub runs on port `8089` / stdio. |
| **Desktop Paracraft without MCP** (Claude Code, Codex, Cursor, Antigravity, terminal scripts) | Send HTTP directly to **`http://127.0.0.1:8099/ajax/paracraft_cli`** (`GET ?action=health` or `POST` JSON `{"action": "...", "params": {...}}`). No MCP server required. |
| **WebParacraft (WASM)** | WASM cannot bind a TCP port. Send `{ type: "paracraft-cli", action, params }` via `iframe.contentWindow.postMessage(...)` and listen for `paracraft-cli-reply`. |

## 2. Launching Desktop Paracraft with HTTP CLI Enabled (`:8099`)

Passing `debug="main"` starts Paracraft's embedded NPL HTTP server on `127.0.0.1:8099` (or the next free port when `--new-instance` is used):

- **From a `ParaWorld` source checkout (recommended for dev):**
  ```powershell
  # Windows (stops stale :8099 instance and launches Project 530 with HTTP CLI on :8099)
  .\bin\paracraft-cli-530.bat
  # Keep existing clients and pick the next free port:
  .\bin\paracraft-cli-530.bat --new-instance
  ```
  ```sh
  # macOS / Linux
  ./bin/paracraft-cli-530.sh
  ```
- **From an installed Desktop Paracraft client (no source checkout):**
  ```powershell
  & "C:\Paracraft\bin64\ParaEngineClient.exe" mc="true" debug="main" noupdate="true" world="C:/path/to/worlds/<slug>"
  ```

## 3. Direct HTTP Request Format (`http://127.0.0.1:8099/ajax/paracraft_cli`)

All responses are JSON: `{ "ok": true, "action": "...", "clientId": "...", "result": { ... } }`.

### Check Health & Recent Logs (`GET`)
```sh
# curl (macOS / Linux / Git Bash)
curl -s "http://127.0.0.1:8099/ajax/paracraft_cli?action=health"
curl -s "http://127.0.0.1:8099/ajax/paracraft_cli?action=tail_log"
```
```powershell
# Windows PowerShell
Invoke-RestMethod "http://127.0.0.1:8099/ajax/paracraft_cli?action=health"
Invoke-RestMethod "http://127.0.0.1:8099/ajax/paracraft_cli?action=tail_log"
```
Wait for `result.worldEntered == true` before sending world actions.

### Read Built-In Official Wiki (`read_official_wiki`)
```sh
curl -s -X POST "http://127.0.0.1:8099/ajax/paracraft_cli" \
  -H "Content-Type: application/json" \
  -d '{"action":"read_official_wiki","params":{"path":"world-app.md"}}'
```
```powershell
$body = @{ action = "read_official_wiki"; params = @{ path = "world-app.md" } } | ConvertTo-Json -Depth 5
(Invoke-RestMethod "http://127.0.0.1:8099/ajax/paracraft_cli" -Method Post -ContentType "application/json" -Body $body).result.content
```
Useful wiki paths: `index.md`, `world-app.md`, `scene3d.md`, `creation.md`, `physics.md`, `code-block.md`, `world-management.md`.

### Open an External World Folder (`open_world`)
Pass `path` (an absolute directory path with forward slashes) or `projectId` (numeric Keepwork `pid`):
```sh
curl -s -X POST "http://127.0.0.1:8099/ajax/paracraft_cli" \
  -H "Content-Type: application/json" \
  -d '{"action":"open_world","params":{"path":"C:/path/to/worlds/my-game"}}'
```

### Hot-Reload or Pack a World App (`run_command`)
```sh
# Hot-reload app/*.lua without reopening the world
curl -s -X POST "http://127.0.0.1:8099/ajax/paracraft_cli" \
  -H "Content-Type: application/json" \
  -d '{"action":"run_command","params":{"command":"/worldapp reload"}}'

# Pack a .paraignore-filtered portable .zip from inside the engine
curl -s -X POST "http://127.0.0.1:8099/ajax/paracraft_cli" \
  -H "Content-Type: application/json" \
  -d '{"action":"run_command","params":{"command":"/worldapp pack"}}'
```

### Run Native NPL Snippets (`run_npl_code`)
```powershell
$body = @{ action = "run_npl_code"; params = @{ code = "return GameLogic.GetWorldDirectory();" } } | ConvertTo-Json -Depth 5
Invoke-RestMethod "http://127.0.0.1:8099/ajax/paracraft_cli" -Method Post -ContentType "application/json" -Body $body
```

### Inspect Scene3D & Capture Screenshots (`scene3d`, `screenshot`)
```sh
# List active Scene3D scenes (verify zero leaked scenes across reloads)
curl -s -X POST "http://127.0.0.1:8099/ajax/paracraft_cli" \
  -H "Content-Type: application/json" \
  -d '{"action":"scene3d","params":{"operation":"list"}}'

# Capture GPU backbuffer JPEG (returns base64 in result.dataBase64)
curl -s -X POST "http://127.0.0.1:8099/ajax/paracraft_cli" \
  -H "Content-Type: application/json" \
  -d '{"action":"screenshot","params":{"width":1280,"height":720}}'
```

## 4. Common Actions Cheat Sheet

| Action | Key `params` | Purpose |
| --- | --- | --- |
| `health` | `{}` | Verify `worldEntered`, `worldPath`, `pid`, `nplPort`, `platform` |
| `read_official_wiki` | `{"path":"world-app.md"}` | Read bundled official Paracraft docs (`index.md` lists all 14 pages) |
| `open_world` | `{"path":"..."}` or `{"projectId":530}` | Open a local world folder or Keepwork Project ID |
| `run_command` | `{"command":"/worldapp reload"}` | Execute any Paracraft slash command (`/worldapp reload\|pack\|info`, `/time`, `/save`) |
| `run_npl_code` | `{"code":"..."}` | Execute native NPL diagnostics/assertions in the live client |
| `tail_log` | `{"lines":20}` | Read recent `log.txt` lines to verify zero `|error|` lines |
| `scene3d` | `{"operation":"list\|inspect\|control\|raycast"}` | Inspect nodes/triangles/draws, step simulation, or raycast `Scene3D` |
| `screenshot` | `{"width":1280,"height":720}` | Capture backbuffer JPEG (base64 in `result.dataBase64`) |
| `camera_capture` | `{"eye":[x,y,z],"lookat":[x,y,z]}` | Capture from an offscreen camera without moving the player |
| `world_files` | `{"operation":"list\|read\|write","path":"..."}` | Read/write world-local files with optimistic conflict checks |
| `world_docs` | `{"operation":"init\|update"}` | Maintain world-local `AGENTS.md` and `docs/*.md` memory |
| `analyze_world` | `{}` | Inventory CodeBlocks, movies, signs, and modules |
| `capability_catalog` | `{}` | Discover all actions and schemas supported by the running build |

> **Tip:** Do not automate `http://127.0.0.1:8099/console` with Playwright or a browser driver for routine debugging—always call `/ajax/paracraft_cli` (`run_npl_code`, `tail_log`, `screenshot`, `scene3d`) directly.
