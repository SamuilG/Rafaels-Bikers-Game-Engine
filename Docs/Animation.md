# 骨骼动画

## 在编辑器中试用

1. 在通用项目中导入 [walkingCharacter.glb](../Assets/Models/walkingCharacter.glb)，从资源面板把它拖入场景。这个模型有一个行走片段。骑手 [character.glb](../Assets/Models/character.glb) 没有动画片段，可以用来调试静止姿态和 IK。
2. 在场景层级中选中角色组或其中一个蒙皮网格，从 **窗口 → 动画编辑器** 打开面板。勾选 **骨架** 后，在 **骨架与 IK** 中选择节点，查看骨架和时间轴上的变换关键帧。
3. 未进入预览时，选择启动片段或状态，设置自动播放、循环和速度。点击 **预览**，拖动时间轴定位动作，在 **事件** 页点击 **在播放头处添加事件**。时间单位为秒。
4. 点击 **停止预览**，确认启动设置并保存场景。进入 Play 检查根运动和事件。预览使用播放器副本，拖动时间轴不会移动场景实体或发送事件。Play 中的临时调试修改会随 Stop 丢弃。

时间轴支持查看导入的 TRS 关键帧、定位和编辑事件。要修改原始骨骼曲线，需在制作工具中修改并重新导出 GLB。导出时请关闭稀疏访问器（sparse accessor），当前加载器不支持这种编码。

## 配置待机、行走和跑步

准备一个在同一骨架上包含 Idle、Walk、Run 三个片段的 GLB。状态、事件和混合点引用该模型内的片段索引。更换模型或重新排列片段后，请重新检查绑定。

1. 在 **状态机** 中添加浮点参数 `Speed`，初始值设为 0。新建 `Idle` 状态，选择 Idle 片段。
2. 新建 `Move` 状态并创建一维混合树。选择 `Speed`，设置两个按阈值升序排列的点，例如 1 对应 Walk，4 对应 Run。第一个片段决定循环时长，相邻片段按相同的归一化进度采样。
3. 添加 `Idle → Move` 过渡，条件为 `Speed > 0.1`，时长 0.2 秒。再添加 `Move → Idle`，条件为 `Speed <= 0.1`。同一过渡的所有条件都须成立。系统按列表顺序选择第一个命中项，混合期间暂缓自动跳转。
4. 选择 `Idle` 作为启动状态。在预览中改变参数，观察状态切换。运行时由游戏逻辑更新 `Speed`。手动选择片段会退出状态机，重新选择状态即可恢复。

## 运行时接入

通用场景导入带蒙皮的 GLB 时会走角色加载流程，不会为每个网格自动创建物理刚体。每次导入创建一个 `SkeletonInstance`。同一模型的不同角色共享只读 `SkeletonAsset`，各自保留播放器、局部姿态、IK 设置和蒙皮矩阵。每个角色只有一个代表实体带有 `AnimatorComponent`，每个蒙皮部件都可通过 `SkinComponent::instance` 访问同一个实例。

`RenderSystem::load_animated_model` 返回代表实体。在已经取得代表实体 `owner` 的情况下，可直接更新参数。

```cpp
const auto& component = owner.get<engine::AnimatorComponent>();
auto& player = component.Controller();
player.SetParameter("Speed", speedMetersPerSecond);
```

需要手动切换时，在动作触发点调用一次 `player.PlayState(component.instance->asset->clips, "Move", 0.2f)`。直接播放可用 `Play(clips, "Walk", 0.2f)` 或 `Play(clips, 0)`。调用会从起点重新播放，找不到名称或索引时返回 `false`。索引 `-1` 选择静止姿态。负速度表示倒放。

- **事件**　订阅 `EventType::AnimationMarker`。回调中的 `AnimationMarkerEvent` 含代表实体 `entityId` 和标记名 `marker`。事件排队派发，处理时应确认实体仍然有效。过渡期间读取目标动作的标记，混合树只读取权重占优的片段。每个实例每步最多派发 4096 个标记。
- **根运动**　在 **根运动** 页选择包含位移的节点，按需启用旋转提取。运行时把增量应用到角色的蒙皮部件，对应通道回到静止值。带 `PhysicsBody` 或 `RiderBinding` 的部件由物理或车辆系统控制。混合模型里的非蒙皮附件需要另外绑定。
- **IK 和限制**　选择连续的父、子、孙三个节点，配置末端目标和弯曲方向参考点（Pole）。二者使用同一空间，可选模型空间或世界空间。IK 支持权重和拉伸。系统依次处理骑手姿态、骑手 IK、通用双骨 IK、相对静止旋转的 XYZ 角度限制。最后的角度限制可能使末端偏离目标。
- **保存**　通用场景的 `models[].animator` 每次导入保存一份启动配置、状态机、事件、根运动、IK 和约束。旧场景可省略此字段。播放时间、过渡中的姿态、预览和矩阵缓存不写入场景。

## 实现与诊断

- [模型导入](../Source/Runtime/Scene/model_loader/engine_model.cpp) 合并关节影响，保留每顶点权重最大的四项并归一化。动画采样支持 STEP、LINEAR 和 CUBICSPLINE。
- [播放器](../Source/Runtime/Animation/Animator.hpp) 负责时间、采样、过渡、事件和根运动。[骨架求解](../Source/Runtime/Animation/AnimationSystem.cpp) 按父节点优先的顺序计算模型空间变换，乘以逆绑定矩阵生成蒙皮矩阵。
- [绘制批次](../Source/Runtime/Scene/SceneManager.cpp) 对同一实例的同一 skin 复用矩阵区间。当前每帧最多上传 2048 个矩阵。空间不足时跳过放不下的批次，可查询 `SceneManager::SkippedSkinDraws()`。

在仓库根目录用 PowerShell 运行下面的回归测试。集成测试需要已构建的 Release 引擎和可用的 Vulkan 设备。

```powershell
./Tests/Animation/run-animation-tests.ps1
./Tests/EditorUI/run-animation-editor-tests.ps1
./Tests/Project/run-generic-project-tests.ps1
./Tests/Project/run-generic-play-integration-tests.ps1
./Tests/Project/run-generic-play-integration-tests.ps1 -BikersLevel2Only
```
