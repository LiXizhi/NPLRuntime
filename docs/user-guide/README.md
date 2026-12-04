# NPLRuntime & WebParacraft 产品与测试自演进知识库入口

本目录是跨平台引擎仓库（`NPLRuntimeUnified`）侧的 **产品运行指南与自主 QA 知识库入口**，与脚本仓库 [`paraworld/docs/user-guide/README.md`](../../../ParaEngine/paraworld/docs/user-guide/README.md) 共同组成 **“源代码 ↔ 用户手册 ↔ QA 测试规范”三位一体自演进（RSI）体系**。

---

## 核心架构与工作原则速览（供 AI Agent 与开发者阅读）

1. **主要面向对象与拟人化研发型 QA 理念**：面向自主运行的 **AI QA / 研发 Agent** 与人类开发者。核心思路是模拟一位既能像真实用户一样自由做端到端探索、又能直接阅读 C++/NPL 源码并原地修 Bug 的聪明工程师：**白盒单测与核心基线每轮固定兜底**，而端到端测试**每天不跑死板全量**——盯紧高频 Git 提交反复测试、对长期稳定模块降频冷却、每轮挑 1～2 个分支深挖到底，并在非每日发版周期内按 **Web 网页版 ↔ Android/iOS 移动端 ↔ Windows/macOS 桌面端 × 中/英文** 交叉轮换目标环境，赋予 AI 充足的创造力以持续输出视角各异的「QA 朋友圈」实机报告。完整的运行节奏、树状生长机制与子文档拆分规范请先阅读主仓库总纲：**[`paraworld/docs/user-guide/README.md`](../../../ParaEngine/paraworld/docs/user-guide/README.md)**。
2. **日常每天 1～2 轮（约 50～100 天遍历一大遍）+ 算力充足日集中初始化**：
   - **日常稳态**：每天运行 1～2 轮（50% 新提交深测 + 50% 随机重访 + 顺带拓荒若干未覆盖 UI 面板），约每 **50～100 天**自然完成全产品 UI 与深层逻辑的一轮大遍历。
   - **集中初始化**：在首次建库或算力充足时，可按未覆盖 UI 清册一次性集中点遍剩余界面并建好首版用户文档与测试规范，随后转入日常滚动维护。
3. **配图审美铁律与零 Git 体积膨胀**：
   - **精品图入册**：`docs/user-guide/` 仅收录构图端正、清晰美观、无任何 `QA` 调试横幅或空草地测试积木的高价值产品界面/作品截图（`.webp`）与交互实录（`.mp4`），统一上传至 Keepwork CDN（`https://cdn.keepwork.com/paracraft/docs/user-guide/{zh,en}/`）。
   - **过程图留报告**：常规断言截图、异常复现图与空白测试场景图一律只保留在 `build/paracraft-qa/report/dated/` 测试报告目录中，绝不放入 `docs/user-guide/`。
   - **代码仓 Git 零媒体污染 + `digitalhuman-resource` 1:1 镜像**：`publish_user_guide_cdn.py` 会自动将上云的精品媒体按 1:1 路径同步到兄弟资源仓 `../digitalhuman-resource/paracraft/docs/user-guide/{zh,en}/`，而本代码仓与 `paraworld` 的本地缓存目录 `_local_media/` 及所有 `.webp`/`.png`/`.jpg`/`.mp4`/`.webm` 后缀均已在 `.gitignore` 忽略并由 `autofix_guard.py` 强制拦截。

---

## 双语分册与核心工程链接

| 语言轨道 | 引擎与 WebParacraft 指南 | Paracraft 8 大主干知识树（`paraworld`） |
| :--- | :--- | :--- |
| **🇨🇳 简体中文 (`zh`)** | **[`zh/README.md`](zh/README.md)** | **[`paraworld/docs/user-guide/zh/README.md`](../../../ParaEngine/paraworld/docs/user-guide/zh/README.md)** |
| **🌐 English (`en`)** | **[`en/README.md`](en/README.md)** | **[`paraworld/docs/user-guide/en/README.md`](../../../ParaEngine/paraworld/docs/user-guide/en/README.md)** |

- 自主 QA 架构与命令手册：[`docs/paracraft-release-qa.md`](../paracraft-release-qa.md)
- AI QA 执行 Skill：[`.agents/skills/paracraft-release-qa/SKILL.md`](../../.agents/skills/paracraft-release-qa/SKILL.md)
- CDN 精品媒体发布工具：[`tests/paracraft/release_qa/publish_user_guide_cdn.py`](../../tests/paracraft/release_qa/publish_user_guide_cdn.py)
- 全量 UI 表面扫描与覆盖追踪器：[`tests/paracraft/release_qa/ui_surface_inventory.py`](../../tests/paracraft/release_qa/ui_surface_inventory.py)
