"""Shared packaging pipeline for the editor, CLI and the Bikers shortcut."""
import argparse
import contextlib
from dataclasses import dataclass
from datetime import datetime
import hashlib
import json
import math
import os
from pathlib import Path, PureWindowsPath
import re
import shutil
import subprocess
import tempfile
import time
import uuid
import zipfile

from steer_assets import collect_assets


ROOT = Path(__file__).resolve().parents[1]
PLAYER = ROOT / "Intermediate/Player/Bin/Release-x64/SteerPlayer.exe"
JOBS = ROOT / "Intermediate/Packaging"
DEFAULT_OUTPUT = ROOT / "Bin/Packages"


def read_json(path):
    with path.open(encoding="utf-8-sig") as stream:
        return json.load(stream)


def write_json(path, data):
    path.write_text(json.dumps(data, ensure_ascii=False, indent=2, allow_nan=False) + "\n", encoding="utf-8")


def safe_name(name):
    if (not name or name != name.strip() or name.endswith(".") or
            re.search(r'[\x00-\x1f<>:"/\\|?*]', name) or PureWindowsPath(name).is_reserved()):
        raise ValueError(f"Invalid Windows file name: {name!r}")
    return name


@dataclass
class Selection:
    name: str
    module: str
    assets: Path
    entry: dict
    document: dict
    runtime_module: str = ""

    def descriptor(self):
        return {"schemaVersion": 2, "name": self.name, "contentModule": self.module,
                **({"runtimeModule": self.runtime_module} if self.runtime_module else {}),
                "assetRoot": "Assets", "startupScene": self.entry["id"], "scenes": [self.entry]}


def select_scene(project, scene_id):
    data = read_json(project)
    version = data["schemaVersion"]
    module = data["contentModule"]
    if version not in (1, 2) or module not in ("scene", "bikers"):
        raise ValueError("Unsupported project schema or content module.")
    base = project.parent
    if PureWindowsPath(data["assetRoot"]).anchor:
        raise ValueError("Use a project-relative assetRoot.")
    assets = (base / data["assetRoot"]).resolve()
    if (assets.name != "Assets" or not (assets / "Shaders").is_dir() or
            (module == "scene" and not assets.is_relative_to(base))):
        raise ValueError(f"Invalid project assetRoot: {assets}")
    if version == 1:
        entries = [{"id": data["startupScene"], "name": "Main",
                    "kind": "snapshot" if module == "bikers" else "document",
                    "path": data.get("sceneSnapshot", "Scenes/Main.snapshot.json")}]
    else:
        entries = data["scenes"]
    scene_id = scene_id or data["startupScene"]
    matches = [entry for entry in entries if entry["id"] == scene_id]
    if len(matches) != 1 or not re.fullmatch(r"[a-zA-Z0-9_-]{1,128}", scene_id):
        raise ValueError(f"Unknown or duplicate scene: {scene_id}")
    entry = matches[0]
    kind = entry.get("kind", "document")
    expected = {"level1": "snapshot", "level2": "document"}.get(scene_id) if module == "bikers" else "document"
    if not expected or kind != expected:
        raise ValueError(f"Invalid {module} scene or kind: {scene_id} ({kind})")
    source = base / entry["path"]
    scene_root = (assets.parent if module == "scene" else base) / "Scenes"
    if (PureWindowsPath(entry["path"]).anchor or source.is_symlink() or
            not source.resolve().is_relative_to(base) or
            (version == 2 and source.resolve().parent != scene_root)):
        raise ValueError(f"Invalid scene path: {source}")
    suffix = ".snapshot.json" if kind == "snapshot" else ".scene.json"
    filename = safe_name(source.name)
    if not filename.endswith(suffix) or len(filename) <= len(suffix):
        if version != 1:
            raise ValueError(f"Expected a {suffix} file: {source}")
        filename = "Main" + suffix
    # Capture a single revision before the build. Only the staged camera is changed.
    # Native levels can have no authored snapshot yet. The factory builds
    # the world in that case. Always package a usable follow camera.
    document = {} if kind == "snapshot" and not source.exists() else read_json(source)
    if kind == "snapshot":
        entities = document.setdefault("Entities", [])
        camera = next((e for e in entities if e.get("Name") == "::PlayerCamera"), None)
        if camera is None:
            camera = {"Name": "::PlayerCamera", "Position": [0, 0, 0],
                      "Rotation": [0, 0, 0], "Scale": [1, 1, 1]}
            entities.append(camera)
        camera.setdefault("Camera", {}).update(Mode="Follow", Yaw=math.pi, Pitch=math.radians(15))
    entry = {"id": scene_id, "kind": kind, "name": entry["name"], "path": "Scenes/" + filename}
    return Selection(data["name"], module, assets, entry, document, data.get("runtimeModule", ""))


