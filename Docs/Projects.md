# 编辑器工程

## 通用场景工程

不带参数启动 Editor 会创建未保存的通用工作区。可以导入 GLB 模型、编辑实体、游戏相机和粒子，再使用 **File → Save Project As… / Ctrl+Shift+S** 选择保存目录及 `.steerproj` 文件名。未保存工作区的 **Save Project / Ctrl+S** 也会打开同一保存对话框；已保存工程的 Ctrl+S 更新当前工程。

例如保存为 `MyWorld.steerproj` 时，编辑器在旁边建立 `MyWorld.steer/` 数据目录，存放独立的 `Assets/` 和场景文件。移动或备份工程时，需要将描述文件和对应的数据目录一起处理。首次保存会复制当前资源目录；以后保存也会同步资源，以包含后来加入的资产。保存成功后继续编辑原世界，不会重置相机或丢失当前编辑状态。重新打开工程后使用其自己的资源目录。

在 Windows 编辑器的 **Assets → Import Files…** 中，可以从项目外选择一个或多个文件。文件复制到当前资源目录，遇到同名文件时自动加编号。带外部贴图或缓冲文件的 GLB 会导入到单独目录，并一并复制模型目录及其子目录中引用的文件。导入的 GLB 仍可从 Assets 拖入 Scene Viewport。保存通用工程后，模型和依赖会随工程一起重开。

### 一个工程保存多个关卡

通用工程的各个场景共用一份 `Assets/`。每个场景单独保存实体、层级、模型实例、材质参数、物理配置、灯光、相机、粒子和渲染设置。修改引用的资源文件会影响所有使用该资源的场景。

每个场景可以在 **Render Settings → Environment / IBL → Skybox source** 选择[天空盒和 HDRI 环境](SkyEnvironment.md)。自动模式优先使用 `Assets/Skybox/<场景文件名>.png`，找不到时使用 `Assets/Skybox/StandardCubeMap.png`。如果另存场景会改变自动匹配结果，编辑器会将原天空资源路径写入新场景，两个场景仍可共用同一张图。

| 文件（File）菜单 | 效果 |
| --- | --- |
| 新建场景…（New Scene…） | 输入名称，保存或放弃当前修改后，切换到仅含默认相机和方向光的新场景。首次使用时先选择工程文件，将原场景保存为 Main。 |
| 场景另存为…（Save Scene As…） | 将当前画面连同未保存的改动复制为新关卡，继续编辑副本。原场景磁盘文件保持原样。 |
| 打开场景（Open Scene） | 从列表中选择关卡。勾选项是当前场景，启动项有单独标记。切换前可以保存、放弃修改或取消。 |
| 保存工程（Ctrl+S） | 保存正在编辑的场景并同步资源，保留其他场景和启动项。 |
| 工程另存为…（Ctrl+Shift+S） | 把全部关卡、共享资源、当前修改和启动项一起保存到另一份工程。 |
| 设为启动场景（Set as Startup Scene） | 立即更新工程的启动项。场景本身的修改仍需 Ctrl+S 保存。 |

窗口标题显示当前工程和关卡。**Play** 使用当前编辑场景，包括未保存的修改。**Stop** 后才可以切换和保存。重新打开工程、从独立窗口启动或执行 `Demo --project <工程文件>` 时，加载磁盘上保存的启动场景。切换时编辑器先检查目标场景及模型，再重建窗口和世界。

旧版单场景工程继续显示为 `Main`。添加第二个关卡后，`.steerproj` 自动使用版本 2，`contentModule` 仍为 `scene`，`scenes` 列表记录每个场景的稳定 ID、显示名和相对路径，`startupScene` 指向其中一个 ID。场景显示名可用中文。文件位于数据目录的 `Scenes/` 下，例如 `Main.scene.json`、`scene-2.scene.json`。版本 2 工程需要使用支持多场景的 Editor 和 Demo 打开。

### 编辑与运行

