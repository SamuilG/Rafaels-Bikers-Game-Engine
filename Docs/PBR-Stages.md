# Steer Engine · PBR 四阶段技术记录

[打开离线滑动对比页](PBR-Gallery.html)　·　[基础光照与环境烘焙](PBR.md)　·　[对比图渲染程序](../Tests/Rendering/MaterialGallery.cpp)

| 阶段与技术文档 | 从左到右看这三处 | 固定机位原图 |
| --- | --- | --- |
| [01　材质实例与基础反射](PBR-MaterialInstances.md) | 瓷釉的镜面色和 IOR、浮雕法线与 AO、发光纹理 | [调整前](Images/PBR/phase1-before.png) · [调整后](Images/PBR/phase1-after.png) |
| [02　多层表面](PBR-Stage2.md) | 红漆的窄反射、绒布边缘、清漆与绒毛叠加 | [调整前](Images/PBR/phase2-before.png) · [调整后](Images/PBR/phase2-after.png) |
| [03　特殊表面](PBR-Stage3.md) | 铜球的方向性高光、背光叶脉、砖墙视差 | [调整前](Images/PBR/phase3-before.png) · [调整后](Images/PBR/phase3-after.png) |
| [04　高级光学](PBR-Stage4.md) | 玻璃后的条纹、蜡体暗槽、薄膜干涉色 | [调整前](Images/PBR/phase4-before.png) · [调整后](Images/PBR/phase4-after.png) |

## 在项目里调试

1. 选中一个具体网格，在 **实体属性 → PBR 材质** 修改。首次编辑创建当前实体的实例，纹理来自源模型。保留需要的结果时请在编辑模式保存。Play 中的临时调整不会回写到编辑场景。
2. 基础参数保留在面板顶部，新增参数分组展开。先把金属度设为 0，选一个有环境高光和侧光的机位。布料调 Sheen，叶片调 Diffuse Transmission，车漆调 Clear Coat。POM 需要高度数据，SSS 的空间扩散要在 Deferred 不透明物体上看。
3. 比较前后请固定曝光、灯光和视角，关闭仅显示 SSGI 等诊断视图。SSR 和 Bloom 可暂时分开观察。**恢复原始材质** 删除实例，**应用旧版着色参数** 在 glTF 实体上写入一份兼容参数，**应用全部 glTF 材质参数** 则写入文件参数。这些操作会清除当前的手调值。

## 现有画面的变化与兼容边界

| 条件 | 渲染影响 |
| --- | --- |
| glTF 共享材质没有手动覆盖 | 当前工作区自动使用源文件的材质参数。若模型依赖旧版法线倍率 2.5、自发光倍率 5 或缺贴图时的黑色发光，观感可能变化。实例恢复后也使用源值。具体资产差异见[第一阶段记录](PBR-MaterialInstances.md) |
| glTF 已带扩展 | 有效系数会自动启用对应效果。含透射的绘制改走透明阶段，深度、实心投影和 GI 来源会随之变化。资产并未按名称自动涂覆材质 |
| 未声明扩展、旧场景覆盖 | 新层权重默认 0，Sheen 颜色默认黑，POM 比例默认 0。只含第一阶段字段的有效实例可以读取，保存时补全新字段。旧实例保留其自身参数。程序网格沿用旧版基础系数 |
| 没有法线图或 UV 退化 | glTF 缺法线图时使用几何法线。退化的切线或法线数据有回退路径，避免整片变黑或出现无效浮点数 |
| 开启清漆、绒毛、各向异性、漫透射、薄膜或 SSS | 改变局部反射、漫反射与 GI 能量。延迟反射保留一条方向，SSS 仅保留镜面环境光，不做 SSR 替换。多层镜像、透明物相互折射和焦散未实现 |
| 工程升级 | 着色器绑定与 C++ 结构体均有变化。重新生成项目后统一构建 Engine、BikersProject、Editor 与着色器。旧版静态库与新版头文件混链可能在原生场景初始化时访问错误的成员偏移 |

