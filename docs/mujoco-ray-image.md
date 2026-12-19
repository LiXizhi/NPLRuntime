# ParaMuJoCo 的按需相机

在启用 MuJoCo 3.10 的客户端中，NPL 可以在选定的仿真时刻采集图像。GUI、全局渲染相机、GPU 和物理时钟互相独立。物理模型中可以定义多台 MJCF 相机，也可以把相机装在运动部件上。

```xml
<camera name="side" pos="0 .6 .1" xyaxes="-1 0 0 0 0 1"
        projection="orthographic" fovy=".2" resolution="160 100"/>
```

```lua
ParaMuJoCo.Forward(handle)
local image=ParaMuJoCo.CaptureRayImage(handle,"side","rgbd")
assert(#image==160*100*5)
local x,y=80,50
local i=5*(y*160+x)+1
local red,green,blue,lo,hi=string.byte(image,i,i+4)
local depthMm=lo+hi*256
```

像素按从上到下、从左到右的顺序紧密排列，起点为左上角像素中心。返回二进制字符串，可以包含零字节。无命中时该像素所有字节为零。

| 格式 | 每像素字节 | 含义 |
|---|---:|---|
| `rgb8` | 3 | 最近可见物理几何体的 `geom_rgba` 前三项，分别量化到 0–255 |
| `depth16` | 2 | 沿光轴的毫米深度，小端序，命中值限制在 1–65535 |
| `rgbd` | 5 | 同一射线的 RGB 和深度交错排列 |

采集使用 `mj_ray` 与当前 `cam_xpos`、`cam_xmat`，每像素一条射线。调用前应已完成 `Forward`。沿相机负 Z 方向观察，正 Y 朝上。正交相机的 `fovy` 是取景高度，单位为米。对称透视相机使用以度为单位的垂直视场角。仅支持方形像素和居中投影。图像不含物体 ID、材质纹理、阴影、光照或桌面图层。黑色物体与未命中可凭深度区分。

句柄、相机名称、格式或视场无效，分辨率超过 1,048,576 像素，或提供了显式 `sensorsize` 时，返回空字符串。调用不执行积分，不写物体位姿。成本与分辨率、场景复杂度和采样频率相关。可用较低频率读取相机，同时以更高频率执行物理步进。

## 本地验证

在仓库根目录设置 `MUJOCO_ROOT`，其下有 `include/mujoco` 和 `lib`。Linux 示例使用临时目录，测试不依赖渲染窗口。

```sh
D=$(mktemp -d)
P=NPLRuntime/ParaEngine
c++ -std=c++17 -O2 -DUSE_MUJOCO -I"$P/ParaScriptBindings" -I"$P/robotics" \
  -I"$MUJOCO_ROOT/include" NPLRuntime/tests/MuJoCoRayImageTest.cpp \
  "$P/ParaScriptBindings/MuJoCoSimulation.cpp" "$P/robotics/RobotCoordinateConverter.cpp" \
  -L"$MUJOCO_ROOT/lib" -Wl,-rpath,"$MUJOCO_ROOT/lib" -lmujoco -o "$D/check"
"$D/check" "$D/example.xml"
```

测试覆盖投影方向、遮挡、轴向深度、颜色顺序、二进制布局、无效输入、时间不变性和运动后的更新。

## 绑定可见外观和带光照的相机

`ParaMuJoCo.SetVisualScene(h,text)` 给一个仿真实例安装可见表面。每个表面跟随刚体当前的世界变换。模型、接触几何、材质摩擦和积分状态保持原样。解析成功才替换旧场景，传空字符串可清空。没有可见场景时 `RenderCamera` 返回空串。重新加载物理模型需要重新安装可见表面。

```lua
local visual=[[
sun -.8 .3 1   1 .95 .9   0 0 0   1 .065
ambient .35 .41 .5   .31 .27 .22
near .005
box world 0 0 -.025 1 0 0 0 .65 .45 .025 .003 16 .83 .7 .53 .56 0 0 -.21 165
sphere moving 0 0 0 1 0 0 0 .07 .07 .07 0 24 .21 .56 .79 .28 .3 0 0 0
]]
-- moving 是已存在的刚体名。相机名和分辨率来自 MJCF。
assert(ParaMuJoCo.SetVisualScene(handle,visual))
ParaMuJoCo.Forward(handle)
local eye=ParaMuJoCo.RenderCamera(handle,"side",0)
assert(#eye==160*100*3)
local frame=ParaMuJoCo.RenderCamera(handle,"lookat 800 450 42  0 .94 .58  0 0 .13  0 0 1",1)
assert(#frame==800*450*3)
```

