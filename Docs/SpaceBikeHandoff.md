# 微型星球与太空摩托｜第一版实现交接

2026-12-15 · 对照仓库 `74ac97e` · **待实现**。接手模型请直接按本文分步实现、构建、验证。先读第 1、2 节，再按第 6 节逐项交付。文中的场景名、组件名和新路径是建议新增项。

**完成标志**：从蓝色小星球出发，按住 W 可沿球面绕行。按住 Space 逐渐升空，行驶越快起飞越快。飞往一颗公转中的卫星，低速自动降落或按 Ctrl 辅助降落。松开按键能随卫星移动，再次起飞可回到母星。整个过程在同一个场景内完成。

仓库中另有早期草案 `Docs/superpowers/specs/2026-12-15-astronomy-gravity-vehicle-design.md`。本任务以本文为准，**不要合并旧草案的首期范围**。

## 1. 需求边界

**已确定**

- 简单几何球体，可配置位置、半径、颜色。主星固定，附属星体做圆周公转。有球形碰撞，主星和卫星都能行驶、停留、起降。
- 载具配置字段 `canFly` 决定是否允许飞行。保留普通自行车原有玩法。太空摩托像魔女扫帚，可原地升空、悬停、自由转向，采用混合起飞与混合降落。
- 表面跟随是驾驶辅助。没有星球引力。项目已有 GLM 负责向量和旋转，Jolt 负责刚体和碰撞。复用现有 Flecs、输入和渲染设施。零新增库、零新增运行时依赖，无网络或外部数据服务。
- 本期不做自转、南北极、赤道、真实太阳系、N 体模拟、黑洞、地形、大气、复杂美术、载具切换或通用框架重构。

**下面的数值、按键细节、目录和防误触规则是原型默认值**，可按实测调节。保留混合起降行为，改动默认值时同步验收预期。

## 2. 接入现有项目

1. 新增 `Projects/SpaceBike/SpaceBike.steerproj`。沿用 Bikers 模块，独立场景、独立快照，保留原项目默认启动项。建议描述文件如下。

```json
{
  "schemaVersion": 1,
  "name": "Space Bike",
  "contentModule": "bikers",
  "startupScene": "space_bike",
  "assetRoot": "../../Assets",
  "sceneSnapshot": "Scenes/SpaceBike.snapshot.json"
}
```

2. 在 [BikersProject.cpp](../Source/Projects/Bikers/BikersProject.cpp) 的 `CreateOptions` 中，校验模块后、拒绝非 level1 场景之前，单独分派 `space_bike`。保留未知场景报错。单独设置 `createScene`，Demo 直接进入可驾驶状态，Editor 保留 Play/Pause/Stop。避免沿用 level1 的资源预检、主菜单、车灯视角限制、赛道触发器和链条音效。确认输入可用。
3. 建议在 `Source/Projects/Bikers/SpaceBike/` 下新增场景、控制器和可独立测试的计算函数。[premake5.lua](../premake5.lua) 已递归收录该项目的 cpp/hpp。实现 [GameScene](../Source/Runtime/Scene/GameScene.hpp) 接口。先读 [Application.cpp](../Source/Runtime/Core/Application.cpp) 和 [FrameScheduler.hpp](../Source/Runtime/Core/FrameScheduler.hpp) 确认调用顺序。不要另开物理循环。
4. [SceneManager.cpp](../Source/Runtime/Scene/SceneManager.cpp) 有 `generate_uv_sphere`，[RenderSystem.hpp](../Source/Runtime/Renderer/RenderSystem.hpp) 有 `add_runtime_mesh`。初始化时创建网格、材质和实体，半径只应用一次。可加几个色块作速度参照。摩托可用有明显车头的简模。提供照明、深色背景和第三人称跟随镜头，确保能辨认卫星和方向。
5. [PhysicsSystem.cpp](../Source/Runtime/Physics/PhysicsSystem.cpp) 的 `create_sphere_body` 当前创建 Dynamic，不能原样用于星体。主星用 Static，卫星用 Kinematic，摩托用 Dynamic，仅给摩托设置重力系数 0。检查碰撞层，必要时为高速摩托启用 Jolt LinearCast。不要修改全局重力、第三方源码或旧函数的默认行为。
6. [bikeController.cpp](../Source/Runtime/Physics/bikeController.cpp) 的跳跃、转向依赖世界 Y 轴。新场景使用独立控制器，避免两个控制器同时写车身。借鉴 [Jolt 星球示例](../ThirdParty/JoltPhysics/Samples/Tests/Character/CharacterPlanetTest.cpp) 的局部上方计算，跳过施加引力的代码。

## 3. 先用这组数据跑通

