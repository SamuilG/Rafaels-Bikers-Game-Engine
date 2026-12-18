"""Build the Windows x64 Level 1 player, then stage and verify a portable ZIP."""
import argparse
import json
import math
import os
from pathlib import Path
import shutil
import subprocess
import zipfile


ROOT = Path(__file__).resolve().parents[1]
ASSETS = ROOT / "Assets"
PLAYER = ROOT / "Intermediate/BikersDemo/Bin/Release-x64/BikersDemo.exe"


def build():
    vswhere = Path(os.environ["ProgramFiles(x86)"]) / "Microsoft Visual Studio/Installer/vswhere.exe"
    msbuild = subprocess.check_output(
        [vswhere, "-latest", "-products", "*", "-requires", "Microsoft.Component.MSBuild",
         "-utf8", "-find", r"MSBuild\**\Bin\amd64\MSBuild.exe"], encoding="utf-8"
    ).splitlines()
    if not msbuild:
        raise RuntimeError("Install Visual Studio 2022 with the x64 C++ toolchain.")
    subprocess.run([ROOT / "premake5.exe", "--bikers-demo", "--no-dlss", "vs2022"],
                   cwd=ROOT, check=True)
    subprocess.run([msbuild[0], "BikersDemo.sln", "/p:Configuration=Release", "/p:Platform=x64",
                    "/m:2", "/v:minimal", "/nr:false", "/p:CL_MPCount=5"], cwd=ROOT, check=True)


def resources():
    for model in ("Level", "character", "tbikeWithAnchor", "rocket2", "gas_tank", "spring",
                  "air_horn", "radio", "newspapaer", "satellite"):
        yield ASSETS / "Models" / (model + ".glb")
    for path in ("DELETE_LATER/em1.gltf", "DELETE_LATER/em1.bin", "DELETE_LATER/Portal_Companion_Cube.png",
                 "Splash/Splash.png", "Skybox/StandardCubeMap.png", "icons/ICON.png", "icons/UFO.png",
                 "Fonts/BRADHITC.TTF", "Fonts/Dengb.ttf", "Fonts/simhei.ttf", "Textures/fire/F2.PNG"):
        yield ASSETS / path
    for pattern in ("Sounds/**/*.mp3", "Textures/*.png", "Textures/Setting/*.png", "Textures/Win/*.png"):
        for path in ASSETS.glob(pattern):
            if path.name not in {"CameraIcon.png", "Folder.png"}:
                yield path
    yield ASSETS / "ui/BicycleSim_DarkTheme.ui.theme.json"
    for screen in ("AbilityUnlock", "GameOver", "HUD", "MainMenu", "PauseMenu", "RespawnPrompt",
                   "Settings", "UFONews", "Win"):
        yield ASSETS / "ui" / (screen + ".ui.json")
    # Avoid stale binaries for deleted shaders in an incremental build.
    for shader in (ASSETS / "Shaders").iterdir():
        if shader.suffix in {".vert", ".frag", ".comp", ".geom"}:
            yield shader.parent / "spirv" / (shader.name + ".spv")


def stage_screen(source, target):
    # Some older clips still reference deleted widgets. Keep clip timing and
    # every live track, leaving the editable UI documents untouched.
    def element_ids(element):
        yield element["id"]
        for child in element.get("children", []):
            yield from element_ids(child)

    screen = json.loads(source.read_text(encoding="utf-8-sig"))
    ids = set(element_ids(screen["rootElement"]))
    for clip in screen.get("animations", []):
        clip["tracks"] = [t for t in clip["tracks"] if t["targetElementId"] in ids]
        clip["trackCount"] = len(clip["tracks"])
    target.write_text(json.dumps(screen, ensure_ascii=False, indent=2), encoding="utf-8")


def stage(destination):
    destination.mkdir(parents=True)
    for source in [PLAYER, ROOT / "gamecontrollerdb.txt", *resources()]:
        with source.open("rb") as stream:
            prefix = stream.read(64)
        if not prefix or prefix.startswith(b"version https://git-lfs.github.com/spec/"):
            raise ValueError(f"Missing content in {source}")
        target = destination / (source.relative_to(ROOT) if source != PLAYER else source.name)
        target.parent.mkdir(parents=True, exist_ok=True)
        if source.name.endswith(".ui.json"):
            stage_screen(source, target)
        else:
            shutil.copyfile(source, target)

    # Keep the author's inspection camera intact in the original snapshot.
    scene = json.loads((ROOT / "Projects/Bikers/Scenes/Main.snapshot.json").read_text(encoding="utf-8-sig"))
    camera, = [entity["Camera"] for entity in scene["Entities"] if entity["Name"] == "::PlayerCamera"]
    camera.update(Mode="Follow", Yaw=math.pi, Pitch=math.radians(15))
    snapshot = destination / "Assets/Scenes/Main.snapshot.json"
    snapshot.parent.mkdir(parents=True, exist_ok=True)
    snapshot.write_text(json.dumps(scene, ensure_ascii=False, indent=2), encoding="utf-8")
    (destination / "README.txt").write_text(
        "Rafael's Bikers  |  关卡 1\n\n"
        "请先完整解压，然后双击 BikersDemo.exe。移动游戏时请保留整个目录。\n"
        "需要 64 位 Windows 和支持 Vulkan 1.4 的显卡及驱动。\n\n"
        "点击 Start Game 开始骑行。交替点击鼠标左右键踩踏，A / D 转向，S 刹车或倒车。\n"
        "按 Esc 暂停或返回，摔车后按住 R 重生。\n"
        "找到弹簧后用空格跳跃，找到喇叭后按 F 鸣笛。\n"
        "找到收音机并听完开场广播后，按 N 切歌，M 静音。\n"
        "按 C 放置信标，高速时长按 R 打开传送门，按 Q 关闭。\n", encoding="utf-8-sig")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--skip-build", action="store_true", help="Use the existing player build.")
    parser.add_argument("--destination", type=Path, default=ROOT / "Bin/Packages/BikersDemo")
    args = parser.parse_args()
    destination = args.destination.resolve()
    archive = destination.with_name(destination.name + ".zip")
    if destination.exists() or archive.exists():
        parser.error("Choose an unused --destination. Existing builds are never overwritten.")
    if not args.skip_build:
        build()
    stage(destination)
    with zipfile.ZipFile(archive, "x", zipfile.ZIP_DEFLATED, compresslevel=3) as package:
        for file in sorted(destination.rglob("*")):
            if file.is_file():
                package.write(file, file.relative_to(destination.parent))
    with zipfile.ZipFile(archive) as package:
        corrupt = package.testzip()
        if corrupt:
            raise RuntimeError(f"ZIP integrity check failed for {corrupt}")
        print(f"Verified {len(package.namelist())} files in {archive}")


if __name__ == "__main__":
    main()
