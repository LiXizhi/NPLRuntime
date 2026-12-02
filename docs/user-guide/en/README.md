# NPLRuntime & WebParacraft Runtime Guide (English Edition)

> Language: [简体中文 (`../zh/README.md`)](../zh/README.md) | **English** · [Master Guide (`paraworld`)](../../../../ParaEngine/paraworld/docs/user-guide/README.md)

## 1. Native Multi-Backend Desktop Launch (macOS / Windows / Linux)

- **macOS (Metal / OpenGL)** — canonical binary `build/mac/bin/Paracraft.app`:
  ```bash
  ./build_linux.sh client
  ./build_linux.sh run auto 530
  ```
- **Windows (D3D12 / Vulkan / D3D11 / OpenGL)** — canonical binary `build-win64/bin/ParaEngineClient.exe`:
  ```bat
  build_win32.bat
  build_win32.bat run auto 530
  ```
- **Unfocused Full-FPS Mode**: Run `/clicktocontinue off` inside a world to keep full ~60 FPS rendering while unfocused.

## 2. WebParacraft (WebAssembly) Zero-Bundle Local Disk Run

```bash
SEARCHROOT=/Users/mac/lxzsrc/ParaEngine/paraworld scripts/dev_web.sh serve
# Open in a WebGL2 browser:
# http://127.0.0.1:8088/npl/webparacraft/index.html?searchroot=/Users/mac/lxzsrc/ParaEngine/paraworld/&searchpath=script/&pid=530
```

### Load a saved world and check the cache

Find `worlds/DesignHouse/<directory>/tag.xml` under the asset root. Set `world=worlds/DesignHouse/<directory>` and include that directory in the filter, for example `searchpath=script/,worlds/DesignHouse/ReleaseQA/`. Use the directory name in the URL. In the browser test, `ReleaseQA` opened a world whose display name was `GuideQA02`. If the log says `does not exist. A default world is used instead`, check the directory and filter first.

Refresh after editing a loose script. In the Chrome cache test, an unchanged WASM returned HTTP 304 on restart. After the engine and script were replaced, the WASM returned HTTP 200 and the script returned its new content. Check the network response and the script’s behavior separately.

## 3. Paracraft 8-Branch Knowledge Tree

- [01. Interface, Themes & Settings](../../../../ParaEngine/paraworld/docs/user-guide/en/01-interface-and-settings/index.md)
- [02. World Building, Inventory & BMax](../../../../ParaEngine/paraworld/docs/user-guide/en/02-world-building-and-bmax/index.md)
- [03. CodeBlock, Blockly & Slash Commands](../../../../ParaEngine/paraworld/docs/user-guide/en/03-codeblock-and-commands/index.md)
- [04. MovieBlock & Multi-Track Animation](../../../../ParaEngine/paraworld/docs/user-guide/en/04-movie-and-animation/index.md)
- [05. Physics Vehicles & Contraption Workshop](../../../../ParaEngine/paraworld/docs/user-guide/en/05-vehicles-and-contraptions/index.md)
- [06. Nature Ecology, Field Journal & Weather](../../../../ParaEngine/paraworld/docs/user-guide/en/06-environment-and-nature/index.md)
- [07. AI Companions & 3D Hall of Wisdom](../../../../ParaEngine/paraworld/docs/user-guide/en/07-ai-companions-and-digital-human/index.md)
- [08. Asset Mall, Save/Export & Multiplayer](../../../../ParaEngine/paraworld/docs/user-guide/en/08-community-mall-and-multiplayer/index.md)
