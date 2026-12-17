# 天空盒与环境光照

## 选择天空

1. 在 **Assets → Import Files…** 导入 Radiance HDR（`.hdr`）、PNG 或 JPEG。已有项目资源可直接使用。
2. 在 **Render Settings → Environment / IBL → Skybox source** 里筛选并选择资源，也可以把文件从 Assets 拖到选择框上。编辑视口使用纯色背景时，打开 **Show Viewport Skybox** 预览。
3. 等待 **Active sky** 显示新资源，再保存场景。替换了磁盘上的同名图片时，点击 **Reload skybox**。**Use scene default** 恢复按场景名查找 PNG 的规则。

运行中换图时，界面会同时显示当前天空和正在加载的资源。加载期间保存会保留上一张生效的图，加载完成后再保存一次即可记录新选择。读取失败时仍使用原图，面板显示错误原因。文件名相同的重新加载不会为旧文件内容创建备份。

| 输入布局 | 解释 |
| --- | --- |
| 2∶1 等距柱状全景图 | 上方为 +Y，中心为 +X，水平 3/4 处为 +Z，左右边界在 −X 处环绕。4096×2048 的输入生成每面 1024×1024 的立方体贴图。 |
| 4×3 水平十字图 | 中间一行从左到右为 −X、+Z、+X、−Z。+Y 和 −Y 分别位于 +Z 的正上方和正下方。 |

HDR 输入保留线性高光，存为 RGBA16F。PNG 和 JPEG 作为 sRGB 读取。全景图在转换时在线性空间插值。支持线性过滤和图像缩放的设备会生成完整的源 Mip 链，其余使用单级源。当前加载器不读取 EXR、KTX2 或六张独立文件。

## 把天空调暗，保持室内照明

**Background EV** 的范围为 −8 到 +8，初始值为 0。每减少一档，可见天空送入后处理的线性亮度减半。主视图和传送门视图共用这个参数。背景曝光不会重新烘焙 IBL，也不会修改 DDGI 的天空采样值。自动曝光、Bloom 和体积光仍可能影响最终画面。做对比时建议固定相机和曝光，暂时关闭 Bloom。

以 Sponza 为例，保留当前的 **Total intensity**、**Diffuse strength** 和 **Sky Intensity**，将 **Background EV** 从 0 调至 −1，观察天井中的云层和阴影里的石材。要检查探针接收的光线，可打开 [Show Sky GI Only](DDGI.md)。包含高亮太阳盘的 HDRI 可能与场景方向光共同贡献光照，导入后应检查太阳方向、强度和 **Sky Radiance Clamp**。

## 保存和更新

场景里的 `renderSettings.environment.skyboxAsset` 是相对项目 `Assets/` 的 UTF-8 路径，如 `Skybox/Atrium.hdr`。`backgroundEv` 单独存储。默认值会在保存时省略。没有显式选择时，依次查找 `Skybox/<场景文件名>.png` 和 `Skybox/StandardCubeMap.png`。

首次启动加载场景指定的天空。运行中换图在工作线程解码，图形队列上传纹理并将漫反射和 GGX 预过滤分成六面提交，沿用现有 BRDF LUT。全部完成后，渲染器在同一帧切换可见背景、IBL 和探针采样资源。旧资源会保留到引用它们的帧完成。DDGI 在后续探针更新中逐步替换旧照明，等待探针收敛后再比较最终效果。

## 验证

在仓库根目录运行 `Tests/Rendering/run-skybox-source-tests.ps1` 检查格式和方向，运行 `Tests/Rendering/run-pbr-gpu-tests.ps1` 检查背景曝光与 IBL 烘焙。在支持 Vulkan Ray Query 的设备上，构建 Release x64 后运行 `Tests/Rendering/run-sky-environment-integration-tests.ps1`，可在独立的临时项目中验证 DDGI 和关闭 Ray Query 两条路径。对照图保存在 `Intermediate/Diagnostics/sky-environment-integration`。
