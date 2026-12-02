---
name: paracraft-release-qa
description: >-
  Autonomous human-like QA and bilingual product/test documentation RSI loop for
  Paracraft Creator, NPLRuntime C++, and WebParacraft (WASM). Balances new-commit
  testing with weighted random revisits, deep-dives source code and UI panels,
  fixes safe bugs, and writes walkthroughs and QA evidence under build/paracraft-qa/.
---

# Paracraft & NPLRuntime Autonomous QA & Documentation RSI

## 基本定位与范围

- **测试范围**：Paracraft Creator、NPLRuntime C++、WebParacraft (WASM)（不含魔法哈奇）。
- **核心工具目录**：`tests/paracraft/release_qa/`（测试调度、UI 表面清册、真人输入桥接、安全提交守卫、CDN 媒体发布与报告生成工具均在此目录下，按需查看源码或 `--help` 自主调用）。
- **参考知识库**：[`../ParaEngine/paraworld/docs/user-guide/README.md`](../../../../ParaEngine/paraworld/docs/user-guide/README.md)。

## QA 产物存放

- 每轮新增的走查文档（含产品使用说明与回归用例）、报告、截图与录屏、日志、临时 QA 脚本及临时补丁，统一保存在 `NPLRuntimeUnified` 根目录下被 Git 忽略的 `build/paracraft-qa/`。走查可沿用 `build/paracraft-qa/report/dated/YYYYMMDD/ui-sweep/`，将逐页文档放在当轮目录的 `docs/{zh,en}/` 下。
- 为生成器显式指定当轮输出目录，开跑前用 `git check-ignore` 确认目标路径已被忽略。报告可链接到仓库中的手册或源码。正式手册更新或发布另按用户明确的请求执行。

---

## 核心原则

1. **像真实人类一样操作与审视（Full FPS & Non-Intrusive）**：
   - 默认在后台隔离实例中运行，不抢占用户前台焦点；测试期间关闭 `/clicktocontinue` 以保持满帧渲染。
   - 通过真实 UI 命中检测、鼠标点击/拖拽、键盘移动与输入法交互驱动界面与 3D 场景，并用多模态视觉逐张检查截图（排查遮挡、裁剪、漏翻文案、贴图异常及控制台报错）。

2. **50/50 动态覆盖 + 白盒源码深挖**：
   - 预算约一半用于测透上次水位线以来的全部新提交（含未映射的新增文件），另一半按时间衰减与历史缺陷权重随机重访存量模块。
   - 充分利用完整源码视野：不仅做表层冒烟，每轮还应阅读目标模块的 `.lua` / `.v2.html` / `.cpp` 源码，把隐藏分支、子面板、参数边界逐一点透。
   - 日常每天 1～2 轮渐进演进（约 50～100 天完整轮巡一遍全量 UI）；若用户要求集中初始化遍历，则按未覆盖 UI 清册分批连续推进。

3. **代码 ↔ 用户手册 ↔ 测试规范 三位一体自演进（RSI）**：
   - 按当前测试分支或语言选用 `zh` 或 `en`，参考正式手册和历史走查文档确定测试预期。
   - 在当轮输出目录下按功能拆分子文档，记录 **产品使用说明** 与 **可执行测试规范**。

4. **配图审美门禁与零 Git 媒体膨胀**：
   - 在当轮目录留存截图、录屏和调试证据。用户明确要求发布媒体时，选用清晰、无遮挡且无调试标记的画面，并按正式手册的 CDN 流程发布。图片和视频二进制始终留在代码 Git 仓库之外。

   - **逐文件验收**：清点实际入口使用的每个源码文件，记录源码路径、可观察状态、手册章节及对应截图。每个在用文件至少关联一张能说明其作用的实机图。页面、控制器和渲染实现共同产生同一画面时可以共用一张图，须写明各自负责的可见结果。后台逻辑通过其对用户可见的结果配图，并保留断言或读回记录。
   - **按状态拍摄**：对照代码分支和实际操作，分别截取有意义的初始、展开、编辑、校验失败、完成或重开状态。说明状态变化的长流程、拖动、动画和连续反馈须附实机短视频。静态说明保留截图即可。视频要覆盖触发动作与可辨认的结果。
   - **在读者操作处验收**：截图直接嵌在相应步骤旁，写清读者应看哪里；视频附可点击播放链接。按手册语言检查实际画面，打开最终文档，验证图片可解码、视频能播放及首尾帧正确。区分本轮重拍、复用历史图与仍待补拍；窗口检查器命中、报告目录里有图、同一张无关截图都不能计作手册覆盖。逐文件列出缺口与原因，继续补拍可运行的状态。
   - 可用新建世界、空列表或输入报错来讲解对应的首次使用或异常状态。记录真实状态和进入方法；等待加载完成，关闭无关浮层；示范已完成作品、生态解锁等流程时使用相应的完成态。

   - 在引擎仓运行 `python3 tests/paracraft/release_qa/audit_guide_media.py --locale zh`（英文用 `en`），检查当前扫描出的 MCML2 页面和同名控制器在图片旁的源码链接及媒体清单。对本次走查涉及的普通 HTML、Lua 或其他文件，使用可重复的 `--source 仓库相对路径` 补查。为有连续操作的专题传入 `--require-video 01-interface-and-settings/welcome-and-offline-world.md`（路径按专题替换）。非索引专题缺少嵌图会导致检查失败。图像内容、不同状态和视频播放仍须实机审片。

5. **分级安全修复**：
   - 发现真实缺陷时，遵循最小改动原则在 `dev`（`paraworld`）或 `unified-crossplatform`（`NPLRuntimeUnified`）修复并实机复测（严禁触碰 `master`）。
   - 小范围低风险修复通过安全守卫验证后直接推送；跨多文件、大改动或触及核心构建/IO/底层模块的高风险修复，隔离保存在本地 `qa/hold-*` 待审分支并在报告中提示人工审核。
