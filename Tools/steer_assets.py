"""Resolve the assets loaded by a single Steer player scene."""
import json
from pathlib import Path, PureWindowsPath
import posixpath
import re
import struct
from urllib.parse import unquote


# These are loaded during startup, even when the scene has no emitters.
# See cfg::ParticleTextures in RenderUtilities/setup.hpp.
SHARED = (
    "Splash/Splash.png", "icons/ICON.png", "Fonts/simhei.ttf", "Skybox/StandardCubeMap.png",
    "Textures/MainMenu_Bg.png", "Textures/fire.png", "Textures/aa.png", "Textures/fire5.png",
    "Textures/ww.png", "Textures/particleIcon.png", "Textures/fire/F2.PNG",
    "Textures/PortalWaveCells.png",
)

# Native gameplay assets are referenced from C++ rather than the scene document.
BIKERS_MODELS = ("character", "tbikeWithAnchor", "gas_tank", "spring", "air_horn",
                 "radio", "newspapaer", "satellite")
BIKERS_SOUNDS = (
    "BikeChain", "Button", "jump_effect", "spring", "deepBass", "respawn", "portalPlace",
    "portalPlacing1", "portalPlacing2", "equip", "AllCollectd", "breath", "radio_on",
    "buzz", "buzz1", "flip", "boardcast", "bicycle_horn", "wasted",
)
BIKERS_SCREENS = ("AbilityUnlock", "GameOver", "HUD", "MainMenu", "PauseMenu",
                  "RespawnPrompt", "Settings", "UFONews", "Win")


def _asset_key(reference):
    if not isinstance(reference, str) or not reference.startswith("Assets/"):
        raise ValueError(f"Expected an Assets/ reference, got {reference!r}")
    return reference[len("Assets/"):]


def _source(root, key):
    # Validate before opening JSON or enumerating directories. resolve() also
    # catches junctions pointing outside the mounted asset tree.
    if (not isinstance(key, str) or re.search(r'[\x00-\x1f<>:"\\|?*]', key) or
            any(not part or part.endswith((".", " ")) or PureWindowsPath(part).is_reserved()
                for part in key.split("/"))):
        raise ValueError(f"Invalid asset path: {key!r}")
    file = (root / key).resolve()
    if not file.is_relative_to(root):
        raise ValueError(f"Asset escapes {root}: {key}")
    return file


def _model_files(path, key):
    # Never read the binary payload into memory. Leeds alone is over 1.7 GB.
    with path.open("rb") as stream:
        if path.suffix.lower() == ".glb":
            header = stream.read(20)
            if len(header) != 20 or header.startswith(b"version https://git-"):
                raise ValueError(f"Missing GLB content (check Git LFS): {path}")
            magic, version, size, length, kind = struct.unpack("<4sIII4s", header)
            if (magic != b"glTF" or version != 2 or size != path.stat().st_size or
                    kind != b"JSON" or not 0 < length <= min(64 * 1024 * 1024, size - 20)):
                raise ValueError(f"Invalid GLB header: {path}")
            model = json.loads(stream.read(length))
        else:
            model = json.load(stream)
    if not isinstance(model, dict):
        raise ValueError(f"Expected a glTF JSON object: {path}")
    for group in ("buffers", "images"):
        for item in model.get(group, []):
            if not isinstance(item, dict):
                raise ValueError(f"Invalid {group} entry in {key}")
            if "uri" not in item:
                continue
            uri = item["uri"]
            if not isinstance(uri, str):
                raise ValueError(f"Invalid {group} URI in {key}")
            if uri.startswith("data:"):
                continue
            # Match VisitModelDependencies in SceneDocumentValidation.hpp.
            if not uri or len(uri) > 32768 or re.search(r"%(?![0-9a-fA-F]{2})", uri):
                raise ValueError(f"Invalid external URI in {key}: {uri!r}")
            decoded = unquote(uri, errors="strict")
            if decoded.startswith("/") or any(c in decoded for c in ("\\", ":", "\0")):
                raise ValueError(f"Expected a local relative URI in {key}: {uri!r}")
            # A model in Models/ may legitimately point to ../Textures/.
            yield posixpath.normpath(posixpath.join(posixpath.dirname(key), decoded))


def _ui_files(node):
    if isinstance(node, list):
        for child in node:
            yield from _ui_files(child)
    elif isinstance(node, dict):
        for field, value in node.items():
            if field.endswith("Path") and isinstance(value, str) and value:
                yield _asset_key(value)
            elif field == "fonts" and isinstance(value, dict):
                for font in value.values():
                    if font:
                        yield _asset_key(font)
            else:
                yield from _ui_files(value)


def collect_assets(engine_root: Path, asset_root: Path, module: str, scene_id: str,
                   scene: dict) -> dict[str, Path]:
    """Return paths relative to Assets/ mapped to their validated sources."""
    root = asset_root.resolve()
    engine_assets = (engine_root / "Assets").resolve()
    files = {}

    def add(key):
        if key in files:
            return
        file = _source(root, key)
        # Only engine defaults have fallback copies. Never substitute a
        # different project's models, gameplay scripts or authored textures.
        if key in SHARED and not file.exists():
            file = _source(engine_assets, key)
        if not file.is_file():
            raise FileNotFoundError(f"Missing runtime asset: {file}")
        files[key] = file
        try:
            if key.lower().endswith((".glb", ".gltf")):
                dependencies = _model_files(file, key)
            elif key.endswith((".ui.json", ".ui.theme.json")):
                dependencies = _ui_files(json.loads(file.read_bytes()))
            else:
                return
            for dependency in dependencies:
                add(dependency)
        except (json.JSONDecodeError, UnicodeDecodeError) as error:
            raise ValueError(f"Cannot parse runtime asset {key}: {error}") from error

    for key in SHARED:
        add(key)
    for model in scene.get("models", []):
        add(_asset_key(model["asset"]))
    for emitter in scene.get("particles", []):
        for field in ("texture", "icon"):
            if emitter.get(field):
                add(_asset_key(emitter[field]))
    environment = scene.get("renderSettings", {}).get("environment", {})
    sky = environment.get("skyboxAsset")
    if sky and not environment.get("atmosphere", {}).get("enabled", False):
        add(sky)

    if module == "bikers":
        for model in BIKERS_MODELS:
            add(f"Models/{model}.glb")
        if scene_id == "level1":
            for key in ("Models/Level.glb", "Models/rocket2.glb", "DELETE_LATER/em1.gltf",
                        "Sounds/rocket_launch.mp3"):
                add(key)
        for sound in BIKERS_SOUNDS:
            add(f"Sounds/{sound}.mp3")
        for song in _source(root, "Sounds/RadioMusic").glob("*.mp3"):
            add("Sounds/RadioMusic/" + song.name)
        for screen in BIKERS_SCREENS:
            add(f"ui/{screen}.ui.json")
        # Native HUD and pickup notifications may override UI document images.
        for image in ("UiSpeed", "controlJump", "controlHorn", "controlSound",
                      "jumpSkill", "hornSkill", "radioSkill"):
            add(f"Textures/{image}.png")
    return files
