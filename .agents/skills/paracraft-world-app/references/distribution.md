# Distributing Paracraft World Apps

A Self-Contained Paracraft World App (`worlds/<slug>/`) supports **four** distribution paths from a single Git source tree—with `.paraignore` keeping published payloads clean and small (typically 50–250 KB).

## 1. Paracraft / Keepwork Project ID (`pid`)

Native Paracraft distribution with Keepwork discovery, remixing, and short numeric IDs:

1. **Stage a clean copy into `DesignHouse/`** (required because `Mod/WorldShare`'s `LocalService:ScanUpload` uploads real non-symlink folders under `ParaIO.GetWritablePath()`):
   ```powershell
   python scripts/pack_world_app.py --world ./worlds/<slug> --stage-designhouse "C:/lxzsrc/ParaEngine/ParaWorld/worlds/DesignHouse"
   ```
   - Automatically applies `<world>/.paraignore`.
   - If the destination already has `tag.xml` with a `kpProjectId` and `revision.xml`, preserves them so updates push to the same project ID!
2. **Upload in Paracraft Desktop:** Open the staged world and run `/upload` (or Share UI). `Mod/WorldShare` reads `.paraignore` again during `ScanUpload` & `SyncToDataSource`.
3. **Record the assigned `pid` back into Git:**
   ```powershell
   python scripts/pack_world_app.py --world ./worlds/<slug> --set-pid 123456
   ```
4. **Share 1-Click Links:**
   - **WebParacraft:** `https://webparacraft.keepwork.com/?pid=123456`
   - **Desktop Paracraft Deep Link:** `paracraft://cmd/loadworld/123456`
   - **In-Client Command:** `/loadworld 123456`
   - **Keepwork Page:** `https://keepwork.com/pbl/project/123456`

## 2. Portable `.zip` URL (GitHub Pages / jsDelivr CDN — Zero Account Required)

Works on **both** Desktop Paracraft and WebParacraft via `?worldfile=<url>` and `paracraft://cmd/loadworld/<url>`:

- **Archive layout requirement:** `System.Scene.World:LoadWorldImmediate` expects a single top-level directory `<slug>/` inside `<slug>.zip` containing `<slug>/worldconfig.txt`, `<slug>/tag.xml`, `<slug>/blockWorld.lastsave/...`, and `<slug>/app/...`.
- **CORS requirement for WebParacraft:** Browser `fetch()` requires `Access-Control-Allow-Origin: *`.
  - **Use:** GitHub Pages (`https://<user>.github.io/<repo>/dist/<slug>.zip`) or jsDelivr (`https://cdn.jsdelivr.net/gh/<user>/<repo>@main/dist/<slug>.zip`) — both send permissive CORS headers.
  - **Avoid for WebParacraft:** `https://github.com/<user>/<repo>/archive/main.zip` or GitHub Release redirect URLs (browser CORS blocks direct fetches).
- **Share 1-Click Links:**
  - **WebParacraft:** `https://webparacraft.keepwork.com/?worldfile=https://<user>.github.io/<repo>/dist/<slug>.zip`
  - **Desktop Paracraft:** `paracraft://cmd/loadworld/https://<user>.github.io/<repo>/dist/<slug>.zip`
  - **Local Drag-and-Drop:** Drag `<slug>.zip` directly onto a Paracraft Desktop window.

## 3. Local WebParacraft Development (`--worldroot`)

Avoid copying worlds into `ParaWorld/worlds/DesignHouse/` during development:

```powershell
python -u C:\lxzsrc\NPLRuntimeUnified\scripts\serve_webparacraft.py `
  --port 8088 --host 127.0.0.1 `
  --searchroot "C:/lxzsrc/ParaEngine/ParaWorld" `
  --worldroot "C:/lxzsrc/ParacraftDemoWorlds/worlds" `
  --portal-dir "C:/lxzsrc/ParacraftDemoWorlds/docs"
```

- **Live Disk URL (instant reload on edit):**
  `http://127.0.0.1:8088/npl/webparacraft/index.html?searchroot=C:/lxzsrc/ParaEngine/ParaWorld/&searchpath=script/&world=worlds/DemoWorlds/<slug>`
- **Local `.zip` E2E Test URL:**
  `http://127.0.0.1:8088/npl/webparacraft/index.html?searchroot=C:/lxzsrc/ParaEngine/ParaWorld/&searchpath=script/&worldfile=http://127.0.0.1:8088/demos/dist/<slug>.zip`

## 4. Automated GitHub Pages CI

In `.github/workflows/publish-worlds.yml`, on every push to `main`:
1. Run headless `fengari` logic tests across `worlds/*/test/*_test.lua`.
2. Run `python tools/pack_worlds.py --verify` to generate `docs/dist/<slug>.zip`, copy `preview.jpg`, and update `docs/catalog.json`.
3. Deploy `docs/` with `actions/deploy-pages` so the showcase portal and every CORS-ready `.zip` update automatically.