表项用空白分隔，数值采用米制和小数点。每个光照项可省略。相机和刚体都使用 MuJoCo 坐标。

| 项 | 字段 |
| --- | --- |
| `sun` | 指向光源的方向 xyz、线性强度 rgb、投影中心 xyz、正交阴影区域半宽、光源角半径（弧度） |
| `panel` | 单个面光源的位置 xyz、朝向点 xyz、距光源 1 米处的 RGB 线性强度、发光半径（米）、锥角（度） |
| `ambient` | 天空和地面两组三通道环境光 |
| `near` | 安装相机的近裁剪距离，默认 0.001 米 |
| `box`、`cylinder`、`sphere`、`capsule` | 刚体名（或 `world`）、局部位置 xyz、单位四元数 wxyz、半尺寸 xyz、倒角、圆周段数、表面 rgb、粗糙度、金属度、自发光、纹理强度、频率 |

球半径和轴对称截面半径取 x，轴向半高取 z。胶囊半高包含两端，至少等于半径。段数 6–64，颜色范围 0–1，粗糙度 0.04–1。正纹理值产生颗粒，负值产生沿局部切向的纤维。近裁剪距离不会改动相机的物理安装点。使用相机时应让镜头避开可见外壳。

`RenderCamera(h,name,quality)` 同步返回从左上开始、行优先、紧排的二进制 RGB8 字符串。只提供可见光，不携带物体编号、碰撞或深度。`CaptureRayImage` 仍只读取物理几何，不能用来代替可见表面的逐像素深度。观察镜头格式是 `lookat 宽 高 垂直视角 机位xyz 目标xyz 上方向xyz`，视角以度为单位。不要以 `lookat ` 为 MJCF 相机名的前缀。

CPU 三角形光栅化包含透视校正、近面裁剪、光源深度遮挡、接触软阴影、环境遮蔽和粗糙度控制的高光。质量 0、1、2 分别使用 320、768、1200 方形阴影图。2 还在每个像素内部采四次样。不同质量的 RGB 可能不同，正式测量要记录实际使用的镜头和质量。每边最多 4096，一帧最多 4,194,304 个内部采样，质量 2 的输出最多 1,048,576 像素。场景文本最多 1 MiB、4096 个表面和 400,000 个网格顶点。无效视角、超预算或不存在的相机返回空串。调用方应检查长度。

### 局部面光源

可在原有几何描述前添加一盏有面积的灯。位置和朝向点都使用世界坐标。下面的灯离桌面约 1.46 米，向桌后方略微倾斜。移动灯时重新提交完整场景即可，物理模型无需重置。

```lua
local panel = "panel 1.15 .51 1.46   0 -.19 .16   3.88 3.59 3.27   .148 108\n"
assert(ParaMuJoCo.SetVisualScene(handle, panel .. visual))
local rgb = ParaMuJoCo.RenderCamera(handle, "side", 1)
```

面光源的强度随距离平方和入射角衰减，投影使用独立的透视深度图。用遮挡物与受光面的距离估计半影宽度，在相近深度、法线和同一曲面内重建稀疏的光照采样。镜面反射按光源张角展宽。这是实时近似，没有计算多次反射。改变光源会同时改变相机输入和旁观者画面。

只允许一盏 `panel`。位置与朝向点必须不同，半径范围 0.0001 到 100 米，锥角 1 到 160 度，各通道强度 0 到 1000。三档质量的局部阴影图边长为 512、768 和 1200 像素。启用后还需要两个三通道浮点缓冲区，约每百万内部采样点 24 MB。省略时沿用原来的平行光照流程。输入无效时 `SetVisualScene` 返回失败，旧场景保留。

### 设置景深和镜头曝光

透视相机可在原来的名称或 `lookat` 描述前加 `photo 对焦距离 入瞳直径 失光比例 红增益 绿增益 蓝增益 `。各参数用空格分开。每次调用各自指定，观察者和传给控制器的传感器可以使用不同光圈。省略前缀保持原有针孔投影。正交镜头不接受该前缀。

```lua
-- 模型按米建模。工作面距镜头约 65 cm，入瞳直径 8 mm。
local rgb = ParaMuJoCo.RenderCamera(handle, "photo .65 .008 .6 1 .99 .96 eye", 1)
local wide = "lookat 800 450 44  .1 1 .5  0 0 .1  0 0 1"
local film = ParaMuJoCo.RenderCamera(handle, "photo 1.08 .017 .4 1 1 1 "..wide, 2)
```

