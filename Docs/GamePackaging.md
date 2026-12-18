# 打包游戏

用编辑器或命令行把一个已保存的场景导出为 Windows x64 独立游戏。两个入口都调用 `Tools/Package-Game.py`。生成的游戏包含运行所需的资源和编译后的着色器，玩家无需安装编辑器、Python 或 Visual Studio。

## 在编辑器中操作

1. 打开已保存的工程，停止播放。首次使用空白工作区时，先选择「文件 → 保存工程」。
2. 选择 **工程 → 打包游戏…**（**Project → Package Game...**）。默认选中当前场景，也可以改选工程中的其他场景。这个选择不会修改工程的启动场景。
3. 填写游戏名称和输出目录。游戏名称用于文件夹、EXE 和 ZIP。默认同时生成 ZIP。
4. 选择 **保存并打包**，先将当前场景的修改写回工程。要直接使用磁盘上的场景，选择 **打包已保存的场景**。打包其他场景时只提供后者。单独编辑的 UI 文件请先在 UI 编辑器中保存。
5. 可以关闭窗口继续编辑。点击菜单栏上的进度文字可重新打开。成功后选择 **打开输出目录**。遇到错误可查看 **打开打包日志**。

默认构建会增量编译 Release 播放器和着色器。只修改了场景、模型、音效或 UI 时，可勾选 **复用已编译的播放器和着色器**。第一次打包、更改引擎、C++ 游戏逻辑或着色器之后，请用默认构建。

## 交付和检查

例如名称为 `BikersDemo` 的关卡 1 在默认目录下生成以下内容。

```text
Bin/Packages/BikersDemo-level1-Win64-<时间戳>/
  BikersDemo.zip
  BikersDemo/
    BikersDemo.exe
    Game.json
    Scenes/Main.snapshot.json
    Assets/
    gamecontrollerdb.txt
    README.txt
    Manifest.json
```

分发 ZIP 或完整游戏目录。玩家应先完整解压，再双击 EXE。游戏需要 Windows x64 和支持 Vulkan 1.4 的显卡及驱动。不要单独移动 EXE。

每次打包先在输出目录内的临时目录中完成编译产物复制、场景与资源检查、游戏自检和可选 ZIP 校验，成功后才发布新目录。已有版本保留。构建日志和阶段报告按任务保存在 `Intermediate/Packaging`。同一引擎工作区同一时刻只允许一个任务使用共享的编译输出。

`Manifest.json` 记录目标、场景 ID、时间和除清单自身以外各文件的大小与 SHA-256。可以在游戏目录运行 `.\BikersDemo.exe --validate`，返回码为 0 表示工程描述、场景数据和模块加载前检查通过。此检查无需 GPU。发布前仍建议解压到独立目录实测画面、交互和音效。

## 命令行

在引擎根目录运行。构建机需要 Python 3.9 或更高版本、Visual Studio 2022 或 2026 的桌面 C++ 工作负载与 Windows SDK，并准备好项目的 Git LFS 资源。编辑器从 PATH 中查找 `py.exe` 或 `python.exe`。

```powershell
python Tools/Package-Game.py --project Projects/Bikers/Bikers.steerproj --scene level1 --name BikersDemo
python Tools/Package-Game.py --project Projects/Bikers/Bikers.steerproj --scene level2 --name BackToLeeds --output-dir "D:\Game Builds"
python Tools/Package-Game.py --project Projects/Sponza/Sponza.steerproj --scene pbr-studio --skip-build --no-zip
python Tools/Package-Game.py --project Projects/PBRStudio/PBRStudio.steerproj
```

| 参数 | 行为 |
| --- | --- |
| `--project` | 必填，提供已保存的工程文件路径 |
| `--scene` | 选择场景 ID，省略时读取工程启动场景 |
| `--name` | 游戏文件名，默认取工程文件名去除扩展名 |
| `--output-dir` | 指定版本目录的父目录，默认 `Bin/Packages` |
| `--no-zip` | 仅发布可运行目录 |
| `--skip-build` | 复用本机上一次编译的 SteerPlayer 和着色器 |

进程成功返回 0，失败返回非零。保留的 `Tools/Package-BikersDemo.py` 入口固定打包 Bikers 关卡 1，使用旧版目录约定，已存在目标时需传入新的 `--destination`。

## 维护与扩展

- 支持 `scene` 工程和原生 `bikers` 模块的两个关卡，每包选择一个场景。保留场景文件名，以便解析同名天空盒。关卡 1 的跟随相机和旧 UI 动画清理只作用于导出副本。
- `Tools/steer_assets.py` 收集场景模型、外部贴图和缓冲区、粒子、天空盒、运行时 UI 引用以及原生游戏资源。新增由 C++ 动态加载的文件时，请同步扩充该模块的资源清单和测试。
- `premake5 --player --no-dlss` 生成独立的 SteerPlayer 构建目标。播放器只从 EXE 旁的 `Game.json` 和本地资源启动。接入新的原生内容模块时还需在播放入口注册工厂，并在导出器中加入模块与场景类型校验。
- 运行 `python -B -m unittest discover Tests/Build -p "test_steer*.py"` 检查依赖收集、路径安全、重复发布、失败清理和清单内容。