class Job:
    def __init__(self, job_id, log):
        self.path = JOBS / (job_id + ".json")
        self.log = log

    def report(self, step, message, **result):
        print(message, file=self.log, flush=True)
        print(message, flush=True)
        temporary = self.path.with_suffix(".tmp")
        write_json(temporary, dict(step=step, **result))
        # Windows may briefly deny replacement while the editor polls.
        for attempt in range(6):
            try:
                temporary.replace(self.path)
                break
            except PermissionError:
                if attempt == 5:
                    raise
                time.sleep(0.025)

    def run(self, args, cwd=ROOT):
        print(subprocess.list2cmdline([str(s) for s in args]), file=self.log, flush=True)
        process = subprocess.run(args, cwd=cwd, stdout=self.log, stderr=subprocess.STDOUT)
        if process.returncode:
            raise RuntimeError(f"{Path(args[0]).name} failed (exit {process.returncode}). See the build log.")


@contextlib.contextmanager
def player_lock():
    # All jobs share the incremental compiler outputs and SPIR-V files.
    import msvcrt
    with (JOBS / "player.lock").open("a+b") as stream:
        stream.seek(0)
        try:
            msvcrt.locking(stream.fileno(), msvcrt.LK_NBLCK, 1)
        except OSError as error:
            raise RuntimeError("Another game package is building. Retry when it finishes.") from error
        yield


def build_player(job):
    vswhere = Path(os.environ["ProgramFiles(x86)"]) / "Microsoft Visual Studio/Installer/vswhere.exe"
    if not vswhere.is_file():
        raise RuntimeError("Install Visual Studio with the x64 C++ tools.")
    installations = json.loads(subprocess.check_output(
        [vswhere, "-latest", "-products", "*", "-requires", "Microsoft.VisualStudio.Component.VC.Tools.x86.x64",
         "-utf8", "-format", "json"]))
    if not installations:
        raise RuntimeError("No x64 Visual C++ build tools found.")
    install = installations[0]
    msbuild = Path(install["installationPath"]) / "MSBuild/Current/Bin/amd64/MSBuild.exe"
    major = int(install["installationVersion"].split(".")[0])
    if major < 17:
        raise RuntimeError("Visual Studio 2022 or newer is required.")
    target, solution = ("vs2026", "SteerPlayer.slnx") if major >= 18 else ("vs2022", "SteerPlayer.sln")
    job.run([ROOT / "premake5.exe", "--player", "--no-dlss", target])
    job.run([msbuild, solution, "/p:Configuration=Release", "/p:Platform=x64",
             "/m:2", "/v:minimal", "/nr:false", "/p:CL_MPCount=5"])


def runtime_assets(selection):
    assets = collect_assets(ROOT, selection.assets, selection.module, selection.entry["id"], selection.document)
    if selection.runtime_module == "badminton":
        for path in (selection.assets / "Sounds").glob("*.wav"):
            assets["Sounds/" + path.name] = path
        # A singles-only export can switch to the night court at runtime.
        hall = selection.assets / "Models/RacketHall.glb"
        if hall.is_file():
            assets["Models/RacketHall.glb"] = hall
    if selection.entry["kind"] == "document":
        # The engine also resolves an implicit skybox by scene filename.
        sky = "Skybox/" + Path(selection.entry["path"]).name.removesuffix(".scene.json") + ".png"
        if (selection.assets / sky).is_file():
            assets[sky] = selection.assets / sky
    # Use the player build's shaders, never stale project copies.
    for shader in (ROOT / "Assets/Shaders").iterdir():
        if shader.suffix in {".vert", ".frag", ".comp", ".geom"}:
            key = "Shaders/spirv/" + shader.name + ".spv"
            assets[key] = ROOT / "Assets" / key
    paths = set()
    for key, source in sorted(assets.items()):
        for part in key.split("/"):
            safe_name(part)
        if (key.casefold() in paths or
                not any(source.resolve().is_relative_to(root) for root in (selection.assets, ROOT / "Assets"))):
            raise ValueError(f"Unsafe or duplicate asset path: {key}")
        paths.add(key.casefold())
        yield key, source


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


