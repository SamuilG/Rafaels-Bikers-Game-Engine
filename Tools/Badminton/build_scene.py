"""Build the Steer practice scene from the five placed models. Each player holds a racket."""
import json
from math import cos, exp, radians, sin
from pathlib import Path
import shutil
import struct
import sys
import zlib

ROOT = Path(__file__).resolve().parents[2]
PACKAGE = ROOT / "Projects/Badminton/Badminton.steer"
sys.path.insert(0, str(ROOT / "Tools"))
from PBRStudio.build_scene import IDENTITY, entity, light, node_matrix, unit
from steer_assets import SHARED, collect_assets


def copy_runtime_files():
    # Steer preloads its particle atlases even for a scene without emitters.
    for key in (*SHARED, "icons/Editor/start.png", "icons/Editor/stop.png",
                "icons/Editor/pause.png", "Textures/CameraIcon.png", "Textures/Folder.png"):
        if key.startswith("Skybox/"):
            continue
        target = PACKAGE / "Assets" / key.replace("icons/", "Icons/")
        target.parent.mkdir(parents=True, exist_ok=True)
        if not target.exists():
            shutil.copyfile(ROOT / "Assets" / key, target)
    if not (PACKAGE / "gamecontrollerdb.txt").exists():
        shutil.copyfile(ROOT / "gamecontrollerdb.txt", PACKAGE / "gamecontrollerdb.txt")


def studio_environment(n=192):
    """An empty blue-black backdrop with two ceiling strips for specular IBL."""
    stride = 1 + 12*n
    rows = bytearray(3*n*stride)
    for face, (col, row) in enumerate(((2, 1), (0, 1), (1, 0), (1, 2), (1, 1), (3, 1))):
        for j in range(n):
            offset = stride*(row*n+j) + 1 + col*n*3
            t = (2*j+1)/n-1
            for i in range(n):
                s = (2*i+1)/n-1
                x, y, z = unit(((1,-t,-s), (-1,-t,s), (s,1,t),
                                (s,-1,-t), (s,-t,1), (-s,-t,-1))[face])
                shade = 1 + .65*max(0, -y) + 2.6*max(0, y)**3
                strip = 0
                if y > .5:
                    strip = exp(-((abs(x/y)-.56)/.14)**4 - (z/y/.80)**8)
                rgb = [min(255, round(v*shade + strip*183)) for v in (17, 24, 34)]
                rows[offset:offset+3] = bytes(rgb)
                offset += 3

    def chunk(name, data):
        return struct.pack(">I", len(data)) + name + data + struct.pack(">I", zlib.crc32(name+data))

    path = PACKAGE / "Assets/Skybox/StandardCubeMap.png"
    path.parent.mkdir(parents=True, exist_ok=True)
    header = struct.pack(">IIBBBBB", 4*n, 3*n, 8, 2, 0, 0, 0)
    path.write_bytes(b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", header) +
                     chunk(b"IDAT", zlib.compress(rows, 9)) + chunk(b"IEND", b""))


def pose(x, y, z, yaw=0, pitch=0):
    """Column-major, right-handed Y-up. Rotate about X first, then Y."""
    h, p = radians(yaw), radians(pitch)
    return [cos(h), 0, -sin(h), 0, sin(h)*sin(p), cos(p), cos(h)*sin(p), 0,
            sin(h)*cos(p), -sin(p), cos(h)*cos(p), 0, x, y, z, 1]


def camera():
    # Angle across the net so neither player is hidden behind a post.
    mat = pose(.30, -.24, .60, 55, -39)
    for i in range(3):
        mat[12+i] += 20*mat[8+i]
    settings = dict(Mode="Free", AutomaticFov=False, Fov=32.5, NearPlane=.025, FarPlane=90,
                    MoveSpeed=3, OcclusionFadeEnabled=False)
    return entity("camera", "PlayerCamera", mat, camera=dict(settings=settings, freeTransform=mat))