未保存工作区默认包含 `MainSun` 方向光。灯光实体出现在 Scene Hierarchy，也可用 **Add Directional Light** 添加。选中灯光后，Entity Inspector 可编辑类型、颜色、强度、高光倍率、局部照射方向，以及阴影开关、距离、级联分界、强度、接收偏移、过滤半径和混合宽度。高级深度设置提供光栅常量/斜率偏移及投影深度余量。Lighting 面板使用同一组控件。

在 **窗口 → 渲染设置 → 阴影贴图分辨率**（Window → Render Settings → Shadow map resolution）中可切换每层尺寸。三级方向光级联与一个聚光灯共用四层 D32 数组。1024、2048、4096 三档分别占用约 16、64、256 MiB，另计传送门缓存。传送门按画面覆盖率选择分辨率，最高使用所选档位。降低分辨率能节省显存，细小投影的边缘会变软。切换后立即生效，停止 Play 后保存场景即可保留设置。旧场景默认使用 4096。

方向光使用普通实体变换，局部方向表示光线传播方向；实体旋转同时改变照明和阴影方向。选择主方向光指定唯一的 CSM 光源，其他方向光提供额外照明。主光始终保留在 GPU 的 16 灯预算中。场景、Game 和传送门共用这项选择；关闭阴影时不会退回固定太阳方向。光源与阴影配置随通用工程文档或原生快照保存，Play 使用编辑配置，Stop 恢复编辑世界。

未保存工作区和已打开的通用工程都支持 Play。进入 Play 时从完整编辑场景创建独立运行世界，使用游戏相机，并推进物理与粒子等运行系统。Pause 冻结模拟，Stop 恢复原编辑世界及未保存改动。通用工程不自动生成单车控制器、关卡逻辑或 HUD；这些仍属于具体游戏内容。`Demo --project <file.steerproj>` 也可运行保存的通用场景。

**File → Open Project… / Ctrl+O** 打开已有 `.steerproj`；**New Project** 返回新的未保存工作区。原生 Bikers 工程继续使用下面的专用关卡工厂和快照流程，不能靠另存为通用场景转换其 C++ 玩法。

## Sponza 示例工程

共享入口为 `Projects/Sponza/Sponza.steerproj`。先执行 `git lfs install` 和
`git lfs pull`，构建 Editor 及 Shaders，再通过 **File → Open Project… / Ctrl+O**
打开它。默认启动的 **Main** 保留 Sponza 的模型、层级、相机、灯光、传送门与渲染设置。
编辑模式下选择 **文件 → 打开场景 → PBR Studio**，可在第二个场景中预览 15 个材质球。
展开 **Materials** 选择单个球体即可调材质，在 16:9 游戏视口中按 **Play** 查看预设机位。
停止播放后，可从同一菜单切回 **Main**，或打开第三个场景 **Color Room**。
第三关沿用 **Main** 的相机、太阳光、天空盒和渲染设置。展开 **Color Room** 和
**Columns** 可分别选中四面墙、地面、天花板和八根方柱。可编辑的 Blender 源文件
位于 `Projects/Sponza/Source/ColorRoom.blend`。

工程文件旁的 `Sponza.steer/` 包含场景、资源及保存所需的所有权标记，复制时需要一起保留。
实际引用的 Sponza 模型是 `Assets/Models/sponza.glb`（约 50 MB），并不依赖此前超出
GitHub LFS 上限的 2.3 GB `Assets/Sponza.glb`。着色器使用本版引擎的编译产物。
详情见 [Sponza 工程说明](../Projects/Sponza/README.md)。

以后需要共享的修改请在 `Projects/Sponza` 这一份工程中保存；原先
`Intermediate/Packages` 下的副本仍独立存在，不会自动同步到此处。

## 单车 Demo 工程

工程入口是 `Projects/Bikers/Bikers.steerproj`。版本 2 清单通过 `contentModule: bikers` 选择单车内容模块，默认启动 `level1`。两关共用 Assets，各自保存场景数据。旧版单关 Bikers 工程仍可打开。

