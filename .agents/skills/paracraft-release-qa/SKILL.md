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

## 每轮对外 QA 报告与 Paracraft 周报合一规范

- 中英文报告、图注、测试说明与通知统一使用 **NPL** 指代项目脚本语言。涉及脚本执行时写「执行 NPL 脚本」或「NPL 回环验证」。
- **周报 × QA 报告统一呈现**：周度汇总及重大新功能发布轮次，将「Paracraft 研发周报」与「实机 QA 报告」合为同一份公网精排单页 H5（顶部为**新功能主宣传片与逐章深度展映**，中部为 **QA 实机猎虫与修复闭环**，底部为**发版门禁与全量复测画廊**），兼作转发人类开发者圈子的视觉特刊与钉钉周报外链。
- **宣传片级新功能视觉标准与「QA 朋友圈」跨日防重复（`trailer_composer.py`）**：
  - 针对新开发功能，必须在**有建筑、水景、植被、赛道或展馆光影的丰富实景舞台**中实机录制，告别空白草地堆方块；完整拍出从入口打开、参数配置、连贯交互到结果生效的闭环。
  - **跨轮次视觉保鲜（拒绝每天发一样的图）**：人类研发每天在群里刷 QA 报告如同刷「QA 朋友圈」。开拍前查阅 `qa_ledger.json` 或上轮 `reader.json`，主动错开上轮已用过的主视觉机位、UI 皮肤、天气时段与场景模板，轮换鸟瞰全景、跟拍特写、动态 WebP 与滑窗对比，让每轮报告呈现产品不同的切面与角度（注：仅 QA 报告追求每日新鲜多变；正式产品手册 `docs/user-guide/` 保持纯净无叠字的稳定基准图，仅在功能/UI 变更或补齐缺口时更新）。
  - 使用 `tests/paracraft/release_qa/trailer_composer.py` 合成宣传片级 **H.264 `.mp4` 短片**、免点击自动循环的**动态 `.webp`**、同机位状态切换的**动态滑窗对比（Sliding Wipe）**，以及带轻量左下角高对比看点角标/焦点框的高清分镜图（宣传片包装媒体仅通过 `upload_report_media_batch` 发布至 `paracraft/qa-reports/<round>/media/`）。
- 每轮测试都要交付可直接在浏览器阅读的中文和英文两份 HTML 总览，上传 Keepwork CDN，并自动将摘要和两个链接发送到已配置的钉钉群。自动化用例跑完后继续审片、撰写、发布和核对投递，包括测试失败的轮次。
- 开篇写明测试环境、范围、结论、修复了什么、用户可见的变化以及如何验证。说明仍待处理或未验证的状态；本轮没有修复时如实说明。
- 两版各至少嵌入 50 个不同的实机截图或视频（周报合一特刊鼓励包含大量宣传短片、动态 WebP 与多态分镜）。两版可共享画面，各自提供本语言图注。把与本轮最新改动直接相关的画面放在最前，标明对应源码和可见结果。其后放其他本轮复测，最后放注明来源的历史参考。逐张核对画面；视频封面、同图换名、不同语言报告之间重复计数均不增加单份数量。
- 在当轮目录填写 `reader.json`。常规运行器会预填日期和测试数量；独立走查与周报特刊沿用同一格式。基础字段为 `round`（唯一轮次键）、`title/overview/fixes`（各含 `zh/en`）、`media` 数组；周报与新功能特刊可扩展填写 `hero_media`（主宣传片）、`kpis`、`share_summary`（可一键复制转发开发者圈子的导语）、`features`（按新功能拆章，含 `commits`、`sources`、`beats`、`lead_media` 与 `gallery`）、`qa_fixes_list` 与 `qa_gates`。所有媒体项均须填写已发布的 `url` 和文件 `sha1`，改动与新功能类须填写 `source`。
- 实际运行 `python3 tests/paracraft/release_qa/publish_round_report.py <当轮目录>/reader.json`。发布器对全部展品（含 `hero_media`、`features` 与 `media`）按 SHA-1 严格去重、校验 CDN 文件，用浏览器检查两版的语言切换、图片解码和视频播放，验证通过后自动通知钉钉并保存投递回执。固定接收群为「玩学课程」（用深圳市帕拉卡科技有限公司的 DWS profile 查找和发送，这是外部群）和「keepwork运营」（用雄安国基创造互联网有限公司的 DWS profile）。沿用 `build/paracraft-qa/dingtalk-groups.json` 的已核验配置，配置缺失时按上述 profile 和群名用 `dws chat +chat-search` 重建。发布或通知遇到可重试错误时，使用原目录和同一份 `reader.json` 重试，并交付两个 CDN 链接与逐群投递结果。

## 核心原则

1. **白盒守底线 + 拟人化端到端自由探索（Smart Human E2E Persona）**：
   - **白盒底盘常驻**：底层 `CTest` 单元回归、核心启动与保存基线每轮确定性运行，绝不跳过。
   - **模拟聪明真人的创造性 E2E**：默认在后台隔离实例中关闭 `/clicktocontinue` 满帧运行，通过真实 UI 命中检测、鼠标点击/拖拽、键盘移动与输入法交互驱动界面与 3D 场景。除必测断言外，不把端到端流程锁死为每天一模一样的机械脚本——按当轮 `diversity` 人设（新手玩家、建筑/动画创作者、课程老师、NPL 脚本极客）自由组合操作顺序、作品搭建与异常边界试探，并用多模态视觉逐张审片（排查遮挡、裁剪、漏翻文案、贴图异常及控制台报错）。