def parts(gltf):
    """Match processNode in engine_model.cpp, including every material primitive."""
    def visit(index, parent):
        node = gltf["nodes"][index]
        local = node_matrix(node)
        world = [sum(parent[4*k+r]*local[4*c+k] for k in range(4)) for c in range(4) for r in range(4)]
        if "mesh" in node:
            mesh = gltf["meshes"][node["mesh"]]
            name = node.get("name", mesh.get("name", f"Mesh {index}"))
            for primitive in mesh["primitives"]:
                if primitive.get("mode", 4) != 4 or "indices" not in primitive:
                    raise ValueError(f"Expected indexed triangles in {name}")
                title = name
                if len(mesh["primitives"]) > 1:
                    material = gltf["materials"][primitive["material"]]
                    title += " | " + material.get("name", str(primitive["material"]))
                # The skin palette includes the node transform.
                yield title, IDENTITY if "skin" in node else world
        for child in node.get("children", []):
            yield from visit(child, world)

    for root in gltf["scenes"][gltf.get("scene", 0)]["nodes"]:
        yield from visit(root, IDENTITY)


def animator(gltf):
    clips = gltf["animations"]
    # Nine clips layer a direction onto movement or weight transfer.
    # They are driven directly by the game, outside the Swing preview graph.
    states = [dict(name=a["name"], animIndex=i, looping=a["name"] != "SwitchStance", blendParameter="", blendTree=[])
              for i, a in enumerate(clips) if not a["name"].startswith(("MoveLow", "MoveHigh"))
              and a["name"] not in ("SwitchUp", "SwitchLeft", "SwitchRight")]
    names = [s["name"] for s in states]
    # Swing selects the nearest preview state. Greater = 5, LessEqual = 1.
    # Clip order is stable, so the original three preview values still work.
    ranges = {name: ([(5, i-.5)] if i else []) + ([(1, i+.5)] if i+1 < len(names) else [])
              for i, name in enumerate(names)}
    transitions = [{"from": source, "to": target,
                    "fadeSeconds": .21 if target.startswith("Guard") else .10 if target in ("Ready","Forehand") else .06,
                    "conditions": [dict(parameter="Swing", comparison=op, value=value)
                                   for op, value in ranges[target]]}
                   for source in names for target in names if source != target]
    events = [dict(animIndex=i, time=clip["extras"]["RacketContact"], name="RacketContact")
              for i, clip in enumerate(clips) if "RacketContact" in clip.get("extras", {})]
    return dict(animIndex=names.index("Ready"), playing=True, looping=True, speed=1, rootMotionNode=-1,
                currentState="Ready", parameters=dict(Swing=0), states=states, transitions=transitions,
                events=events, chains=[], constraints=[])


def scene():
    key = light("key", "Overhead key", (-.63, 1, .38), (1, .955, .90), 1.46, .58, True)
    key["light"]["shadow"].update(firstSplit=8, secondSplit=24, distance=42, filterRadius=3.25, strength=1.)
    items = [
        camera(), entity("lights", "Court lighting"), key,
        light("fill", "Cool fill", (1, .5, .2), (.68, .80, 1), .43, .31),
        light("rim", "Back light", (-.46, .74, -1), (.77, .89, 1), .63, .66),
    ]
    # Overlapping pools from the ceiling lift the playing surface above
    # the blue apron and give the pebbled floor broad moving highlights.
    for label, z in (("Near", 3.48), ("Far", -3.48)):
        lamp = light("top-"+label, label+" overhead", (0, 1, 0), (.96,.985,1), 5.5, .80)
        lamp["transform"] = pose(0, 6.2, z)
        lamp["light"].update(type=2, range=19, innerCutOff=10, outerCutOff=44)
        items.append(lamp)
    models = []
    for model_id, name, placement in (
        ("Court", "Court", IDENTITY), ("Net", "Net", IDENTITY),
        ("Player_A", "Player A | Ember", pose(-.82, 0, 3.05, -13)),
        ("Player_B", "Player B | Cobalt", pose(.66, 0, -3.48, 167)),
        ("Shuttle", "Shuttle", pose(.15, 2.22, .45, -8.5, -67.5)),
    ):
        asset = f"Assets/Models/{model_id}.glb"
        with (PACKAGE / asset).open("rb") as source:
            tag, version, _, length, kind = struct.unpack("<4sIII4s", source.read(20))
            if (tag, version, kind) != (b"glTF", 2, b"JSON"):
                raise ValueError(f"Expected GLB 2.0 in {asset}")
            gltf = json.loads(source.read(length))
        model = dict(id=model_id, asset=asset, transform=placement, physicsType=0, mass=-1)
        if model_id.startswith("Player_"):
            model["animator"] = animator(gltf)
        models.append(model)
        items.append(entity(model_id, name, placement))
        for part, (label, transform) in enumerate(parts(gltf)):
            items.append(entity(f"{model_id}-{part}", label, transform, model_id,
                                model=dict(instance=model_id, part=part)))
    if len({(e["parent"], e["name"]) for e in items}) != len(items):
        raise ValueError("Duplicate sibling name")
    settings = dict(
        path=0, msaaSamples=4, taaEnabled=True, taaHistoryWeight=.76, superResolution=0,
        iblEnabled=True, environment=dict(intensity=1.1, diffuseIntensity=.92, specularIntensity=1.85,
                                         sun=dict(diskEnabled=False, lensFlareEnabled=False)),
        toneMapping=dict(acesEnabled=True), bloomExposure=.92, bloomEnabled=True, bloomStrength=.045,
        bloom=dict(threshold=1.15, softKnee=.38, spread=.55, clamp=4),
        shadowMapResolution=4096, ssaoEnabled=True, ambientOcclusionMode=0,
        ssaoHalfResolution=False, ssaoPower=3, ssaoRadius=.30, ssaoBias=.012, ssaoStrength=.82,
        ssrEnabled=False, ssgi=dict(enabled=False), volumetricLighting=dict(enabled=False),
        clusterLodEnabled=False, hlodEnabled=False, particlesEnabled=False, frustumCullingEnabled=True,
    )
    return dict(schemaVersion=1, entities=items, models=models, particles=[], renderSettings=settings)


