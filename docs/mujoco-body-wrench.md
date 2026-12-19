# 给 MuJoCo 刚体施加外力和力矩

NPL（Neural Parallel Language）可以在两个仿真步之间为单个刚体指定受力。适用于模拟轻推、拉扯、短暂侧载、重心处的持续外力或安装座的额外转矩。须使用启用 `USE_MUJOCO` 的客户端。

```lua
-- h 指向已加载的模型，part 是 MJCF 中定义的活动刚体名。
local id = ParaMuJoCo.FindBody(h, part)
assert(id > 0)
-- 使用模型的物理世界坐标，给质心施加 2 牛顿的 X 向力。
assert(ParaMuJoCo.SetBodyWrench(h, id, 2, 0, 0, 0, 0, 0))
assert(ParaMuJoCo.GetBodyWrench(h, id, 0) == 2)
ParaMuJoCo.Step(h, 10)
-- 撤掉这个刚体的载荷，保留已经产生的运动。
assert(ParaMuJoCo.SetBodyWrench(h, id, 0, 0, 0, 0, 0, 0))
```

## 接口

| NPL 方法 | 约定 |
|---|---|
| `SetBodyWrench(h, id, fx, fy, fz, tx, ty, tz)` | 替换该刚体在 `xfrc_applied` 中的六个分量。前三项为作用在质心的力，后三项为附加力矩。若模型采用米、千克、秒，单位分别为 N 和 N·m。所有分量均沿 MuJoCo 世界坐标轴。 |
| `GetBodyWrench(h, id, component)` | 按上述次序取出应用程序指定的一个分量。编号 0 到 5。读实际接触力用已有的 `GetContactForce`。 |

载荷一直保留到调用方覆盖、`Reset` 或重新加载模型。可在收到外部事件后设置，若干步后清零。多种来源同时作用时，调用方先把力和力矩分别相加。力的真实作用点偏离质心时，把相对质心的位移与力的叉积计入力矩。模型时间不会因写入而前进。关节角度、控制设定、碰撞和摩擦仍由原有驱动和积分规则处理。

无效句柄、非法刚体号、世界体 0、非有限值或绝对值超过 `mjMAXVAL` 的分量会使写入返回 `false`，原载荷保持完整。无效读取返回零。固定刚体没有可运动的自由度，写入载荷不保证会产生位移。

## 验证

沿用[相机测试的本地编译方法](mujoco-ray-image.md#本地验证)，将测试源改为 `MuJoCoWrenchTest.cpp`。测试覆盖质心偏置、旋转坐标系、独立刚体、动量、重置、异常参数和静态碰撞更新。