- 对焦距离沿相机光轴量取，范围 0.001 至 10000，单位与模型相同。入瞳直径为 0 至 0.25，且不超过对焦距离的一半。传 0 表示保持针孔，仅改变曝光。
- 失光比例在 0 至 1 之间，控制均匀曝光与随视场角按余弦四次方衰减的混合。各通道增益在 0 至 16 之间，在线性光域相乘。光圈控制景深，平均照度独立设定。非法描述返回空串。
- 非零光圈在入瞳圆盘上取成对的偏心视点，平移视锥让它们在同一对焦平面交汇。每个视点独立求几何遮挡和反光，复用同一时刻的光源阴影图。所有视点取平均后才编码 RGB8。物理时间不前进。刚体状态不可在一次曝光中并发改动。
- 质量 0、1、2 分别取 4、6、12 个视点。质量 2 把亚像素采样分配到各个视点上，沿用 1048576 个输出像素的限制。累积缓存每百万输出像素约 12 MB。运行成本主要来自多次求可见面及其光照。大幅离焦可能看见多个离散轮廓。当前没有光学畸变标定、运动模糊、自动曝光或电子噪声。

`MuJoCoOpticalSceneTest.cpp` 用同一块高反差遮挡边检测合焦清晰度与离焦两侧的光线变化，逐字节检查相机描述等价、重复拍摄和通道隔离。

### 单层平面反射

高光表面可以在外观定义中增加一层反射。下面的表面顶面位于世界坐标 z = 0 处。涂层只参与 `RenderCamera` 的成像。

```lua
local surfaces=[[
coat world 0 0 0  0 0 1  .075 .12
box world 0 0 -.02 1 0 0 0 .54 .28 .02 .002 16 .76 .6 .44 .5 0 0 -.2 185
sphere moving 0 0 0 1 0 0 0 .04 .04 .04 0 20 .85 .18 .08 .39 .04 0 0 0
]]
assert(ParaMuJoCo.SetVisualScene(handle,surfaces))
```

`coat body px py pz nx ny nz F0 spread` 最多一项。点和非零法线均为指定刚体的局部坐标，随刚体运动。法线朝向有涂层的一侧。只有该刚体上距平面小于 0.05 毫米、可见法线点积大于 0.9999 的像素参与。未覆盖处仍用原材质。正入射反射率 `F0` 取 (0,1]，角扩散系数 `spread` 取 [0,1]。镜面可用 1 和 0。扩散越强，远离表面的倒影越模糊。

引擎把主光线的相机系关于平面镜像，剔除反射面背后的几何，用同一次曝光的刚体姿态、明暗与阴影另绘一幅线性色图。与表面相交的三角形按斜平面裁剪。采样足迹随反射物与反射面的间距变化，近接触处保留细节。角度相关的反射率在曝光和编码前混合。没有重复反射，接触、碰撞和原相机深度均不改变。质量 0、1、2 的反射图长边上限分别为 256、512、1024。有限光圈下各子视点共享中央反射图，与完整的逐光线积分有差异。默认不开启额外渲染。

`MuJoCoOpticalSceneTest.cpp` 覆盖移动倒影、背面裁剪、粗糙度、正交及透视、光圈、错误定义和移除涂层后的复现。和其他视觉能力一样，机器人专用的外观参数留在 NPL 端。

### 在客户端显示 RGB

在有图形上下文的主渲染线程创建动态纹理，持有资源引用并复用键。纹理名以 `_texture` 开头。仅支持已实现 `LoadUint8Buffer` 的后端。本轮验证了 SDL2/OpenGL 软件渲染。不要从后台 NPL 线程更新 GUI 资源，也不要并发调用同一个仿真实例。

```lua
local key="_textureLiveCamera"
self.texture=ParaAsset.LoadTexture(key,key,11)
assert(ParaAsset.UpdateRGBTexture(key,frame,800,450))
panel.background=key
-- 关闭面板后
self.texture:UnloadAsset()
```

`ParaAsset.UpdateRGBTexture` 检查动态纹理类型与二进制长度。它不创建文件，不改变传入的字节。回归测试将上面的编译命令中的 `MuJoCoRayImageTest.cpp` 换为 `MuJoCoOpticalSceneTest.cpp` 即可，覆盖光源换向、刚体随动、相机一致、观测无副作用、无效场景保留旧数据及超限拒绝。