本次材质改动未更改场景曝光、IBL 强度、SSGI 半径、色调映射及传送门裁剪的默认值。对比图的曝光只用于测试棚。

## 参数、贴图与存储

[材质定义](../Source/Runtime/Scene/MaterialInstance.hpp) → [导入](../Source/Runtime/Scene/model_loader/engine_model.cpp) → [双语面板](../Source/Runtime/UI/MaterialInspector.hpp) → [存档](../Source/Runtime/Scene/MaterialSerialization.hpp) → [绘制表](../Source/Runtime/Renderer/RenderUtilities/MaterialTable.hpp) → [GPU 绑定](../Source/Runtime/Renderer/MaterialResources.inl)。

扩展贴图共新增 13 个槽。引擎支持 TEXCOORD_0 与恒等 UV 变换。不能使用的扩展纹理保留因子并回退，独立高度图不存在时关闭对应 POM。将不同色彩空间的用途指向同一张图片可能创建两份 GPU 纹理。编辑器可开关扩展贴图并调整系数，贴图资源通过模型导入。

| Set 1 绑定 | 语义与通道 | 数据类型 |
| --- | --- | --- |
| 0–7 | 既有基础色、金属粗糙度、自发光、法线、AO、镜面强度和镜面色 | 保留第一阶段约定 |
| 8 / 9 / 10 | 清漆 R、清漆粗糙度 G、清漆法线 RGB | 线性 |
| 11 / 12 | 绒毛色 RGB、粗糙度 A | sRGB、线性 |
| 13 | 各向异性方向 RG、强度 B | 线性 |
| 14 / 15 | 漫透射 A、透射色 RGB | 线性、sRGB |
| 16 | POM 高度 R | 线性 |
| 17 / 18 | 玻璃透射 R、体厚度 G | 线性 |
| 19 / 20 | 薄膜强度 R、厚度 G | 线性 |
| 21 | [MaterialUniform](../Source/Runtime/Renderer/RenderUtilities/MaterialUniform.hpp)，11 个 vec4 | std140，176 字节，分配时按设备对齐 |

Set 0 保留场景参数与 4 个采样器，Set 2 预留给蒙皮，透明阶段 Set 3 绑定当前视图的只读背景。透明管线布局合计需支持至少 26 个片元采样器和相应的采样图像。每次绘制的 push constants 仍为 128 字节。共享材质使用模型级只读缓冲，实例按帧隔离。增加了描述符数量、贴图加载和着色分支成本，尚无跨设备帧时统计。

## 延迟材质编码

不增加颜色附件。在[几何阶段](../Assets/Shaders/pbr_fragment.glsl)可取得切线、清漆法线和所有贴图时完成复杂材质求值，再由[光照阶段](../Assets/Shaders/deferred_lighting.glsl)识别标签。这样节省 G-buffer 带宽，但复杂材质的被遮挡片元也可能产生光照开销。仅开启 POM 的材质仍沿用普通路径。

| GMaterial.r | GMaterial.gba | GAlbedo.rgb | GEmissive.rgb / a |
| --- | --- | --- | --- |
| ≥ 0，普通 AO | 原有介电参数 | 基础色 | 自发光 / 金属度 |
| ≤ −1，分层 | 漫反射与自发光之和 | GI 接收权重 | 已计算的 HDR / 打包反射响应 |
| −1 到 0 之间，散射 | 仅含局部漫反射 | GI 接收权重 | 已计算的 HDR / 打包散射权重 |

分层粗糙度由 `−r − 1` 还原。散射分支的 `−r` 是归一化投影半径。两类扩展 Alpha 用每通道 4 位的平方根编码，在半浮点中保存有符号整数。[SSR](../Assets/Shaders/ssr_trace.glsl) 和 [GI 合成](../Assets/Shaders/ssgi_composite.frag) 使用逐像素读取，避免把编码当作金属度，或再乘一次 AO 和 Fresnel。

