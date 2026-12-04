# C++ 引擎性能优化计划 · 2026-12-02

工作基线为 `f7c68a940`。本轮对 `NPLRuntime/ParaEngine`、`RenderSystem`、`Platform`、`Plugins` 下 2,115 个受版本控制的实现文件和头文件做静态筛查，覆盖渲染、方块、资产、NPL (Neural Parallel Language)、平台循环、物理与音频入口。数量包括插件自带的库。人工复核集中在帧循环、资产查找、消息编码和区块重建。WebGL 顶点属性提交已完成第一轮优化与回归。角色姿态与归档查找已实施实测支持的局部改动，NPL 定时器保留现有调度实现。[骨骼与后续项目的测量和验证](../tests/haqi/pose-profile-2026-12-02.md)

## 已实施的小改动

| 路径和负载 | 改动前 | 改动后 | 验证 |
|---|---:|---:|---|
| 53,636 行真实资源清单，建索引 CPU 时间 | 97.31 ms | 69.11 ms | 9 轮交错，中位数 |
| 同一索引，335,225 次混合查询 CPU 时间 | 460.63 ms | 259.97 ms | 两版 56,971 条索引记录逐字段一致 |
| 方块绘制任务回收再获取，2,048 个任务 × 1,000 轮 | 66.33 ns/对 | 12.21 ns/对 | 新旧各 4 次，中位数。回归覆盖同时借出 40,000 个任务 |
| 1 KiB NPL 字符串，每 19 字节转义一次，标准字符串 | 1,636 ns | 717 ns | 两种缓冲各 6,000 组随机输入逐字节一致 |
| 相同输入，引擎池化缓冲 | 1,094 ns | 899 ns | 30 个长度、密度和缓冲类型组合中 29 个改善，12 字节池化且一次转义增加 0.7 ns |

以上为 macOS 上的局部测量。资源清单由有序树改为哈希索引，方块任务改用直接复用指针的空闲栈，NPL 字符串编码改为一次计算输出长度和扩容。前两项主要发生在资源访问和区块重建期间。

## Web 游戏对照

在同一哈奇离线服、Chrome 视口、出生点与 36 个角色配置下，分别加载改动前留存的规范 WASM 产物和本轮重建的产物。开启引擎的 `ProfileUnlimitedFPS`，关闭 Profiler 和 WebGL 计数器。每次重开浏览器，进入镇中预热 5 秒，再取三个约 5 秒窗口，通过引擎 `FrameNumber` 增量和引擎毫秒时钟计算吞吐。

| 运行顺序 | 测量毫秒 | 帧数 | FPS |
|---|---:|---:|---:|
| 原有产物 1 | 15,038 | 4,696 | 312.3 |
| 新产物 1 | 15,037 | 4,510 | 299.9 |
| 新产物 2 | 15,528 | 3,492 | 224.9 |
| 原有产物 2 | 15,075 | 3,477 | 230.6 |

候选版两组均略低于相邻的原有产物，两种产物在后半段均大幅变慢。本次采用机器上既有的 WASM 作为整场景参照，其源码版本未独立认证。场景结果不能归因给本轮三个局部改动。最终产物通过离线登录、出生点、36 个角色、施法、NPC 商店、背包、接取任务、刷新后放弃任务和重新登录回归。macOS Release 通过 21 项 CTest。

## Chrome 主线程采样

从改动前的本地 WASM 构建对象重新链接并生成对应函数表，用该 JS/WASM 配对启动哈奇镇。出生点固定，有 36 个陪测角色，预热 5 秒。Chrome DevTools Protocol 以 1 ms 请求间隔连续采样两次，每次约 8 秒。下表按样本时间间隔加权，分母为排除 `(idle)` 后的主线程采样时间。各路径包含其调用的子函数，可能重叠。两段全部采样时间中，非空闲部分分别为 29.4% 和 23.6%。采样期间主机另有编译任务，适合定位后续实验。

| 调用路径 | 第一段 | 第二段 |
|---|---:|---:|
| 静态网格绘制 `CMeshObject::DrawInner` | 12.82% | 10.24% |
| 角色姿态计算 `CParaXModel::calcBones` | 7.94% | 8.09% |
| NPL 解释器 `luaV_execute` | 6.34% | 6.53% |
| 顶点属性设置 `ApplyGLVertexDeclaration` | 3.16% | 3.04% |

静态网格是表中占比最大的路径。前一次原生抓帧中，149 次静态网格绘制里仅 9 对相邻 pass 的索引连续，且这 9 对都不满足材质与纹理合并条件。优先沿 Web 版的实际调用栈区分材质、uniform 同步与状态提交耗时，再决定是否处理特定网格。首个实验选择能逐项计数和验证的顶点属性提交。[既有抓帧与材质验证](../tests/haqi/plaza-hud-batching-2026-11-20.md)

