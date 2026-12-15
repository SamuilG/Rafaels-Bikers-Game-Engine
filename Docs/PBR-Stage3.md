# 第三阶段 · 各向异性、漫透射和视差遮蔽

[四阶段总览](PBR-Stages.md) · [拖动对比](PBR-Gallery.html#3) · [下一阶段 · 高级光学](PBR-Stage4.md)

## 同机位对比

### 调整前

![各向同性金属、背光叶片和法线贴图砖墙](Images/PBR/phase3-before.png)

### 调整后

![各向异性高光、叶脉透光和砖缝视差](Images/PBR/phase3-after.png)

| 样板 | 保持不变 | 由 0 开启 |
| --- | --- | --- |
| 左 · 拉丝铜 | 金属度 1，粗糙度 0.29 | 各向异性 0.97，方向旋转 0.36 弧度，约 20.6° |
| 中 · 叶片 | 背光、基础色纹理和叶脉遮罩 | 漫透射 0.85，透射色 (0.52, 1, 0.16) |
| 右 · 砖墙 | 同一张高度图和法线图，法线倍率 0.73 | UV 比例 0.038，最高 64 步 |

## Anisotropy

按 [KHR_materials_anisotropy](https://github.com/KhronosGroup/glTF/blob/main/extensions/2.0/Khronos/KHR_materials_anisotropy/README.md) 读取线性贴图。RG 从 [0,1] 映射到 [−1,1] 并归一化，B 乘强度。无图时沿 U 方向。材质面板角度用度，glTF 和场景保存弧度。保持灯光不动，旋转 90° 可验证高光的长短轴是否对调。

[着色器](../Assets/Shaders/pbr_layers.glsl) 从变形后的世界位置与 UV 导数重建切线基，保留镜像 UV 的手性，再将轴投影到扰动法线的切平面。UV 退化时使用正交基。直射 GGX 的两轴参数为 `αx = mix(α, 1, strength²)` 和 `αy = α`，D 和 Smith 同时采用椭圆分布。环境反射采用三次预滤环境采样近似，SSR 仍使用一条反射方向。UV 接缝处、导出的切线与重建切线不一致时，方向可能跳变。

## Diffuse Transmission

适合薄叶片和窗帘。将灯放到背面，金属度设为 0。按 [KHR_materials_diffuse_transmission](https://github.com/KhronosGroup/glTF/blob/main/extensions/2.0/Khronos/KHR_materials_diffuse_transmission/README.md) 用 Alpha 调制比例，sRGB 颜色贴图调制透射色。背光项按 `max(0, −N·L) × 透射色 × 比例 / π` 计算，叠加介质吸收和剩余能量权重。正面漫反射按未透射比例保留，环境光读取反向法线的辐照度。全金属不产生漫透射。

它保留原有深度、裁剪模式和遮挡。背后物体的轮廓不会穿出来，不自动启用双面绘制或彩色投影。SSGI 接收端采用正面漫反射权重，无法透过叶片追踪屏幕外背光。

## Parallax Occlusion Mapping

在 POM 面板选择高度来源并调整 UV 比例。独立高度图用线性 R，1 是外表面，0 是深处。其余来源依次为基础色 R、AO R、法线 A、基础色 A。基础色 R 使用采样后的线性值。独立图禁用或所选通道没有来源图时，编辑器禁用调节，GPU 将比例归零。

- 在切线空间沿视线从表面进入高度场，正视约 8 步，掠射逐渐提高到设定上限，范围 8–64。用原始 UV 梯度选择高度图 mip。找到首次穿越后再二分 5 次。
- 主材质贴图、法线、Alpha 和扩展贴图共用偏移后的 UV。POM 单独开启沿用普通延迟光照。比例过大会在掠射角和图集边缘出现拉伸或越界采样。
- 几何轮廓、碰撞体、深度与阴影投射网格保持不变。裁剪材质的轮廓细节与阴影可能不完全对齐。无高度数据时优先使用法线贴图。

### 自定义 glTF 输入

在单个 `materials[i]` 中加入以下片段。示例假定 textures 已有索引 3。字段对应 [MaterialInstance.hpp](../Source/Runtime/Scene/MaterialInstance.hpp)，扩展读取见 [engine_model.cpp](../Source/Runtime/Scene/model_loader/engine_model.cpp)。

```json
{
  "extras": {
    "steer": {
      "heightTexture": { "index": 3 },
      "heightSource": 0,
      "parallaxScale": 0.035,
      "parallaxSteps": 32
    }
  }
}
```

[GPU 测试](../Tests/Rendering/PbrGpuTests.cpp) 覆盖旋转轴、背光和高度图的纹理偏移。[延迟渲染用例 22](../Tests/Rendering/DeferredGpuTests.cpp) 将各向异性与背光放在同一材质上做前向对照。[面板测试](../Tests/EditorUI/MaterialInspectorTests.cpp) 覆盖角度换算和高度通道切换。
