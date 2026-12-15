---
task_id: space-bike-prototype
stage: delivery
author: Claude
date: 2026-12-15
run_mode: auto
---

# 微型星球与太空摩托｜交付报告

- 对应交接文档：`Docs/SpaceBikeHandoff.md`
- 实现分支：`space-bike-handoff-grill`（基于 `74ac97e`）
- 当前环境：macOS + Apple clang 17，无 Windows/MSVC、无 `pwsh`、无 Vulkan 运行时；Engine/Demo/Editor 未在本机构建，Windows 实机验收项见下文“未验证项”。

## 修改/新增文件

### 玩法（Bikers 内容模块）
- `Source/Projects/Bikers/SpaceBike/SpaceBikeConfig.hpp`
  - 天体/轨道/载具配置表、默认原型数据、`ValidateSpaceBikeConfig`（半径/周期/父星/自环/环/出生点等明确报错）。
- `Source/Projects/Bikers/SpaceBike/SpaceBikeMath.hpp`
  - 轨道位置解析（double 模拟时间）、相对运动/净空计算、混合起飞门槛、局部坐标系构造、追尾相机、制动距离辅助。
- `Source/Projects/Bikers/SpaceBike/SpaceBikeController.hpp/.cpp`
  - Surface / TakingOff / Flying / Landing 状态机、混合起飞、混合降落（含防误触/中断抑制）、相对卫星运动、鼠标视角策略、安全出生点恢复与输入防护。
- `Source/Projects/Bikers/SpaceBike/SpaceBikeScene.hpp/.cpp`
  - `GameScene` 实现：运行时网格/材质、静态/运动学/动态球体、深色背景（`renderOverrides.iblEnabled=false`）、方向光与补光、参照色块、追尾相机、遥测日志、Shutdown 清理。
- `Source/Projects/Bikers/BikersProject.cpp`
  - 在拒绝非 `level1` 场景前单独分派 `space_bike`；Demo 直接进入可驾驶状态，Editor 保留 Play/Pause/Stop；不加载 level1 的资源预检/UI/音频。
- `Projects/SpaceBike/SpaceBike.steerproj`
  - 新项目描述文件；未预创建 `Scenes/SpaceBike.snapshot.json`。

### 引擎新增（仅增量）
- `Source/Runtime/Physics/PhysicsSystem.hpp/.cpp`
  - 新增 `create_static_sphere_body`、`create_kinematic_sphere_body`、`create_vehicle_sphere_body`（重力系数 0、LinearCast、无阻尼）；未修改 `create_sphere_body`、全局重力或第三方源码。

### 测试与计划
- `Tests/Physics/SpaceBikeLogicTests.cpp`（纯 C++/GLM，无 Jolt 依赖）
- `Tests/Physics/SpaceBikePhysicsTests.cpp`（Jolt 集成测试）
- `Tests/Physics/run-space-bike-logic-tests.ps1`
- `Tests/Physics/run-space-bike-physics-tests.ps1`
- `Docs/SpaceBikeHandoff.md`（交接规格入库）
- `tasks/plan.md`、`tasks/todo.md`

## 构建与启动命令（Windows）

```powershell
.\premake5.exe vs2026
msbuild EngineWorkspace.slnx /m /p:Configuration=Debug /p:Platform=x64
.\Bin\Debug-x64\Demo.exe --project Projects/SpaceBike/SpaceBike.steerproj
.\Bin\Debug-x64\Editor.exe --project Projects/SpaceBike/SpaceBike.steerproj
powershell -NoProfile -ExecutionPolicy Bypass -File Tests/Build/verify-targets.ps1
powershell -NoProfile -ExecutionPolicy Bypass -File Tests/Physics/run-space-bike-logic-tests.ps1
powershell -NoProfile -ExecutionPolicy Bypass -File Tests/Physics/run-space-bike-physics-tests.ps1
```

## 本机实际运行结果（macOS clang++）

> 说明：以下为本机独立编译并真实运行的结果；不是 Windows/Vulkan 实机验收。