- **Level 1** 由原生工厂创建，`kind` 为 `snapshot`，编辑改动存入 `Scenes/Main.snapshot.json`。
- **Level 2 - BackToLeeds** 的 `kind` 为 `document`，完整场景存入 `Scenes/BackToLeeds.scene.json`，引用 `Assets/Leeds-Streets-TreeLOD-PBR-Repaired.glb`。街区模型包含 57,962 个静态部件，场景保留原有主光、环境光、相机配置和后处理。进入 Play 后在公路上生成单车与骑手，镜头切到跟随。第二关的玩家尺寸和相同踩踏节奏下的车速均为第一关的 75%。从出生点直行可收集弹簧、喇叭、收音机和六个油罐，报纸在最后一个油罐前方的路侧。车灯和道具灯随玩家和道具生成，停止运行后移除。火箭终点保留在第一关。

两关共用操作。用中键在 Game Viewport 捕获鼠标，交替点击鼠标左右键踩踏，A/D 转向，S 刹车或倒车。拾取道具后可用空格跳跃、F 鸣笛，电台开场广播结束后可用 N 切歌、M 静音。↑/↓ 可逐个增加或撤销油罐。

按 C 设置信标，进入极速后长按 R 1.5 秒打开传送门，骑行时按 Q 关闭。第一关和第二关的极速门槛分别为 36 m/s 和 27 m/s。死亡后长按 R 在原地复活。跟随相机下按 0 切换受限视野。按 T 进入自由相机，用 WASD 移动、E/Q 升降，按住鼠标左键连续扫描，右键进行高斯扫描，Y 记录当前视野，单引号键清除扫描与快照，再按 T 返回跟随相机。

## 打开与运行

1. 构建解决方案并启动 `Bin/Debug-x64/Editor.exe`。
2. 选择 File → Open Example Project，或者 Open Project… / Ctrl+O 选择 `.steerproj`。
3. 场景层级、车辆、关卡与资源会一起加载。编辑态停止玩法、物理和游戏动画，保留场景变换传播、自由相机和编辑器渲染。编辑相机初始定位在单车出生点附近。
4. **文件 → 打开场景 → Level 2 - BackToLeeds** 切换到利兹街区，选择保存、放弃或取消。**Ctrl+S** 只保存当前关卡。第一关使用场景快照，可以用 Ctrl+Shift+O 重新读取。第二关使用“保存场景”写入完整场景文档。
5. 顶部 **Play** 在同级的 **Game Viewport** 标签中运行游戏；**Pause / Resume** 暂停或继续模拟，**Stop** 恢复进入运行前的编辑场景和未保存改动。运行时可切回 Scene Viewport，使用独立的编辑相机查看场景。只有激活 Game Viewport 后，游戏才接收玩家输入。
6. **Project → Run Saved Project in Separate Window** 在独立窗口运行当前关卡的磁盘版本。仓库根目录执行 `Bin\Release-x64\Demo.exe --scene level2` 可直达第二关。运行打包副本时加上 `--project <Bikers.steerproj 的路径>`。
7. 停止运行后，File → Close Project 返回空工作区。

Scene / Game 目前共用渲染目标，以同级标签切换，不能拆成同时显示的两个视口。已有布局会自动加入 Game 标签，保留其他面板的布局。运行期间禁止保存/加载场景快照及切换工程，避免把运行时变化写入编辑工程。

每个场景（包括未打开工程的空工作区）都会创建 `PlayerCamera` 实体，默认采用与 Scene Viewport 相同的 Free 相机、75° FOV 和初始机位。Game Viewport 在未 Play 时可直接用中键捕获/释放鼠标、鼠标转向、WASD/方向键移动、E/Q 升降和 Shift 加速；切换视口或开始输入属性会停止该视口的相机输入。编辑时移动或调整 FOV 会更新实体的保存配置，游戏运行时的临时镜头变化独立保留。

在 Scene Hierarchy 中选中 `PlayerCamera`，或者点击 Scene 中的相机图标，即可在 Entity Inspector 编辑模式、镜头、轨道和遮挡参数，Free 模式可修改位置和旋转。场景快照保存相机配置与机位；Play 复制未保存的配置，Stop 恢复原编辑世界。已有快照中的相机配置优先于默认值，传送门和剧情接管时锁定编辑。

