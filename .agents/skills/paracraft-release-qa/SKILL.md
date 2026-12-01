---
name: paracraft-release-qa
description: >-
  Run an autonomous, zero-disruption, RSI (Recursive Self-Improvement) pre-launch
  QA round for Paracraft on Windows or macOS. Uses Git history to prioritize newly
  developed features, rotates exploratory test variations, captures WebP screenshots
  and H.264 MP4 videos without hijacking mouse/keyboard, auto-fixes discovered bugs
  and commits locally, evolves the living QA plan, and writes dated Markdown and HTML reports with portable or CDN-hosted media.
---

# Paracraft RSI 自我迭代上线前 QA（Windows & macOS 通用 / 零打扰）

本 Skill 用于执行 **Paracraft** 上线前的全自动迭代式 QA 闭环。全程模拟专业软件测试人员：**零键鼠/焦点抢占**、**Git 驱动新功能焦点 + 轮次衰减收敛**、**固定最小全量基线 + 每轮变异探索**、**发现问题主动定位修复并本地提交**、**每轮更新动态 H5 报告与自我演进测试计划**。

## 零打扰红线（Windows & macOS 必须遵守）

1. **绝不抢占用户鼠标、键盘和前台焦点**：禁止调用 `BringToFront`、禁止使用全局键鼠注入（`SendInput` / `CGEvent` / `pyautogui`）、禁止弹窗覆盖桌面。
2. **后台静默驱动**：通过 `tests/paracraft/release_qa/paracraft_driver.py` 启动后台无焦点实例（Windows `SW_SHOWNOACTIVATE` / macOS 隐藏 Cocoa 窗口），全部操作经由 `paracraft-cli` HTTP 接口执行，截图与视频从引擎帧缓冲直采并由 `ffmpeg` 合成。
3. **测试隔离**：只在离线临时区域或独立临时世界操作，绝不破坏用户现有正式世界。

## 每轮标准执行流程（RSI 闭环）

### 1. 测前强制同步远端代码并确保已编译，再执行本轮自动化 QA

**硬规则**：每次测试前，必须先对 `NPLRuntimeUnified` 与 `ParaWorld` 拉取并合并远端最新代码（`git fetch origin && git merge @{u}`），并检查规范构建目录（Windows `build-win64` / macOS `build/mac`）的二进制是否落后于最新 C++ 提交；若未编译或已过期，先增量编译 Release 并同步（Windows 需同步客户端可执行文件与运行时 DLL 至 `ParaWorld/bin64/`），再开始测试。

在 `NPLRuntimeUnified` 根目录运行（Windows 与 macOS 命令一致，脚本默认自动执行上述同步与增量编译）：

```bash
python tests/paracraft/release_qa/run_qa_round.py
```

可选参数：
- `--no-sync` / `--no-build`：仅在同一次提交内做快速复测时跳过同步或编译
- `--locale zh-CN|en`：手动指定语言（默认每轮自动交替中/英文）
- `--port 8099`：指定 `paracraft-cli` 端口
- `--skip-ctest` / `--skip-web`：复测单个领域时跳过无关层

运行产出：
- 动态账本：`build/paracraft-qa/qa_ledger.json`
- 自我演进测试计划：`build/paracraft-qa/QA_PLAN_LIVING.md`
- 当轮交付物位于 `build/paracraft-qa/report/dated/YYYYMMDD/round-NNN/`。使用测试轮次的本地日期。交付 `paracraft_nplruntime_qa_YYYYMMDD.md`、同名 HTML 和 `assets/`。同日复测保留不同轮次。历史总览入口为 `build/paracraft-qa/report/index.html`。
- 完整视觉基线至少包含 10 个不同流程的视频和 30–50 张标注画面。逐项确认可见状态，剔除遮挡、重复画面和纯封面。将审核清单的 `round` 绑定到实际测试轮次，再运行报告生成器；缺少当轮证据时记录待审。
- 常规节奏、视觉基线和 CDN 发布流程见[项目 QA 指南](../../../docs/paracraft-release-qa.md#routine-cadence-and-dated-reports)。需要 CDN 版本时使用 `--cdn-root` 生成独立发布包。获准发布后，先上传清单中的全部资源并核验其公开 CDN URL，再发布 HTML 和 Markdown。最终回复给出当轮报告链接。

### 2. 主动问题诊断、修复、复测与提交

若本轮出现任意 `Fail`、`Error`、`Review`（例如未翻译硬编码文案、界面错乱、Lua 报错、CTest 失败）：
1. 读取 `build/paracraft-qa/runs/round-NNN/round.json`、引擎 `tail_log` 与对应截图/视频，定位根因。
2. 对可明确修复的问题（未翻译文案包裹 `L"..."`、MCML2 布局错乱、脚本/C++ 报错等）直接实施**最小化修复**：
   - Lua/MCML 修复在 `ParaWorld` 的 `dev` 分支修改并重载复测；
   - C++ 修复在 `NPLRuntimeUnified` 的 `unified-crossplatform` 分支修改，在规范目录（`build-win64` 或 `build/mac`）增量编译并部署后复测。
3. 复测通过后，在对应开发分支执行**本地 `git commit`**（`fix(qa): ...`，**不自动 `git push`、不触碰 `master`**）。
4. 将修复记录（`title`, `round`, `repo`, `commit`, `root_cause`, `fix_summary`, `before_image`, `after_image`, `status`）追加至 `qa_ledger.json` 的 `auto_fixes` 数组，并将该缺陷沉淀到 `permanent_regressions` 永久回归池。
5. 重新运行 `python tests/paracraft/release_qa/render_h5_report.py` 刷新 H5 报告。

### 3. RSI 迭代复盘

每轮结束后核对 `build/paracraft-qa/QA_PLAN_LIVING.md`：
- 连续稳定通过的特性自动按 `NEW_HOT → STABILIZING → ROUTINE_BASELINE / COOLING` 收敛；
- 新 Git 提交触及任何历史模块时，下一轮自动将其重唤醒回 `NEW_HOT`；
- 向用户简明汇报：本轮结论、通过/失败统计、主动修复的问题与 Commit SHA、以及 H5 报告链接。