### 纯逻辑测试（`SpaceBikeLogicTests`）— 全部通过
- 配置默认值与校验：非正半径/周期/轨道半径、无效/自引用/成环父星、无效出生点、重复名称、非正制动加速度均抛错。
- 公转解析位置：A1 在 0/30/120 秒依次为 `(220,0,0)`、`(0,0,220)`、`(220,0,0)`。
- 相对运动与混合起飞门槛：`RequiredLiftSpeed(0/20/40) = 10/6/2`。
- 固定前进速度起飞的纯逻辑实测：0 m/s → **2.0167 s**（2.00 s + 1 个模拟步）；20 m/s → **1.2000 s**；40 m/s → **0.4000 s**（允许误差为一个模拟步）。
- `canFly=false` 长按 Space 不进入起飞；短按 0.5 秒离地后回落并回到 Surface；达标后松手在世界空间悬停（实测净空约 14.90 m，速度衰减至 <0.05 m/s）。
- 自动降落：h=5 m、相对速度 6 m/s 向下触发 Landing，最大下降速率 3.00 m/s，完成后净空收敛至 0.5 m 附近；40 m/s 切向掠过保持 Flying；Ctrl 在 8 m 内可请求降落且不受 12 m/s 限制；远处 Ctrl 正常下降；Space 中断 Landing 并抑制重复吸附，重新靠近后可再次降落。
- Surface 整圈绕行：净空全程 `[0.49999, 0.50001] m`，经过球底无 NaN、无相机翻转。
- 卫星 A1：停留 30 秒相对位置稳定在 `(0,16,220)`（随卫星公转无倍速位移）；沿表面驾驶、起飞离开后不再被卫星拖动。
- 重生/保护：球心近零距离恢复到 A 顶部出生点；`dt<=0` 不推进；非有限输入被清理，非有限速度触发安全重生。
- 飞行输入：仅捕获鼠标时生效；鼠标右移向右偏航、上移抬头；A/D 绕局部 up 转向；Landing 平滑对齐局部 up。

### Jolt 集成测试（`SpaceBikePhysicsTests`，本机用 `ThirdParty/JoltPhysics` 源码编译静态库后运行）— 全部通过
- 运动学球 `MoveKinematic` 公转：A1 在 0/30/120 秒到达 `(220,0,0)`、`(0,0,220)`、`(220,0,0)`；暂停冻结与恢复无跳时。
- 摩托重力系数 0 不受全局重力影响；普通动态球仍受重力（确认未改全局重力）。
- 静态球碰撞：摩托撞向星球后中心距离恢复至 100.5000，不穿透。
- 运动学卫星碰撞：卫星推动摩托，末态分离距离 15.500，不穿透。
- 高速 100 m/s 撞击 + LinearCast：全程不穿透、无 NaN。
- 既有 `Tests/Physics/BikeLateralGripTests.cpp` 在同一 Jolt 构建上 50 个场景全部通过。

### 编译语法检查
- 在 macOS 上对 `SpaceBikeScene.cpp`、`BikersProject.cpp`、`PhysicsSystem.cpp` 做了 `clang++ -std=c++23 -fsyntax-only` 对完整引擎头文件的语法检查，均无错误（检查时对既有 `ModelAssetResources.inl` 的 libc++ `std::to_string` 歧义做了临时未提交绕过，已还原）。

## 未验证项（需要 Windows/Vulkan 实机）

| 交接步骤 | 未验证内容 | 原因 |
|---|---|---|
| 1 场景 | `Demo/Editor --project Projects/SpaceBike/SpaceBike.steerproj` 实际渲染；原 Bikers 仍进 level1 | 本机无 Windows/Vulkan 构建 |
| 2 公转 | 引擎内卫星实体视觉与碰撞同步、暂停不动 | 逻辑/Jolt 测试已验证，实机渲染未跑 |
| 3 跟随 | 实机整圈驾驶、经过球底相机表现 | 纯逻辑轨迹/相机已测，实机未跑 |
| 4 起飞 | 实机键位输入与手感 | 纯逻辑已测，实机未跑 |
| 5 边界 | 实机 `canFly` 配置切换与短按 | 纯逻辑已测，实机未跑 |
| 6 降落 | 实机自动/辅助降落与 Space 中断 | 纯逻辑已测，实机未跑 |
| 7 卫星 | 实机降落 A1、停留 30 秒、起飞回母星 | 逻辑与 Jolt 公转已测，实机未跑 |
| 8 回归 | 低帧率高速实机、暂停恢复、Stop 后重进两次、原关卡回归 | 本机无 Vulkan/Windows |
| 构建 | `premake5.exe vs2026`、MSBuild、`verify-targets.ps1` | 本机无 MSVC/PowerShell |

## 实现取值备忘（原型默认值，按文档可调）
- 巡航 40 / 加速 100 / 倒退 15 / 主动升降上限 20 m/s；转向 2 rad/s；地面加速 20、制动 25；飞行加速 25、飞行制动 12；着陆净空速率上限 3 m/s、切向制动 15、对齐速率 6/s；自动降落 8 m / 12 m/s / 靠近 0.2 m/s；取消/起飞后自动重入延迟 0.5 s；鼠标灵敏度 0.0022 rad/px。
- 深色背景通过 `mState->renderOverrides.iblEnabled = false` 实现，并在 `Shutdown` 重置；`SpaceSun` 主方向光 + `SpaceFill` 补光。
- 出生点为 A 顶部 `(0,101,0)`，网格 +X 为车头前方（明显锥形车头 + 尾翼）；四个彩色参照球（`SpaceMarker1..4`）围绕 A。