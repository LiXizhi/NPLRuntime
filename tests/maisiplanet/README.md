# 麦思星球（MSPlanet）启动与回归测试

**官网**　[https://xq.maseai.com/](https://xq.maseai.com/)

**正式世界**　Keepwork 项目 `4108584`

麦思星球是基于 Paracraft 的独立 App 和 3D 世界。玩家可以找 NPC 接任务、参加小游戏训练、培养抱抱龙，还可以在百科里选题，和抱抱龙一起探索答案。

当 Paracraft 改动世界加载、移动端触控、内嵌网页、NPL 消息或存档时，可用麦思星球复测从世界进入网页、完成互动、返回世界的全过程。项目 `530` 用于通用引擎调试，麦思星球的端到端验收使用独立 App 和项目 `4108584`。

## 快速运行

从引擎仓库根目录运行。默认在浏览器中打开官网。`--login` 打开 App 使用的登录页，`--wiki` 直接打开百科。

```bash
python tests/maisiplanet/launch_maisiplanet.py
python tests/maisiplanet/launch_maisiplanet.py --login
python tests/maisiplanet/launch_maisiplanet.py --wiki
```

检查已部署版本只需要 Python 3、Playwright、Chromium 和网络。首次运行先安装依赖。

```bash
python -m pip install playwright
python -m playwright install chromium
python tests/maisiplanet/launch_maisiplanet.py --check
```

脚本在独立浏览器环境中打开官网，点击「立即下载」并验证平台选项，再从访客入口打开百科、检查题卡并点开一道题。检查停在对话开始前，不下载安装包。失败时返回非零退出码。截图保存在 `build/maisiplanet/`。

## 在本地引擎中加载麦思星球

按[构建指南](../../README.md)准备桌面客户端和 ParaWorld 后，选择对应平台的命令启动项目 `4108584`。进入世界后，先检查能否移动，再打开抱抱龙百科、选择问题、关闭面板，确认操作能回到世界。

| 平台 | 在引擎仓库根目录运行 |
|---|---|
| Windows | `.\build_win32.bat run auto 4108584` |
| macOS / Linux | `./build_linux.sh run auto 4108584` |

测试 Web 版时，按 [Web 开发指南](../../docs/web-dev-workflow.md) 准备 WASM 与 ParaWorld，再在 Windows PowerShell 中运行以下命令。以上本地入口使用 Paracraft 通用外壳，App 登录与原生消息仍需独立验证。

```powershell
.\scripts\dev_web.ps1 run -SearchRoot "C:/lxzsrc/ParaEngine/ParaWorld/" -SearchPath "script/" -ProjectId "4108584"
```

## 入口与代码位置

下列路径以 `NPLRuntimeUnified/` 为起点，假设各仓库位于同一父目录。

| 层级 | 入口与排查位置 |
|---|---|
| 产品入口 | [官网](https://xq.maseai.com/)的 `#proxy-iframe` 加载麦思仓库中的 `maisi/maisi/msplanet_frontpage.md`。下载面板加载 `maisi/maisi/webgames/data/download.md`。 |
| Android App | `../msplanet-android/app/src/main/java/com/maseai/msplanet/MainActivity.kt` 加载 `ms_games_login`。正式项目号见 `ms_games_login.md` 的 `DEFAULT_PROJECT_ID`。 |
| 世界与引擎 | 本机世界示例位于 `../ParaEngine/ParaWorld/worlds/DesignHouse/_shared/ryan/麦思星球/`。在 `.codeblock/` 查找 `BaoBaoLong`、`TaskBtn` 和 `TasksManager` 的 NPL（Neural Parallel Language）脚本。公共网页入口位于 `../ParaEngine/ParaWorld/script/apps/Aries/Creator/Game/Tasks/MiniGame/MiniGamePage.lua`。 |
| 网页与题库 | [麦思仓库](https://git.keepwork.com/maisi/maisi)的本机目录为 `../maisi/maisi/maisi/`。页面位于 `webgames/data/`，宿主调试方法见该仓库的 `docs/minigame_proxy_debug_guide.md`。 |

## 可重复执行的玩家流程

| 编号 | 操作 | 通过条件 |
|---|---|---|
| MS-01 官网与启动 | 打开官网，检查页面所列的产品入口。冷启动独立 App，用测试账号进入世界，再切到后台并恢复。 | 官网可访问，入口与标注一致。App 进入正确世界，恢复后能移动、点击、打开和关闭面板。 |
| MS-02 新手与任务 | 分别打开教学 `newuser` 和任务面板 `dragon_main` → `dragon_task`。测试图片加载失败、任务延迟、空列表和重新读取。让孵化任务排在普通任务之前，点击普通任务的「前往」。 | 缺图仍有文字引导。空任务有说明和重试入口。跳转目标与所点任务一致，回到世界后能继续操作。 |
| MS-03 抱抱龙百科 | 从抱抱龙按钮和任务面板分别进入 `wiki_dashboard`，搜索「蓝天」。在测试环境模拟题库超时，再恢复网络重试。 | 首屏能选题。同步失败时可看内置问题，旧记录不被覆盖。重试后能搜到完整题库并带着原问题进入 `characterAI`。 |
| MS-04 对话与查词 | 分别用文字、语音输入和实时语音解释问题。打开工具箱里的百度百科，切换词条，再关闭工具。 | 有效评分只计算一次，零分与缺少评分有明确反馈。外页失败时仍可重试或复制链接。返回后保留问题和进度。 |
| MS-05 完成与重进 | 在测试环境完成一次百科任务，返回世界，核对任务状态和知识豆，再退出重进并打开历史。 | 探索记录和任务状态一致。重放历史不会重复发奖。单独玩「星球挑战」不会结算世界任务。 |

## 浏览器复测与结果维护

若本机有麦思仓库及配套测试，从引擎仓库根目录运行以下命令。默认查找同级的 `../maisi/`，也可以用 `--maisi-root` 指定麦思仓库根目录。测试分别调用该仓库 `maisi/maisi/功能测试记录/麦思星球-抱抱龙百科/测试Case/` 下的 `wiki.py` 和 `feedback.py`，详细用例见同目录的 `README.md`。后者默认使用 Edge，也可设置环境变量 `BROWSER_CHANNEL=chrome` 使用本机 Chrome。

```powershell
python tests/maisiplanet/launch_maisiplanet.py --check-local
```

浏览器脚本使用模拟的世界消息、评分和语音字幕。独立 App 的登录、模型实际评分、设备返回键、云端同步与奖励到账需要真机复测。

每轮按用例编号记录日期、设备、App 与引擎版本、世界版本、复现步骤、实际结果和脱敏截图。将浏览器模拟、公开接口和真机结果分开记录，未测项目标为待测。新反馈可在相应流程下补充回归步骤，并将详细结果存入麦思仓库同目录的 `测试结果/`。