2. **自适应注意力迭代（盯紧高频 Git 提交 + 稳定区适度“偷懒” + 单分支深挖）**：
   - 每天不跑死板全量：约一半预算反复敲打上次水位线以来的高频 Git 提交与历史回归模块（含未映射新增文件），同时每轮挑 **1～2 个子分支**结合 `.lua` / `.v2.html` / `.cpp` 源码由表及里跑得极深极透；对连续多轮验证通过的稳定模块主动降频冷却（适度“偷懒”省出算力），在约 50～100 天滚动周期内自然覆盖全量 UI（若用户要求集中初始化遍历，则按未覆盖清册连续推进）。

3. **非每日发版节奏下的「跨平台 × 跨语言」正交轮换**：
   - 产品并非每天发版，日常轮次按 `daily_planner.py` 给出的 `platform_target × locale` 跨日交叉切换运行宿主与语言——例如今天跑**简体中文 Android / 移动触控端**、明天跑**英文 WebParacraft (WASM) 网页版**、后天跑**中文 Windows 或 macOS（Metal / OpenGL）原生端**测试同一批功能（参见 `docs/mobile-emulator-testing.md` 与 `docs/web-dev-workflow.md`）。若当前主机未安装某目标端环境，自动选用该主机上与上一轮不同的可用端/渲染后端并在报告首屏注明，以此暴露单端固定回归难以发现的跨平台与国际化体验缺陷。

4. **代码 ↔ 用户手册 ↔ 测试规范 三位一体自演进（RSI）**：
   - 按当前测试分支或语言选用 `zh` 或 `en`，参考正式手册和历史走查文档确定测试预期。
   - 在当轮输出目录下按功能拆分子文档，记录 **产品使用说明** 与 **可执行测试规范**。

5. **配图审美门禁与零 Git 媒体膨胀**：
   - 在当轮目录留存截图、录屏和调试证据。用户明确要求发布媒体时，选用清晰、无遮挡且无调试标记的画面，并按正式手册的 CDN 流程发布。图片和视频二进制始终留在代码 Git 仓库之外。

   - **逐文件验收**：清点实际入口使用的每个源码文件，记录源码路径、可观察状态、手册章节及对应截图。每个在用文件至少关联一张能说明其作用的实机图。页面、控制器和渲染实现共同产生同一画面时可以共用一张图，须写明各自负责的可见结果。后台逻辑通过其对用户可见的结果配图，并保留断言或读回记录。
   - **按状态拍摄**：对照代码分支和实际操作，分别截取有意义的初始、展开、编辑、校验失败、完成或重开状态。说明状态变化的长流程、拖动、动画和连续反馈须附实机短视频。静态说明保留截图即可。视频要覆盖触发动作与可辨认的结果。
   - **在读者操作处验收**：截图直接嵌在相应步骤旁，写清读者应看哪里；视频附可点击播放链接。按手册语言检查实际画面，打开最终文档，验证图片可解码、视频能播放及首尾帧正确。区分本轮重拍、复用历史图与仍待补拍；窗口检查器命中、报告目录里有图、同一张无关截图都不能计作手册覆盖。逐文件列出缺口与原因，继续补拍可运行的状态。
   - 列表、搜索和选择器须从手册写明的入口传入真实上下文，准备有名称的示例数据。验收人逐张打开最终采用的截图，读出标题、至少一个正文条目和对应的选择或结果；实际点击目标并核对回填值。空态仅用于明确讲解空态的步骤。发现空白、错页或点不到时，定位数据、布局或操作问题，修复并重拍。
   - 可用新建世界、空列表或输入报错来讲解对应的首次使用或异常状态。记录真实状态和进入方法；等待加载完成，关闭无关浮层；示范已完成作品、生态解锁等流程时使用相应的完成态。

   - 在引擎仓运行 `python3 tests/paracraft/release_qa/audit_guide_media.py --locale zh`（英文用 `en`），检查当前扫描出的 MCML2 页面和同名控制器在图片旁的源码链接及媒体清单。对本次走查涉及的普通 HTML、NPL 或其他文件，使用可重复的 `--source 仓库相对路径` 补查。为有连续操作的专题传入 `--require-video 01-interface-and-settings/welcome-and-offline-world.md`（路径按专题替换）。非索引专题缺少嵌图会导致检查失败。图像内容、不同状态和视频播放仍须实机审片。

6. **分级安全修复**：
   - 发现真实缺陷时，遵循最小改动原则在 `dev`（`paraworld`）或 `unified-crossplatform`（`NPLRuntimeUnified`）修复并实机复测（严禁触碰 `master`）。
   - 小范围低风险修复通过安全守卫验证后直接推送；跨多文件、大改动或触及核心构建/IO/底层模块的高风险修复，隔离保存在本地 `qa/hold-*` 待审分支并在报告中提示人工审核。