## 如何复现

在仓库根目录执行以下 PowerShell 命令。需有 Visual Studio x64 C++ 工具、项目的 glslc 和 Vulkan 设备。最后两项需要已生成的 VS 工程和一致的 Release x64 库。截图脚本会重新生成本目录下的 8 张图。

```powershell
.\Tests\Project\run-generic-project-tests.ps1
.\Tests\Project\run-sponza-project-tests.ps1
.\Tests\EditorUI\run-material-inspector-tests.ps1
.\Tests\Rendering\run-pbr-gpu-tests.ps1
.\Tests\Rendering\run-deferred-gpu-tests.ps1
.\Tests\Rendering\run-shadow-caster-tests.ps1
.\Tests\Rendering\run-material-gallery.ps1
.\Tests\Rendering\run-anti-aliasing-integration-tests.ps1
.\Tests\Project\run-generic-play-integration-tests.ps1
```

### 截图方法

四组均为生产着色器在程序化样板上的 Vulkan 离屏结果。每组只改变文档列出的参数，保留网格、光源、环境贴图、相机、分辨率和后处理。第一阶段复现已有基础控制，第二、三阶段分别从附加项关闭开始，第四阶段从透射、散射、薄膜均为零开始。图像反映同版本效果开关，不能代表旧二进制和新二进制的完整场景差异。

前三组用 Forward，第四组用 Deferred 和透明阶段。3072 × 1152 线性 HDR 经 2 × 2 合并、曝光 1、ACES 和 sRGB 输出为 1536 × 576 PNG。Bloom 强度为 0，未使用后期图片编辑。脚本逐图检查 Alpha 和上下各 12 行背景，按每像素 RGB 绝对差之和大于 9 统计变化，每个分区要求超过 2000 个变化像素。

| 阶段 | 左 | 中 | 右 |
| --- | ---: | ---: | ---: |
| 01 | 135830 | 131624 | 29640 |
| 02 | 79259 | 143389 | 129547 |
| 03 | 97720 | 108268 | 43350 |
| 04 | 137250 | 69784 | 104782 |

### 本机验证记录 · 2026-12-15

- NVIDIA GeForce RTX 2060 SUPER。两次独立渲染产出的 8 对同名文件 SHA-256 全部相同。跳过未启用层的纹理读取后再渲染，8 张图仍与原图逐字节一致。跨驱动、跨设备不要求逐字节一致。
- 通用项目与 Sponza 导入覆盖 7 项 glTF 扩展、13 个新贴图槽、颜色空间共图、缺图回退和旧版存档。300 像素宽的真实 ImGui 面板测试覆盖中英文、八组控件、旋转单位、恢复和 POM 回退。
- 前向与延迟 GPU 对照共 24 组，最大 HDR 通道绝对误差 0.00390625。另测空间扩散、玻璃厚度与吸收、分层 SSR 和两种扩展标签的 GI 接收。玻璃数据见[第四阶段](PBR-Stage4.md)。
- 隐藏编辑器集成测试通过 Deferred 背景复用、Forward MSAA、全尺寸及半尺寸传送门、移除玻璃时停止复制、TAA 与视口尺寸切换。计时帧图回读有延迟，因此在 Pass 列表不变的材质切换中允许等待在途帧完成。
- 阴影投射体、通用场景和 Bikers 的 Play 回归通过。初次混用旧静态库时，Bikers 原生场景因粒子纹理字典的成员偏移相差 32 字节而崩溃。同步编译库后，同一套测试完成了启动、保存、重开、暂停、重启与停止。既有 UI 动画仍报告部分目标元素缺失。
- 环境未安装 Vulkan 验证层。本记录涵盖像素读回、实际设备执行和帧图断言，未验证其他显卡或驱动。
