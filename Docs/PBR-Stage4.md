# 第四阶段 · 玻璃、体吸收、次表面散射和薄膜

[四阶段总览](PBR-Stages.md) · [拖动对比](PBR-Gallery.html#4) · [上一阶段 · 特殊表面](PBR-Stage3.md)

## 同机位对比

### 调整前

![透射关闭的玻璃样板、普通蜡质底色和无薄膜球](Images/PBR/phase4-before.png)

### 调整后

![绿色玻璃的折射条纹、蜡体褶皱的散射和角度相关的干涉色](Images/PBR/phase4-after.png)

| 样板 | 观察位置 | 由 0 开启的参数 |
| --- | --- | --- |
| 左 · 玻璃 | 对照球外的直条纹，观察球内弯曲和绿色吸收 | 透射 1，IOR 1.5，粗糙度 0.09，厚度 1.916 乘厚度图，吸收色 (0.21, 0.87, 0.78)，衰减距离 1.35 |
| 中 · 蜡 | 观察明暗交界和纵向凹槽，尤其是暗侧的暖色 | 强度 0.93，散射色 (1, 0.44, 0.23)，半径 0.18 |
| 右 · 薄膜 | 观察高光过渡与球缘随厚度变化的色带 | 强度 1，膜 IOR 1.47，厚度图映射到 95–440 nm |

对照图的玻璃样板在两帧都走透明绘制，以排除切换管线本身的差异。在实际场景中，透射因子大于 0 会将整个绘制批次转入透明阶段，即使贴图中部分像素的透射为 0。

## Glass / Volume

1. 选择金属度为 0 的材质，给背后放置带线条的物体。调高透射，再从零增加厚度。材质的基础 IOR 同时影响界面反射和内部折射。厚度 0 对应薄片，沿原视线采样。厚介质根据折射方向和厚度估计出射点，并投影到当前视图。粗糙折射使用中心值和额外 8 次采样。画面边缘过渡到预滤环境，关闭 IBL 时该兜底为黑。
2. [KHR_materials_transmission](https://github.com/KhronosGroup/glTF/blob/main/extensions/2.0/Khronos/KHR_materials_transmission/README.md) 取线性 R。[KHR_materials_volume](https://github.com/KhronosGroup/glTF/blob/main/extensions/2.0/Khronos/KHR_materials_volume/README.md) 的厚度图取线性 G。透射分走非金属漫反射能量，保留表面高光。基础色仍会染色，想单独看吸收时可设白色。
3. 体吸收按通道计算 `T = attenuationColor ^ (thickness / attenuationDistance)`。距离 0 是无限远的内部表示，关闭吸收。引擎直接用场景单位描述有效厚度，不自动根据模型缩放或背面深度计算真实路径长度。缩放模型后可能需要重调。
4. [SceneComposition.cpp](../Source/Runtime/Renderer/RenderUtilities/SceneComposition.cpp) 在绘制透明物前提供只读 HDR 背景。主视图 Deferred 复用合成结果，Forward 在 MSAA 解析后按需复制，传送门使用各自全分辨率或半分辨率视图。普通透明物体无需额外快照。透明通道只读不透明深度，沿用排序、预乘 Alpha 和时域响应遮罩。

**边界**　单层屏幕空间近似无法重建被遮挡和屏幕外的几何体，也不模拟多次内反射、焦散或透明物体之间的相互折射。玻璃不会投射实心阴影或有色阴影，透明阶段的光不会反馈到本帧 SSGI。与 Alpha Blend 叠用会额外受原有覆盖率影响。缩略图缺少完整场景背景，适合看材质趋势。

## Subsurface Scattering

- [前向着色](../Assets/Shaders/pbr_layers.glsl) 将漫反射余弦与归一化包裹光混合。半径控制包裹量，权重逐通道乘散射色和非金属份额。透明、前向与只做局部着色的视图可以看到明暗边界变软。
- [延迟光照](../Assets/Shaders/deferred_lighting.glsl) 额外进行空间扩散。按投影和视深将半径换算成像素，限制为视图高度的 1/4 和 40 像素两者中的较小值。不到 0.75 像素时保留局部结果。20 个螺旋采样点按每通道宽度做归一化加权，拒绝不同轮廓参数、法线差异过大、表面距离过远的样本。只替换漫反射分量，高光和自发光保持局部细节。
- 此算法使用有限屏幕邻域，与[屏幕空间散射研究](https://www.iryoku.com/separable-sss/)中的可分离实现有所区别。它不能还原耳朵等部位的真实背面厚度。同参数且靠得很近的表面仍可能串色。SSS 像素保留镜面 IBL，延迟 SSR 跳过其专用编码。SSGI 光源取扩散后的漫反射，额外自发光仍可见，但在该分支不参与二次反弹。
- glTF 自定义参数写入材质的 `extras.steer`，例如 `{"subsurfaceFactor":0.8,"subsurfaceColor":[1,0.4,0.2],"subsurfaceRadius":0.05}`。要观察空间扩散请用 Deferred、不透明、非金属材质和局部光源。

## Iridescence

遵循 [KHR_materials_iridescence](https://github.com/KhronosGroup/glTF/blob/main/extensions/2.0/Khronos/KHR_materials_iridescence/README.md) 的输入通道。强度取 R，薄膜厚度按 G 在最小值和最大值之间插值。没有厚度图时直接使用最大值。膜 IOR 独立于基础 IOR。可从 1.3、400 nm 开始旋转相机。

[光学函数](../Assets/Shaders/pbr_optics.glsl) 从底材 F0 估算等效基底折射率。对 s 和 p 偏振分别组合两界面反射，使用 `4π n d cosθ / λ` 计算相位，取 650、535、455 nm 三个代表波长并抑制高阶振荡。直射和环境光使用角度相关响应。三波长与简化金属折射率会影响色相，不能用于光谱测量。

## 数值验证

在 RTX 2060 SUPER 上运行 [DeferredGpuTests](../Tests/Rendering/DeferredGpuTests.cpp)。白底、正入射、IOR 1.5 时实测透射率 0.959961。吸收红通道设为 0.25，在 1 倍和 2 倍衰减距离处分别读到 0.239990 与 0.059998。测试也检查了倾斜法线下厚玻璃与薄片的取样差别。局部点光源照亮平面蜡时，延迟扩散相对前向局部结果的最大通道增加量为 0.0136032，最大减少量为 0.00447845。这些是受控小场景的线性 HDR 读数。
