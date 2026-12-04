# NPLRuntime & WebParacraft 跨平台运行指南（中文版）

> 语言切换：**简体中文** | [English (`../en/README.md`)](../en/README.md) · [产品与测试总纲 (`paraworld`)](../../../../ParaEngine/paraworld/docs/user-guide/README.md)

## 1. 桌面端多渲染后端运行（macOS / Windows / Linux）

- **macOS（Metal / OpenGL）**：规范构建产物 `build/mac/bin/Paracraft.app`
  ```bash
  ./build_linux.sh client
  ./build_linux.sh run auto 530
  ```
- **Windows（D3D12 / Vulkan / D3D11 / OpenGL）**：规范构建产物 `build-win64/bin/ParaEngineClient.exe`
  ```bat
  build_win32.bat
  build_win32.bat run auto 530
  ```
- **后台失焦满帧模式**：进入世界后执行 `/clicktocontinue off` 可保持约 60 FPS 全速渲染。

## 2. WebParacraft（WebAssembly）零打包本地磁盘直连

```bash
SEARCHROOT=/Users/mac/lxzsrc/ParaEngine/paraworld scripts/dev_web.sh serve
# 浏览器打开：
# http://127.0.0.1:8088/npl/webparacraft/index.html?searchroot=/Users/mac/lxzsrc/ParaEngine/paraworld/&searchpath=script/&pid=530
```

### 本地世界加载与缓存排查

要打开已有世界，先检查资源根目录下的 `worlds/DesignHouse/<目录名>/tag.xml`。在 URL 中用 `world=worlds/DesignHouse/<目录名>` 指定目录，并将该目录加入 `searchpath`，例如 `searchpath=script/,worlds/DesignHouse/ReleaseQA/`。这里使用磁盘目录名。此次浏览器用 `ReleaseQA` 打开了显示名为 `GuideQA02` 的世界。如果日志出现 `does not exist. A default world is used instead`，先核对目录和过滤条件。

修改本地脚本后刷新页面。Chrome 缓存回归中，未修改的 WASM 在重启时返回 HTTP 304；替换引擎并修改脚本后，WASM 返回 200，脚本也读到了新内容。两者可分别用网络面板和脚本实际行为检查。

## 3. Paracraft 八大主干知识树导航

- [01. 界面、主题与系统设置](../../../../ParaEngine/paraworld/docs/user-guide/zh/01-interface-and-settings/index.md)
- [02. 世界建造、背包检索与 BMax 模型](../../../../ParaEngine/paraworld/docs/user-guide/zh/02-world-building-and-bmax/index.md)
- [03. 代码方块、Blockly 与常用命令](../../../../ParaEngine/paraworld/docs/user-guide/zh/03-codeblock-and-commands/index.md)
- [04. 电影方块与多轨关键帧动画](../../../../ParaEngine/paraworld/docs/user-guide/zh/04-movie-and-animation/index.md)
- [05. 物理载具与跑酷机关工坊](../../../../ParaEngine/paraworld/docs/user-guide/zh/05-vehicles-and-contraptions/index.md)
- [06. 自然生态、动植物图鉴与环境天气](../../../../ParaEngine/paraworld/docs/user-guide/zh/06-environment-and-nature/index.md)
- [07. AI 随身伙伴与 3D 时空智者殿堂](../../../../ParaEngine/paraworld/docs/user-guide/zh/07-ai-companions-and-digital-human/index.md)
- [08. 元件商城、世界存档发布与多人联网](../../../../ParaEngine/paraworld/docs/user-guide/zh/08-community-mall-and-multiplayer/index.md)
