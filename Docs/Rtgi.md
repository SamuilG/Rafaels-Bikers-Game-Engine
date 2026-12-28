# 逐像素 RTGI · Phase 11.1

在 **Deferred → Render Settings → Global Illumination** 中勾选 **Enable GI**，将 **GI Method** 切到 **Ray traced GI (RTGI)**。实时状态显示追踪分辨率、每帧主射线预算和不可用原因。选择其他 GI 方法可继续使用原有 DDGI、Visibility slices、Ray march 或 Radiance Cascades。没有保存过 RTGI 的关卡默认保持旧方案。

RTGI 使用 Vulkan Ray Query，工作于延迟渲染主视图。启用 **Enable SSGI fallback** 后，设备不支持或光追场景准备失败时使用所选的 SSGI 方法。关闭回退后保留常规照明。Forward、专用光追调试视图、传送门内部视图不运行此效果。

## 一套通用起点

| 控件 | 默认值 | 调节影响 |
| --- | --- | --- |
| Bounce gain | 1 | 局部反弹的线性增益，不影响直射光 |
| Sky diffuse | 1 | 乘以环境总强度。关闭 IBL 后不提供天空漫反射 |
| Half-resolution RTGI | 开 | 宽高各减半，奇数向上取整。关闭后每个内部渲染像素独立追踪 |
| Samples per pixel | 1 | 每个有效采样点 1–4 条主射线。提高采样数能减小噪声，射线预算线性增加 |
| Sun shadows at hits | 开 | 在命中点检测主方向光遮挡。每条主射线最多追加一次阴影查询 |
| GI ray distance | 80 | 场景单位，范围 1–500。超出范围的几何不再挡住天空，过小会漏光 |
| Origin bias | 0.025 | 沿表面法线偏移发射点。过小容易自相交，过大容易穿过薄墙 |
| Radiance limit | 8 | 对每次命中的线性辐亮度按最大颜色通道限幅。降低可减少孤立亮点，也会削弱小光源 |
| RTGI history | 0.94 | 历史权重上限，范围 0–0.98。增大有利于静止画面，减少有利于快速变化的光源 |

**Reset RTGI tracing** 复位追踪参数，保留当前方法、回退开关和统一增益。RTGI 强制采用[统一标定](GiLighting.md)，回切后可继续用原有标定。**GI quality** 在这里调整回退预算。多次漫反射仍是 DDGI 专用选项。

建议先固定相机和手动曝光，在相同机位检查太阳、局部灯、天空总强度和材质。再用间接光、天空和可见度诊断区分局部反弹、天空填充和漏光，最后恢复眼适应与后期。不要靠改变每关的追踪距离来调亮暗。可见度显示 0–1 的余弦加权天空可见比例。近处小结构在半分辨率下丢失时，可切到全分辨率对照。

## 实现与成本

1. 从主视图深度重建世界位置，用几何法线偏置射线起点。在着色法线的半球内按余弦采样。跳过背景、无效法线和特殊遮罩像素。主射线查询和现有反射、接触阴影复用同一份场景加速结构。有效命中可以位于屏幕外。
2. 使用刚体三角形法线、重心坐标和 DDGI 共用的低分辨率材质代理，计算线性自发光以及方向光、点光、聚光灯照亮表面的单次漫反射。主方向光可额外检测投影物和透明裁剪。其他灯在反弹点省略阴影。第一版没有动态蒙皮几何的二次命中、递归反弹、透明折射或传送门穿透。可见角色能接收间接光。
3. 辐亮度与遮挡率分开积累。未命中比例用于调制现有漫反射天空辐照度贴图，因此天空遮挡是标量近似。主光照让出天空漫反射，保留直接光、镜面 IBL 和原有反射。完全金属材质不会凭空获得漫反射。
4. 复用屏幕 GI 的运动矢量、两套历史和 HDR 合成。按重投影后的深度和法线逐点验证历史，刚显露的像素重新计龄。水平和竖直两次滤波在深度断层或法线突变处停止。水平结果复用原始采样图。半分辨率时按几何引导重建，全分辨率直接读取。无匹配样本的细边使用保守遮挡，部分细线可能偏暗。
5. 预算按内部渲染宽高计算，开启超分辨率时可能小于显示尺寸。1280 × 720 半分辨率 1 样本上限为 230,400 条主射线，1920 × 1080 同设置为 518,400 条。全分辨率 4 样本的主射线上限是半分辨率 1 样本的 16 倍。优先保留半分辨率 1 样本，必要时再关闭命中点太阳阴影并检查漏光。

## 回归测试

重新生成工程并构建 Release x64 的 Editor、Demo 和着色器，随后在仓库根目录运行以下脚本。

```powershell
.\Tests\Rendering\run-ray-reflection-integration-tests.ps1 -Phase111
.\Tests\EditorUI\run-gi-lighting-tests.ps1
.\Tests\Project\run-generic-project-tests.ps1
```

测试输出在 `Intermediate/Diagnostics/rtgi`。五关固定统一增益与 RTGI 预算，保留各关原有灯光、环境和手动曝光。三个 Sponza 关卡与两个 Bikers 实机关卡分别比较 DDGI、SSGI 和 RTGI，第一关另测墙角。每组预热 80 帧，记录 80 帧 GPU 时间。Bikers 在第 140 帧固定世界和相机进行三种方法对照，另将运动中的 60 帧写到 `motion.csv`。强制关闭光追的独立进程验证回退及禁用回退。

`gi_ms` 为当帧对应方法的 Frame Graph 分组耗时。RTGI 包含追踪、时域、两次空间滤波与 HDR 合成。共享加速结构构建、运动矢量和反射等开销应结合 `frame_ms` 查看。主射线预算是理论上限，实际发射数会因无效表面跳过而更低。

### Bikers 第二关显存和 TLAS 复测

先构建 Release x64。退出其他渲染实例后执行下列命令。每轮都用独立进程加载第二关，保留磁盘和驱动缓存。

```powershell
.\Tests\Rendering\run-ray-reflection-integration-tests.ps1 -RtgiMemory -ColdStarts 3
.\Tests\Rendering\run-ray-reflection-integration-tests.ps1 -RtgiMemory -FixedResolution 1080p -ColdStarts 2
```

默认测试为 720p 延迟渲染、统一光照 Balanced、半分辨率 RTGI。输出位于 `Intermediate/Diagnostics/rtgi-memory`，显式指定分辨率时另建同名子目录。

- `summary.csv` 分开统计骑行第 40–99 帧、第 110–139 帧及静止预热后的 80 帧。优先比较第一个窗口，避免同步截图干扰。TLAS 时间包含完整构建和原地更新，计数差取窗口末帧减首帧。拾取物等引起的实例布局变化可能让各在途帧槽分别完整构建一次。
- `heaps-summary.csv` 按显存堆列出 VMA 的实际分配量、保留块大小和驱动用量。支持 `VK_EXT_memory_budget` 时，最小余量按同一帧的预算减用量计算。负值提示驻留压力，单凭该值无法确认驱动换页。不同统计口径有重叠，请勿相加。
- 每轮的 `level2` 目录保留逐帧计时、显存和截图。用 `fixed-lit.png` 与 `fixed-indirect.png` 对比街道。拾取物会旋转，骑行速度会改变相机和动态物体的位置，实际骑行截图不适合直接逐像素比较。
