# PBR Studio · 材质预览展厅

[打开 Steer 工程](PBRStudio.steerproj) · [展厅 GLB](PBRStudio.steer/Assets/Models/PBRStudio.glb) · [单球 GLB](PBRStudio.steer/Assets/Models/MaterialBall.glb) · [Blender 三视角源文件](Source/MaterialBall.blend)

![Steer Engine 的 2560 × 1440 实际画面](PBRStudio.png)

## 查看和调试

在编辑器中按 **Ctrl+O**，选择 `Projects/PBRStudio/PBRStudio.steerproj`。切换到 Game Viewport，在 16:9 视口中使用 Play 查看预设机位。也可以从仓库根目录启动。

```powershell
.\Bin\Release-x64\Editor.exe --project .\Projects\PBRStudio\PBRStudio.steerproj
```

在编辑模式中展开 **Materials**，选中 `Ball 01 PORCELAIN` 等具体网格，在 **实体属性 → PBR 材质** 里修改。改动只应用于当前实体。**恢复原始材质** 可退回 GLB 中的预设。铭牌、球托和展台分别位于 **Pedestals** 和 **Stage**，灯光位于 **Studio lighting**。

| 位置 | 编号与材质 | 建议观察 |
| --- | --- | --- |
| 上排 | 01 瓷釉、02 黄金、03 玫瑰金、04 镜面铬、05 压纹石墨 | 介质与金属的高光颜色、粗糙度、法线与 AO |
| 中排 | 06 红色清漆、07 丝绒、08 拉丝钛、09 漫透射、10 蜂窝浮雕 | 双层反射、边缘绒光、各向异性方向、背面受光和 POM |
| 下排 | 11 海绿色玻璃、12 蜡、13 薄膜、14 发光表盘、15 碳纤维 | 条纹折射与吸收、散射、干涉色、发光强度和清漆下的织纹 |

展厅使用 Deferred、固定曝光、三盏方向光、专用柔光箱环境图、TAA 和 SSAO。默认关闭 SSR 和 SSGI，方便单独观察材质响应。可以在 Render Settings 里切换这些效果。预览图来自引擎的实际合成输出。

## 单独使用 GLB

- **PBRStudio.glb** 包含 15 颗独立材质球、铭牌、阶梯、背景与 13 张内嵌 PNG。预设相机、灯光和渲染设置保存在 [Main.scene.json](PBRStudio.steer/Scenes/Main.scene.json)。单独导入 GLB 时使用目标场景的灯光与环境图，外观可能不同。
- **MaterialBall.glb** 是一颗带底座的中性球，底座中心落在原点，Y 轴向上，球半径为 1。球体和底座是分开的节点。只需选择 `Ball 01 CLAY` 即可独立试材质。
- 凹槽、外圈、中心弧面和分层底座均为实际网格。三个角度的 [Blender 5.2 文件](Source/MaterialBall.blend) 共享同一套球体网格和材质，保留了可编辑的环线。下图使用 Blender Cycles 渲染，用于检查轮廓。
- 玻璃球保留闭合曲面。当前引擎透明通道双面绘制且不写深度，因此玻璃三角形按展厅主视角从远到近排列。绕到球后方可能看到背面覆盖。球后的小型竖条是折射参照物。
- 材质使用 glTF 2.0 及 KHR 材质扩展。POM 高度与 SSS 参数通过 `material.extras.steer` 存储，其他查看器可能忽略它们。参见[引擎材质说明](../../Docs/PBR-Stages.md)。

![Blender 三个角度的中性球](MaterialBall.png)

## 重新生成

以下命令在仓库根目录运行，使用 Blender 5.2 和 Python 3。生成时会覆盖两个 GLB、项目场景、环境图、Blender 样板与三视角图片。重新生成前请另存手动修改。展厅截图需在引擎中重新拍摄。

```powershell
$blender = 'E:\Blender\blender.exe'
& $blender --background --factory-startup --python-exit-code 1 -P Tools/PBRStudio/build_models.py
py -3 -B Tools/PBRStudio/build_scene.py
& $blender --background --factory-startup --python-exit-code 1 -P Tools/PBRStudio/build_reference.py
```

[模型脚本](../../Tools/PBRStudio/build_models.py) 创建网格、参数与纹理，由 Blender 导出几何，再写入标准和引擎扩展。[场景脚本](../../Tools/PBRStudio/build_scene.py) 按 GLB 图元顺序生成实体和摄影棚环境。[三视角脚本](../../Tools/PBRStudio/build_reference.py) 使用同一母版生成可编辑的 Blender 文件。修改 GLB 节点或图元顺序后要重新生成场景。

两个 GLB 均通过 glTF Validator 结构检查，并分别在 Steer Engine 实际加载和渲染。此版本校验器没有覆盖 KHR_materials_diffuse_transmission 的语义，已在引擎导入日志中确认 09 号球的漫透射因子为 0.72。