## WebGL 顶点状态重复提交

`RenderDeviceOpenGL::ApplyGLVertexDeclaration` 遍历顶点元素，为每个有效槽调用 `glVertexAttribPointer`。`SetVertexDeclaration` 和使用临时顶点缓冲的绘制入口都会应用声明。可以先验证连续绘制使用相同声明、缓冲和偏移的频率。[OpenGL 实现](../NPLRuntime/RenderSystem/opengl/RenderDeviceOpenGL.cpp)

离线哈奇镇 36 个陪测角色、1100 × 720、Chrome 158、Apple M3 Pro 的 ANGLE Metal 后端下，用单独的 WebGL 计数运行记录了两个 8 秒窗口。按 WebGL2 上下文、VAO、属性槽、缓冲对象和属性参数比对，每段分别为 404,746 / 660,961 和 402,236 / 656,866 次设置与已有值相同（均约 61.2%）。该诊断包来自配套 Haqi Web 资源。计数没有测量 GPU 执行时间，运行计数器的窗口也不用于估算 FPS。

1. 分别在哈奇镇固定相机、打开商店、Project 530 移动并重建区块时，按 VAO、属性槽、缓冲对象、格式、步长、偏移和 divisor 统计相同状态提交次数。记录每帧实际调用数以及主线程耗时。
2. 若重复提交集中在可追踪的路径，先在一个绘制入口试用缓存。将缓冲删除和重建、上下文恢复、VAO 切换、索引和实例流切换以及直接调用 GL 的绘制路径列为失效点。保留可切回原路径的实验开关。
3. 对 HUD 文字与裁剪、临时用户顶点缓冲、静态模型、实例绘制、离屏目标逐一比对画面和 GL 错误。对同一冷启动后的固定场景交错跑原版和候选版，分别记录提交次数、CPU 时间与帧时间分位数。仅当收益超过原版重复运行的波动且图像验证通过时推广。

## 其次评估角色骨骼姿态的局部复用

`CParaXModel::calcBones` 每次调用都会标脏全部骨骼，再计算矩阵。历史哈奇镇 macOS OpenGL 剖析中，姿态计算估计为 0.276 ms/帧。该值包含先前已上线的关键帧查找优化。先量化本轮 36 个角色各自的计算次数、常量轨道比例及跨帧输入相同的比例。[姿态实现](../NPLRuntime/ParaEngine/ParaXModel/ParaXModel.cpp) · [历史实测与图像对照](../tests/haqi/plaza-hud-batching-2026-11-20.md)

优先试验父链固定且没有外部覆盖的骨骼。缓存归属需要区分角色实例，共享模型的角色可处于不同动作和朝向。变更动画、父变换、上半身混合、NPL 动态字段、朝向相机的骨骼或挂点时重新计算。用逐骨矩阵和挂点坐标作对照，再检查穿戴、训练施法及相机转向的画面。若输入很少重复，停止缓存试验，保留已采集的计数。

## 按服务器负载决定是否调整 NPL 定时器

`CNPLRuntimeState::TickTimers` 在锁内复制活跃定时器引用，随后逐个检查是否到期。先在实际主状态和有大量长周期定时器的服务端分别统计活跃数、到期数、锁内耗时及回调延迟。只有扫描成为稳定热点时，再比较现有实现与按到期时间维护队列的实现。[NPL 运行时](../NPLRuntime/ParaEngine/NPL/NPLRuntimeState.cpp)

保留同帧到期的激活顺序、回调期间增删定时器的生效时机、跨线程修改、周期漂移规则，以及 32 位时钟回绕和接口返回值。对比两条路径输出的事件序列及延迟分布，观察大量短周期定时器下维护队列的额外成本。

## 资源冷启动时统计跨包查找

单个资源清单已有本轮的哈希索引。`CFileManager::OpenFile` 还会按优先级探查已挂载归档，`CZipArchive::findFile` 在归档内处理查找。先统计冷启动、换世界与资源替换时的平均探查包数、未命中次数、锁等待及总耗时。若开销主要来自跨包探查，在保留原有挂载优先级的条件下试验命中包缓存。挂载、卸载、替换包、路径别名和搜索根变化都应触发失效。用同名文件来自不同包的用例逐字节比对读取结果，并记录索引占用和换世界的峰值内存。[归档查找](../NPLRuntime/ParaEngine/IO/FileManager.cpp) · [ZIP 目录](../NPLRuntime/ParaEngine/IO/ZipArchive.cpp)

## WebGL 实施结果