Scene Viewport 默认显示玩家相机图标和 5 米视锥预览线框，分别通过 View → Player Camera Icon / Player Camera Frustum 开关控制。预览保持真实位置、方向、FOV、宽高比和近平面，标有 `Preview 5.0 m` 的末端是显示用截面，不是游戏相机的远裁剪面。View → Camera Frustum Display 可调整预览距离，或开启 Use Camera Far Clip 检查完整裁剪范围。此设置不改变游戏渲染距离。悬停图标可查看真实相机参数。

线框与粒子图标一样属于编辑器叠加层，隔着模型也可观察，不出现在 Game Viewport 或独立 Demo 中。其宽高比随同级视口的尺寸变化。完整范围模式保留真正的齐次裁剪；由于实际远端可达 1000 米，在近距离观察时仍可能只看到被 Scene 视口裁剪后的部分棱线。

编辑态会根据单车位置刷新玩家相机预览，不推进物理、触发器或相机动画；Play 时跟随实际游戏相机，Pause 时保持暂停姿态，Stop 后恢复编辑态预览。图标资源为 `Assets/Textures/CameraIcon.png`，打包工程时会随 Assets 一起复制；旧外部资源包缺少该图片时显示字母 C 作为替代。

第一关 Play 时重新构造游戏实例，同步已有同名实体的变换、启用状态、物理形状和粒子设置，新增或删除的实体无法完整复制。第二关 Play 时从编辑世界的完整场景文档创建独立运行实例，包含尚未保存的改动。两关 Stop 后都恢复原编辑世界。

两个程序均支持 `--project <工程文件>`，相对命令行参数在切换资源目录之前解析。工程内部路径始终相对工程文件，不依赖启动时的工作目录。

## 工程内容与打包

仓库中的工程引用 `../../Assets`，便于复用现有资源。运行 `Tools/Package-BikersProject.ps1` 后，`Intermediate/Packages/Bikers` 包含：

- `Bikers.steerproj`：资源根改为本目录下的 `Assets`。
- `Assets/`：完整资源树，包括模型、贴图、声音、UI、字体及已编译着色器。
- `gamecontrollerdb.txt`：输入系统使用的手柄映射。
- `Source/`：单车内容模块、关卡、车辆控制器与 HUD 源文件。
- `Scenes/BackToLeeds.scene.json`、已有的 `Scenes/Main.snapshot.json` 和使用说明。

整个目录可移动到其他位置，由本版 Editor 打开。脚本遇到已存在的输出目录会停止；可通过 `-Destination` 指定新目录。包不携带引擎程序或完整引擎源代码。

## 构建和生命周期

`BikersProject.lib` 只编译一次单车内容，Editor 和 Demo 均链接该库与 Engine；Engine 不依赖具体内容模块。宿主注册通用 `scene` 和原生 `bikers` 两种入口，未知模块或启动场景会明确报错。共享的 `blank` 入口属于 Engine，供 Editor 和 Demo 实例化通用场景。

打开项目先验证描述文件和关键资源；验证失败保留当前工作区。成功的打开/关闭请求在当前帧结束后退出旧 Application，销毁世界及 GPU/ImGui 资源，再按新资源根创建应用。UI 静态缓存、字体指针、旧回调和场景实体命名计数随生命周期重置，避免跨项目引用旧资源。项目布局单独存放在 `.steer/Editor.ini` 和 `.steer/Demo.ini`。

## 当前边界

这是原生 C++ 内容工程。关卡构造和玩法仍由 BikersProject 编译提供，打开工程不会编译代码或热加载 DLL；修改 C++ 后需重新构建内容模块和宿主。

第一关的快照只保存既有命名实体的变换、材质、灯光、相机、渲染和粒子等覆盖项。第二关的出生点和玩法由单车模块提供，运行中的车辆及骑手不会写入编辑场景。两关通过菜单手动切换。
