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
