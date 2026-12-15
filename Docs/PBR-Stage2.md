# 第二阶段 · Clear Coat 和 Sheen

## 同机位对比

从左到右观察红色漆球、紫色褶布和深蓝色复合涂层。两帧仅切换本阶段的材质参数。完整拍摄方法见[对比索引](PBR-Stages.md)。

### 关闭两层

![关闭清漆与绒毛的前向渲染结果](Images/PBR/phase2-before.png)

### 开启两层

![清漆、绒毛和两者组合的前向渲染结果](Images/PBR/phase2-after.png)

| 样板 | 调整前 | 调整后 |
| --- | --- | --- |
| 左 · 红漆 | 金属度 0.55，粗糙度 0.54 | 清漆 1，清漆粗糙度 0.095 |
| 中 · 绒布 | 金属度 0，粗糙度 0.84 | 绒毛色 (0.76, 0.29, 0.72)，粗糙度 0.48 |
| 右 · 复合层 | 金属度 0.18，粗糙度 0.68 | 绒毛色 (0.06, 0.37, 0.65)，粗糙度 0.32，清漆 0.91，清漆粗糙度 0.15 |

## 清漆层

在实体的 PBR 材质面板展开 Clear Coat。对粗糙度 0.45 的深色车漆，将权重从 0 调到 1，清漆粗糙度从 0.35 调到 0.08。观察光源的倒影是否逐渐收窄，底漆的宽高光仍应存在。把金属度从 0 调到 1 时，底层反射变为有色金属，最上层仍为无色介质。

- 遵循 [KHR_materials_clearcoat](https://github.com/KhronosGroup/glTF/blob/main/extensions/2.0/Khronos/KHR_materials_clearcoat/README.md) 的输入约定。权重乘 R，粗糙度乘 G，法线贴图独立解码，XY 乘 normal scale。无清漆法线时使用未叠底层凹凸的插值法线。
- 外层使用固定 F0 为 0.04 的 GGX 和高度相关 Smith 可见性，反射权重近似为 `coat × (0.04 + 0.96 × (1 − V·H)⁵)`。底层直射光乘剩余透过率。粗糙度下限 0.03，避免极窄高光数值发散。
- 环境光按独立清漆法线与粗糙度读取预滤环境和 DFG。底层按视角衰减。延迟 SSR 仍只有一条反射射线，使用混合粗糙度和压缩后的合计反射响应，无法同时表现两层方向不同的镜像。

## 绒毛层

在粗糙的非金属布料上调 Sheen 颜色和粗糙度。黑色关闭。将视线转向布料边缘和褶皱，可以看到有色纤维光泽。应在正常着色视图观察。在 SSGI Only 中看不到这层高光。

- 参考 [KHR_materials_sheen](https://github.com/KhronosGroup/glTF/blob/main/extensions/2.0/Khronos/KHR_materials_sheen/README.md)。颜色贴图按 sRGB 解码，粗糙度取 Alpha。采用 Charlie 分布和 Ashikhmin 可见性。粗糙度越小，光泽越集中于切线方向。
- 用 96 × 96 的半球中点积分估算方向反照率 E。按 9 档视角余弦和 9 档粗糙度在着色器内插值，积分量为 `D × V × NoL`。对光线和视线取较大的 E，减少底层反射，并限制掠射能量。环境部分用余弦卷积和 E 近似宽纤维光泽，未另烘焙 Charlie 专用环境图。
- 顺序从内到外为基础材质、绒毛、清漆。自发光独立合成。关闭附加层保留普通 GGX 路径。

## 验证与代价

使用 [PBR GPU 测试](../Tests/Rendering/PbrGpuTests.cpp) 检查清漆高光和 Charlie 反射，再用 [Deferred GPU 用例 21](../Tests/Rendering/DeferredGpuTests.cpp) 同时开启两层核对 HDR、法线、覆盖和深度。直射光每盏多计算对应的反射项，环境光增加清漆预滤和 DFG 查询。着色器根据每次绘制的统一参数跳过关闭的层及其贴图采样。若整层已启用，贴图局部的黑色遮罩仍需采样才能确定该像素是否有贡献。

实现见 [pbr_layers.glsl](../Assets/Shaders/pbr_layers.glsl) 和 [pbr_lighting.glsl](../Assets/Shaders/pbr_lighting.glsl)。Sponza 布帘只有在源文件声明 Sheen 或手动设置了绒毛色时才会出现该光泽，未按资源名称自动添加。

[拖动对比](PBR-Gallery.html#2) · [下一阶段 · 特殊表面](PBR-Stage3.md)