本轮基线为上一轮验证过的规范 JS/WASM 产物，WASM SHA-256 为 `63fbac9e1012f4dcab38d6493c6b5193ae2dcbeb424ed2ed90e1612bdf97eda7`。在相同构建目录、工具链及配置下，只重新编译了 `RenderDeviceOpenGL.cpp` 再链接，候选 WASM 为 `e13cf27c27a5c9c49ae85e84268fc8bcac84a2a3f12b02d121c7a691ece99608`。

WebGL 后端按槽记录已提交的缓冲、分量数、类型、归一化、步长和偏移。缓存只在一个场景绘制期间有效，销毁缓冲或着色器 blit 直接改写属性时失效。命中时仍保留原先的缓冲绑定和实例化 divisor 更新。[后端实现](../NPLRuntime/RenderSystem/opengl/RenderDeviceOpenGL.cpp) · [状态转换回归](../NPLRuntime/tests/rhi_tests/test_webgl_vertex_attrib_cache.cpp)

在 Apple M3 Pro、Chrome 158 的 WebGL2 / ANGLE Metal 上，离线镇出生点有 36 个角色。新旧各运行两段 120 帧，使用浏览器默认帧率设置。两个窗口的每帧中位数相同。

| 单帧指标 | 基线 | 候选 |
|---|---:|---:|
| 顶点属性设置，中位数 | 1,371 | 537 |
| 顶点属性设置，P95 | 1,377 | 538 |
| GUI 绘制次数，中位数 | 23 | 23 |
| 其他绘制次数，中位数 | 465 | 465 |
| requestAnimationFrame 间隔，中位数 | 16.7 ms | 16.7 ms |

两版在诊断窗口结束时 `gl.getError()` 均为零。固定 HUD 纹理、裁剪、旋转、文本、地形和头顶标签场景在 1100 × 720、800 × 600、恢复到 1100 × 720 的三次全图比对中共检查 2,064,000 个 RGB 像素，差异均为零。状态缓存的主机测试覆盖各字段、槽位隔离、缓冲删除后复用和整组失效。还新增了真实引擎的 NPL 字符串编码和资源清单测试。macOS Release 的 24 项 CTest 全部通过。

在相同出生点开启 `ProfileUnlimitedFPS`，关闭 Profiler 和 GL 计数器。每次启动一个新 Chrome 进程，进镇预热 5 秒，再以引擎帧计数与毫秒时钟测三个约 5 秒的窗口。以下按实际运行顺序排列。基线累计 60.183 秒、19,133 帧，候选累计 60.148 秒、20,294 帧，合计吞吐从 **317.9 提高到 337.4 FPS（+6.1%）**。四对相邻对照中三对候选更快，最后一对候选更慢。该数值对应这台机器上的固定视角离线负载。

| 运行顺序 | 基线 FPS | 候选 FPS |
|---|---:|---:|
| 基线 1 → 候选 1 | 323.2 | 332.3 |
| 候选 2 → 基线 2 | 291.2 | 338.7 |
| 候选 3 → 基线 3 | 301.7 | 331.8 |
| 基线 4 → 候选 4 | 355.5 | 346.8 |

候选产物在真实 Chrome 离线镇完成出生点、36 个角色、训练施法、NPC 商店、背包、接取任务、刷新后放弃任务、重新登录等检查。

## WebGL 顶点属性优化的复测方法

用同一份游戏资源、两个独立本地端口启动基线和候选版。下面的 `BASELINE_DIR` 指向修改前保留的 JS/WASM 配对目录，候选版使用规范构建产物。

```bash
python3 tests/haqi/launch_haqi.py --test-gui-batching --engine-dir "$BASELINE_DIR" --port 18216 --no-browser
python3 tests/haqi/launch_haqi.py --test-gui-batching --engine-dir web/auto_generate_files --port 18217 --no-browser
```

分别在终端运行以上服务，把它们打印的完整 URL 作为 `BASELINE_URL` 和 `CANDIDATE_URL`。安装 Python Playwright、Pillow 和 Chrome 后执行：

```bash
python3 tests/haqi/compare_gui_rendering.py "$BASELINE_URL" "$CANDIDATE_URL" --check-attrib-reduction --output build/webgl-attrib-review/pixels
python3 tests/haqi/launch_offline.py --check --engine-dir web/auto_generate_files --port 18218 --check-output build/webgl-attrib-review/realm-check
```

像素测试会捕获 1100 × 720、800 × 600、恢复到 1100 × 720 三种状态，出现差异时保存差异图。离线游戏流程测试需要预先准备哈奇镇资源包。要单独测提交次数，可打开离线哈奇镇，在出生点预热后将 `tests/haqi/measure_gui_draws.js` 粘贴到 Chrome DevTools，读取 120 帧的 `vertexAttribPointers`、GUI 和其他绘制调用的中位数及 P95。