def copy_resource(source, target):
    with source.open("rb") as stream:
        prefix = stream.read(64)
    if not prefix or prefix.startswith(b"version https://git-lfs.github.com/spec/"):
        raise ValueError(f"Empty asset or Git LFS pointer: {source}")
    target.parent.mkdir(parents=True, exist_ok=True)
    if source.name.endswith(".ui.json"):
        stage_screen(source, target)
    else:
        shutil.copyfile(source, target)


def stage(selection, folder, name):
    folder.mkdir()
    copy_resource(PLAYER, folder / (name + ".exe"))
    copy_resource(ROOT / "gamecontrollerdb.txt", folder / "gamecontrollerdb.txt")
    for key, source in runtime_assets(selection):
        copy_resource(source, folder / "Assets" / key)
    (folder / "Scenes").mkdir()
    write_json(folder / selection.entry["path"], selection.document)
    write_json(folder / "Game.json", selection.descriptor())
    info = (f"{selection.name}  |  {selection.entry['name']}\n\n"
            f"请先完整解压，然后双击 {name}.exe。移动游戏时请保留整个目录。\n"
            "需要 64 位 Windows 和支持 Vulkan 1.4 的显卡及驱动。\n")
    if selection.module == "bikers":
        info += ("\n点击 Start Game 开始骑行。交替点击鼠标左右键踩踏，A / D 转向，S 刹车或倒车。\n"
                 "按 Esc 暂停或返回，摔车后按住 R 重生。\n")
        if selection.entry["id"] == "level1":
            info += ("找到弹簧后用空格跳跃，找到喇叭后按 F 鸣笛。\n"
                     "找到收音机并听完开场广播后，按 N 切歌，M 静音。\n"
                     "按 C 放置信标，高速时长按 R 打开传送门，按 Q 关闭。\n")
    if selection.runtime_module == "badminton":
        info += ("\n单机按 F2 在羽毛球单打与第二关「拍锋」之间切换。\n"
                 "两位玩家请使用同一版本，进入同一关。按 F10 打开联机菜单，房主按 H 创建比赛。\n"
                 "另一人在菜单输入房主显示的同一局域网 IPv4 地址，按 Enter 加入。\n"
                 "使用 TCP 28770 直连，请在可信网络中游玩。跨网段需要房主端口可达。\n"
                 "比赛结束按 Enter 再来一场，按 F10 离开联机。\n"
                 "\n第一关 · 羽毛球单打\n"
                 "双方都控制近场橙色球员。房主先发球，J 发长球，K 发短球。\n"
                 "WASD 跑位，J 高远、K 吊球、L 平抽、空格扣杀，H 切换跑位辅助。\n"
                 "\n第二关 · 拍锋\n"
                 "房主为橙方，加入者为蓝方。每回合 3 分钟，五局三胜。同血量加时，先造成伤害的一方胜。\n"
                 "H 查看招式和换防示范，单机按 P 暂停，M 开关配乐，V 换肩。\n"
                 "WASD 移动。Ctrl 或 Tab 切换锁定，解锁后移动鼠标转动视角，按住 Shift 冲刺。\n"
                 "锁定后用鼠标或方向键选左、上、右，提前对准来招自动格挡。\n"
                 "左键轻击，右键重击。对准方向，在来招闪白时按右键招架。招架后接轻击反击。\n"
                 "击中后换向连击。空格加方向闪避，双键齐按横扫，Q 推拍破防，E 取消重击、推击或扣杀。\n"
                 "中键或 G 抓防，再加方向按同键抛掷。被抓时立刻按同键拆解。\n"
                 "命中得一格，招架得两格。满三格按 X 扣杀，普通格挡无效。可招架或闪避。\n"
                 "手柄用左摇杆移动，右摇杆换防，RB 轻击，RT 重击或招架，十字键上查看全部招式。\n")
    (folder / "README.txt").write_text(info, encoding="utf-8-sig")


def write_manifest(folder, selection, name):
    files = []
    for path in sorted(folder.rglob("*")):
        if path.is_file():
            digest = hashlib.sha256()
            with path.open("rb") as stream:
                for chunk in iter(lambda: stream.read(1024 * 1024), b""):
                    digest.update(chunk)
            files.append({"path": path.relative_to(folder).as_posix(), "size": path.stat().st_size,
                          "sha256": digest.hexdigest()})
    write_json(folder / "Manifest.json", {"format": 1, "target": "Windows-x64-Release",
               "project": selection.name, "scene": selection.entry["id"], "executable": name + ".exe",
               "created": datetime.now().astimezone().isoformat(timespec="seconds"), "files": files})