def racket_level(document):
    """Keep the floor, players and their animation graphs. Add removable stands."""
    from copy import deepcopy
    from arena import Arena
    level = deepcopy(document)
    transforms = {"Net": pose(0, -25, 0), "Shuttle": pose(0, -25, 0),
                  "Player_A": pose(0, 0, 1.66), "Player_B": pose(0, 0, -1.66, 180)}
    for entry in level["entities"] + level["models"]:
        if entry["id"] in transforms:
            entry["transform"] = transforms[entry["id"]]
    asset = "Assets/Models/RacketHall.glb"
    hall = Arena().build().write(PACKAGE / asset)
    level["models"].append(dict(id="RacketHall", asset=asset, transform=IDENTITY, physicsType=0, mass=-1))
    level["entities"].append(entity("RacketHall", "Racket hall", IDENTITY))
    for i, (name, transform) in enumerate(parts(hall)):
        level["entities"].append(entity(f"RacketHall-{i}", name, transform, "RacketHall",
                                        model=dict(instance="RacketHall", part=i)))
    return level


if __name__ == "__main__":
    path = PACKAGE / "Scenes/Main.scene.json"
    clash = path.with_name("RacketClash.scene.json")
    if "--animations-only" in sys.argv:
        # Preserve camera, transforms and editor settings in a saved workspace.
        document = json.loads(path.read_text(encoding="utf-8"))
        graphs = {m["id"]: m["animator"] for m in scene()["models"] if "animator" in m}
        for model in document["models"]:
            if model["id"] in graphs:
                model.setdefault("animator", {}).update(graphs[model["id"]])
    elif "--level2-only" in sys.argv:
        document = json.loads(path.read_text(encoding="utf-8"))
    else:
        document = scene()
        copy_runtime_files()
        studio_environment()
        collect_assets(ROOT, PACKAGE / "Assets", "scene", "main", document)
    path.parent.mkdir(parents=True, exist_ok=True)
    if "--animations-only" in sys.argv and clash.is_file():
        second = json.loads(clash.read_text(encoding="utf-8"))
        for model in second["models"]:
            if model["id"] in graphs:
                model.setdefault("animator", {}).update(graphs[model["id"]])
    else:
        second = racket_level(document)
    for dest, data in ((path, document), (clash, second)):
        if dest == path and "--level2-only" in sys.argv:
            continue
        dest.write_text(json.dumps(data, indent=2, ensure_ascii=False, allow_nan=False) + "\n", encoding="utf-8")
        print(f"Wrote {dest} with {len(data['entities'])} entities")