单位为米、秒、弧度。用场景内一张可修改的配置表即可。建议 `CelestialBody` 只保存半径，位置和颜色复用 Transform、材质。可选 `Orbit` 保存父星 ID、轨道半径、周期和初相位。用不随球体网格缩放的世界坐标算轨道。

| 天体 | 半径 | 初始球心 | 运动 |
|---|---:|---|---|
| 蓝色 A | 100 | (0, 0, 0) | 固定 |
| 灰色 A1 | 15 | (220, 0, 0) | 绕 A，半径 220，周期 120，初相位 0 |
| 黄色 A2 | 8 | (−300, 0, 0) | 绕 A，半径 300，周期 180，初相位 π |
| 红色 B | 60 | (0, 0, −500) | 固定 |

摩托从 A 顶部朝 +X 出发。原型可用半径 0.5 的球形载具碰撞体，中心出生在 (0, 101, 0)，离地净空 0.5。网格朝向与驾驶前方对齐。半径或周期非正、父星无效时给出明确错误。

每次模拟步按以下顺序执行，`dt <= 0` 时不推进。

1. 在 `Update(dt)` 用累计模拟时间求卫星下一位置。角度 `a = phase + 2π(t+dt)/period`，球心 `Cnext = parentCenter + orbitRadius * (cos(a), 0, sin(a))`。用 `BodyInterface::MoveKinematic` 在 dt 内到达目标，旋转保持不变。暂停时冻结模拟时间。
2. 用本步起点球心 C 和 `Vbody = (Cnext-C)/dt` 做相对运动计算。静止星取零速度。读取输入，更新状态，给摩托提交本步速度或等效控制力，交给已有 Jolt 更新。
3. 物理更新后在 `RefreshPlayerMotion` 等现有同步点读取实际位姿，再更新相机和显示。碰撞体和视觉网格共用同一位姿来源。不要每帧瞬移摩托或重复叠加父星位移。
4. 停止、重载时按现有所有权释放实体和刚体，清空目标、计时器和按键状态。检查暂停及编辑预览不会继续公转。

## 4. 球面驾驶和高度

计算时 P 为摩托碰撞球心，r 为摩托碰撞半径，R 为星体半径。以下 h 统一指车底净空，避免把车体中心高度直接当净空。

```text
d = length(P - C)
up = (P - C) / d
h = d - R - r
vRel = vWorld - Vbody
vUp = dot(vRel, up)
vTangent = vRel - up * vUp
forwardSpeed = max(0, dot(vTangent, tangentForward))
```

- 对每颗球计算 h，按最近表面选目标。Surface、TakingOff、Landing 锁定目标，Flying 才重新选。d 接近零时跳过归一化，恢复到安全出生点。无有效目标时允许自由飞行。
- 把上一帧的前向随旧 up 到新 up 的旋转一起转动，再投影到切平面并归一化。投影接近零时换一根不平行的参考轴。A/D 绕局部 up 转向。相机同步使用局部 up，平滑过渡，避免过球底时翻转。
- Surface 保持 `hoverHeight = 0.5`。每步根据目标切向速度预测下一径向方向 `n = normalize((P-C) + vTangentCmd*dt)`。令下一目标点为 `Cnext + n*(R+r+hoverHeight)`，以目标点和 P 的差除以 dt 得到期望世界速度。限制异常纠偏，碰撞交由 Jolt。这个公式已包含卫星位移，不再加 Vbody。
- TakingOff 和 Landing 可沿用上述方法，分别递增或递减目标净空。停在卫星上时相对速度为零，世界速度等于卫星速度。进入 Flying 时保留当前世界速度，此后解除绑定，松键逐渐制动到世界空间悬停。
- 调试时显示或记录状态、目标星体、h、相对速度、起飞门槛。无需新增完整 HUD。

## 5. 输入与状态机

W 前进，S 刹车后倒退，A/D 转向，Shift 加速。飞行时建议鼠标控制俯仰和航向，Space 沿载具上方升高，Ctrl 下降。脱离星球后保留离地姿态，避免强行回正世界 Y。无输入时平滑制动。默认巡航 40、加速上限 100、主动升降上限 20 m/s。

`canFly` 是载具配置，默认 false，太空摩托为 true。状态只保存当前驾驶行为。关闭飞行能力时禁止从地表进入起飞流程。原自行车的跳跃仍由原控制器处理。

| 当前状态 | 输入或条件 | 本步行为和下一状态 |
|---|---|---|
| Surface | 无起飞请求 | 跟随球面，高速也不自动起飞 |
| Surface | canFly 且按下 Space | 锁定当前星体，清零升速，进入 TakingOff |
| TakingOff | 持续按住 Space | 逐步加速上升，达到门槛进入 Flying，保留离地速度 |
| TakingOff | 达标前松开 | 进入 Landing，平滑回落到原星体 |
| Flying | 无降落条件 | 自由移动或悬停，高速掠过不吸附 |
| Flying | 满足下列任一降落条件 | 锁定目标，进入 Landing |
| Landing | Space 主动中断 | 优先取消降落，返回 Flying 并上升 |
| Landing | 净空接近目标且相对径向速度已足够小 | 转 Surface，保留合理切向速度 |