def archive_package(folder, archive):
    with zipfile.ZipFile(archive, "x", zipfile.ZIP_DEFLATED, compresslevel=3) as package:
        for file in sorted(folder.rglob("*")):
            if file.is_file():
                package.write(file, file.relative_to(folder.parent))
    with zipfile.ZipFile(archive) as package:
        corrupt = package.testzip()
        if corrupt:
            raise RuntimeError(f"ZIP integrity check failed for {corrupt}")


def package(args, job):
    job.report(1, "Reading project and scene")
    project = args.project.resolve(strict=True)
    selection = select_scene(project, args.scene)
    name = safe_name(args.name if args.name is not None else project.stem)
    if name.lower().endswith(".exe"):
        name = safe_name(name[:-4])
    if args.skip_build and not PLAYER.is_file():
        raise FileNotFoundError("No compiled player is available. Run a full package build first.")
    if args.destination:
        destination = args.destination.resolve()
        safe_name(destination.name)
        parent = destination.parent
        release = parent
    else:
        parent = args.output_dir.resolve()
        build_id = datetime.now().strftime("%Y%m%d-%H%M%S-%f")
        release = parent / f"{name}-{selection.entry['id']}-Win64-{build_id}"
        destination = release / name
    archive = destination.with_name(destination.name + ".zip")
    if destination.exists() or archive.exists():
        raise FileExistsError(f"Use a new output location. Existing release: {destination}")
    if any(parent.is_relative_to(base) for base in
           (selection.assets, ROOT / "Assets", selection.assets.parent / "Scenes", project.parent / "Scenes")):
        raise ValueError("Choose an output folder outside Assets and Scenes.")
    parent.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(dir=parent, prefix=".steer-") as temp:
        folder = Path(temp) / destination.name
        with player_lock():
            job.report(2, "Reusing existing player" if args.skip_build else "Building Windows x64 Release player")
            if not args.skip_build:
                build_player(job)
            job.report(3, "Staging game assets")
            stage(selection, folder, name)
        job.report(4, "Validating staged game")
        job.run([folder / (name + ".exe"), "--validate"], cwd=folder)
        write_manifest(folder, selection, name)
        if not args.no_zip:
            job.report(5, "Creating and verifying ZIP")
            archive_package(folder, Path(temp) / archive.name)
        if args.destination:
            # Legacy exact destinations have two sibling paths. Roll back the
            # first rename if publishing the second path fails.
            folder.rename(destination)
            try:
                if not args.no_zip:
                    (Path(temp) / archive.name).rename(archive)
            except OSError:
                destination.rename(folder)
                raise
        else:
            Path(temp).rename(release)
    executable = destination / (name + ".exe")
    job.report(6, f"Game: {executable}", output=str(release), exe=str(executable),
               archive="" if args.no_zip else str(archive))
    if not args.no_zip:
        print(f"ZIP: {archive}")


def main(bikers=False):
    parser = argparse.ArgumentParser(description="Build and verify a standalone Windows x64 game.")
    if bikers:
        parser.set_defaults(project=ROOT / "Projects/Bikers/Bikers.steerproj", scene="level1", name="BikersDemo")
        parser.add_argument("--destination", type=Path, default=DEFAULT_OUTPUT / "BikersDemo")
    else:
        parser.add_argument("--project", type=Path, required=True, help="Saved .steerproj file")
        parser.add_argument("--scene", help="Scene ID, defaults to the project's startup scene")
        parser.add_argument("--name", help="Executable and package name, without .exe")
        parser.add_argument("--output-dir", type=Path, default=DEFAULT_OUTPUT, help="Parent of versioned releases")
        parser.set_defaults(destination=None)
    parser.add_argument("--skip-build", action="store_true", help="Reuse an existing Release player and shaders")
    parser.add_argument("--no-zip", action="store_true", help="Publish a runnable directory only")
    parser.add_argument("--job", default=uuid.uuid4().hex, help=argparse.SUPPRESS)
    args = parser.parse_args()
    if not re.fullmatch(r"[a-f0-9-]{8,64}", args.job):
        parser.error("Invalid packaging job ID")
    JOBS.mkdir(parents=True, exist_ok=True)
    with (JOBS / (args.job + ".log")).open("x", encoding="utf-8") as log:
        job = Job(args.job, log)
        print(f"Log: {log.name}", flush=True)
        try:
            package(args, job)
        except Exception as error:
            job.report(-1, f"Packaging failed: {error}", error=str(error))
            return 1
    return 0