**混合起飞**。只在 TakingOff 且按住 Space 时执行。速度取相对地表的前进分量，倒车、卫星公转和垂直速度都不增加辅助。

```text
assist = clamp(forwardSpeed / 40, 0, 1)
requiredLiftSpeed = 10 - 8 * assist
liftSpeed = min(20, liftSpeed + 5 * dt)
targetHeight += liftSpeed * dt
if liftSpeed >= requiredLiftSpeed -> Flying
```

**混合降落**。以下为防误触的默认规则。优先判断 Space，按住时禁止降落。自动降落需要同时满足净空 ≤ 8 m、相对总速度 ≤ 12 m/s、正在靠近地表（vUp < −0.2 m/s）。悬停、上升、切向掠过都不自动吸附。刚起飞或取消降落后，等 Space 松开且重新主动靠近再允许自动降落。

- 按住 Ctrl 在远处正常下降。进入 8 m 内可主动请求降落，不受 12 m/s 限制。高速俯冲时根据制动距离提前减速，建议在 Ctrl 按住且朝表面接近时用 `vUp²/(2*brakeAcceleration)` 估计所需距离，制动加速度须为正。最后一刻才按键时仍须由碰撞挡住车体，不保证瞬停。
- 进入 Landing 后平滑对齐局部 up，降低切向速度，净空以最多 3 m/s 向 0.5 m 收敛，临近目标减速。建议净空误差 ≤ 0.1 m 且 |vUp| ≤ 0.5 m/s 时完成。取消时暂时抑制自动重入，避免状态抖动。
- 高速直撞仍有碰撞响应。“允许掠过”仅指不自动吸附。高度只参与辅助降落，不能单靠高度切换到 Flying。

## 6. 实施顺序与验收

每步通过后再做下一步。数值逻辑优先写独立 C++ 测试，参考 [现有物理测试](../Tests/Physics/BikeLateralGripTests.cpp)，不要引入测试框架。

| 步骤 | 操作 | 应看到的结果 |
|---|---|---|
| 1 场景 | 单独启动新项目，再打开原 Bikers | 新项目可见球体和摩托，原项目仍进 level1 |
| 2 公转 | 观察 A1 在模拟时间 0、30、120 秒的位置 | 依次为 (220,0,0)、(0,0,220)、(220,0,0)，碰撞同步，暂停不动 |
| 3 跟随 | 在 A 持续 W 绕一整圈，经过球底再转向 | 不脱离、不穿透、无相机翻转，稳定净空约 0.5 m |
| 4 起飞 | 固定前进速度 0、20、40 m/s 测纯逻辑 | 分别约 2、1.2、0.4 秒起飞，误差允许一个模拟步。高速不按 Space 不起飞 |
| 5 边界 | canFly=false 长按；开启后静止短按 0.5 秒松开 | 前者不飞，后者小幅离地并回落。达标后松手能悬停 |
| 6 降落 | h=5 m、相对速度 6 m/s 向下；再以 40 m/s 切向掠过 | 前者自动降落，后者继续 Flying。按 Ctrl 可请求辅助，Space 可中断且不反复吸附 |
| 7 卫星 | 降落 A1，松手停留 30 秒，再沿球面驾驶并起飞 | 相对位置稳定，随卫星走，无双倍位移。离开后不再被卫星拖动 |
| 8 回归 | 低帧率高速接近、暂停恢复、Stop 后重进两次 | 无穿球、NaN、残留刚体、重复输入或公转跳时 |

按 [README](../README.md) 的 Windows 构建流程，从仓库根目录执行。以下为新增项目后的目标命令，交接时尚未运行。

```powershell
.\premake5.exe vs2026
msbuild EngineWorkspace.slnx /m /p:Configuration=Debug /p:Platform=x64
.\Bin\Debug-x64\Demo.exe --project Projects/SpaceBike/SpaceBike.steerproj
.\Bin\Debug-x64\Editor.exe --project Projects/SpaceBike/SpaceBike.steerproj
powershell -NoProfile -ExecutionPolicy Bypass -File Tests/Build/verify-targets.ps1
```

**交付报告**附修改文件、启动命令、实测起飞时间、卫星停留结果、原关卡回归结果。若当前环境无法运行 Vulkan 或 Windows 构建，先运行能独立编译的数学与状态测试，逐条标明未验证项及原因。不得把预期结果当作实测结果。
