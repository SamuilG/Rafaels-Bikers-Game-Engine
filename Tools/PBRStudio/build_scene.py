"""Rebuild the Steer material studio from the exported PBRStudio.glb (Python 3)."""
import json
import math
from pathlib import Path
import shutil
import struct
import zlib

ROOT = Path(__file__).resolve().parents[2]
PACKAGE = ROOT / "Projects/PBRStudio/PBRStudio.steer"
MODEL = "Assets/Models/PBRStudio.glb"
# The generic editor viewport starts at (0, 2, 5), looking along -Z.
OFFSET = (0, -0.95, -6.0)
IDENTITY = [1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1]


def copy_runtime_files():
    # Steer initializes all seven particle textures even when simulation is off.
    files = (
        "gamecontrollerdb.txt", "Assets/Fonts/simhei.ttf",
        "Assets/icons/ICON.png", "Assets/icons/Editor/start.png",
        "Assets/icons/Editor/pause.png", "Assets/icons/Editor/stop.png",
        "Assets/Textures/Folder.png", "Assets/Textures/CameraIcon.png",
        "Assets/Textures/MainMenu_Bg.png", "Assets/Textures/fire.png",
        "Assets/Textures/aa.png", "Assets/Textures/fire5.png",
        "Assets/Textures/ww.png", "Assets/Textures/particleIcon.png",
        "Assets/Textures/fire/F2.PNG",
    )
    for name in files:
        target = PACKAGE / name.replace("Assets/icons/", "Assets/Icons/")
        target.parent.mkdir(parents=True, exist_ok=True)
        if not target.exists():
            shutil.copyfile(ROOT / name, target)


def unit(v):
    length = math.sqrt(sum(x*x for x in v))
    return tuple(x / length for x in v)


def softbox(direction, width, height, angle, tint):
    """Project the softbox plane on unit rays. Width and height are half extents."""
    x, y, z = normal = unit(direction)
    a, _, c = unit((z, 0, -x))
    right, up = (a, 0, c), (y*c, z*a-x*c, -y*a)
    cs, sn = math.cos(angle), math.sin(angle)
    u = tuple((cs*r + sn*t) / width for r, t in zip(right, up))
    v = tuple((cs*t - sn*r) / height for r, t in zip(right, up))
    return normal, u, v, tint


def studio_map(size=256):
    """Generate a seamless sRGB cross using Steer's ibl_bake.frag face convention."""
    cards = [
        softbox((-1, 1.1, .82), .76, .32, -.12, (1, .93, .85)),
        softbox((1, .26, -.18), .14, .96, .02, (.58, .78, 1)),
        softbox((-.86, .08, -1), .16, .99, 0, (.95, .67, .41)),
        softbox((.18, .82, -1), 1.4, .22, 0, (.60, .72, .93)),
        softbox((.36, -.52, .85), .61, .045, .10, (.22, .21, .19)),
    ]

    def srgb(x):
        return round(255 * min(1, 1.055 * x ** (1 / 2.4) - .055))

    def color(x, y, z):
        upper = max(0, y) ** 1.75
        floor = max(0, -y) ** .62
        r = .011 + .088 * upper + .036 * floor
        g = .013 + .103 * upper + .041 * floor
        b = .018 + .135 * upper + .052 * floor
        for n, u, v, tint in cards:
            depth = x*n[0] + y*n[1] + z*n[2]
            if depth <= 0:
                continue
            s = abs(x*u[0] + y*u[1] + z*u[2]) / depth
            t = abs(x*v[0] + y*v[1] + z*v[2]) / depth
            weight = min(1, max(0, (1.055 - max(s, t)) / .14))
            weight *= weight * (3 - 2*weight) * (1 - .15*t)
            r += tint[0] * weight
            g += tint[1] * weight
            b += tint[2] * weight
        return bytes((srgb(r), srgb(g), srgb(b)))

    stride = 4*size*3 + 1  # PNG filter 0
    rows = bytearray(stride*size*3)
    for face, (col, row) in enumerate(((2, 1), (0, 1), (1, 0), (1, 2), (1, 1), (3, 1))):
        for j in range(size):
            p = (row*size + j) * stride + 1 + col*size*3
            y = (2*j + 1) / size - 1
            for i in range(size):
                x = (2*i + 1) / size - 1
                ray = ((1, -y, -x), (-1, -y, x), (x, 1, y),
                       (x, -1, -y), (x, -y, 1), (-x, -y, -1))[face]
                rows[p:p+3] = color(*unit(ray))
                p += 3

    def chunk(kind, data):
        return struct.pack(">I", len(data)) + kind + data + struct.pack(">I", zlib.crc32(kind + data))

    image = PACKAGE / "Assets/Skybox/StandardCubeMap.png"
    image.parent.mkdir(parents=True, exist_ok=True)
    header = struct.pack(">IIBBBBB", 4*size, 3*size, 8, 2, 0, 0, 0)
    image.write_bytes(b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", header) +
                      chunk(b"IDAT", zlib.compress(rows, 9)) + chunk(b"IEND", b""))


def node_matrix(node):
    if "matrix" in node:
        return node["matrix"]
    x, y, z, w = node.get("rotation", [0, 0, 0, 1])
    scale = node.get("scale", [1, 1, 1])
    m = [1-2*(y*y+z*z), 2*(x*y+z*w), 2*(x*z-y*w), 0,
         2*(x*y-z*w), 1-2*(x*x+z*z), 2*(y*z+x*w), 0,
         2*(x*z+y*w), 2*(y*z-x*w), 1-2*(x*x+y*y), 0]
    return [v*scale[i//4] for i, v in enumerate(m)] + node.get("translation", [0, 0, 0]) + [1]


def model_parts():
    # SceneDocument binds parts in depth-first node/primitive order.
    with (PACKAGE / MODEL).open("rb") as source:
        tag, version, _, length, kind = struct.unpack("<4sIII4s", source.read(20))
        if (tag, version, kind) != (b"glTF", 2, b"JSON"):
            raise ValueError("Expected a GLB 2.0 export")
        gltf = json.loads(source.read(length))

    def visit(index, parent):
        node = gltf["nodes"][index]
        local = node_matrix(node)
        world = [sum(parent[4*k+r]*local[4*c+k] for k in range(4)) for c in range(4) for r in range(4)]
        if "mesh" in node:
            name = node["name"]
            for i, primitive in enumerate(gltf["meshes"][node["mesh"]]["primitives"]):
                if primitive.get("mode", 4) != 4:
                    raise ValueError(f"Expected triangles in {name}")
                yield name if not i else f"{name} {i+1}", world
        for child in node.get("children", []):
            yield from visit(child, world)

    for index in gltf["scenes"][gltf.get("scene", 0)]["nodes"]:
        yield from visit(index, IDENTITY)


def entity(key, name, transform=IDENTITY, parent=None, **components):
    return dict(id=key, name=name, parent=parent, transform=transform, layer=0,
                status=dict(visible=True, physics=False), **components)


def camera():
    pitch = math.radians(8.5)
    distance = 38
    s, c = math.sin(pitch), math.cos(pitch)
    transform = [1, 0, 0, 0, 0, c, -s, 0, 0, s, c, 0,
                 0, 3.06 + OFFSET[1] + distance*s, OFFSET[2] + distance*c, 1]
    settings = dict(Mode="Free", AutomaticFov=False, Fov=13.85, NearPlane=.1, FarPlane=180,
                    MoveSpeed=3.0, OcclusionFadeEnabled=False)
    return entity("camera", "PlayerCamera", transform,
                  camera=dict(settings=settings, freeTransform=transform))


def light(key, name, source, color, intensity, specular, primary=False):
    # World-space incoming rays point from the softbox toward the stage.
    props = dict(type=0, color=color, intensity=intensity, specularMultiplier=specular,
                 direction=unit([-x for x in source]), range=0, innerCutOff=12.5,
                 outerCutOff=17.5, castsShadows=primary, primaryDirectional=primary)
    if primary:
        props["shadow"] = dict(firstSplit=15, secondSplit=46, distance=70,
                               filterRadius=3.0, strength=.90, casterPadding=18, depthPadding=15)
    return entity(key, name, parent="lights", light=props)


def scene(parts):
    offset = IDENTITY[:12] + list(OFFSET) + [1]
    items = [
        camera(),
        entity("lights", "Studio lighting"),
        light("key", "Key - soft white", (-.72, 1, .83), (1, .91, .82), 2.3, .32, True),
        light("fill", "Fill - cool", (1, .30, .35), (.63, .81, 1), .76, .12),
        light("rim", "Rim - overhead", (.23, .60, -1), (.75, .86, 1), 2.45, .19),
        entity("balls", "Materials", offset),
        entity("stands", "Pedestals", offset),
        entity("stage", "Stage", offset),
    ]
    for part, (name, transform) in enumerate(parts):
        group = "balls" if name.startswith("Ball ") else "stands" if name.startswith("Stand") else "stage"
        items.append(entity(f"part-{part}", name, transform, group, model=dict(instance="studio", part=part)))
    if len({(item["parent"], item["name"]) for item in items}) != len(items):
        raise ValueError("Duplicate GLB node names in the same group")
    if sum(item["parent"] == "balls" for item in items) != 15:
        raise ValueError("Expected 15 material samples")
    settings = dict(
        path=1, msaaSamples=1, taaEnabled=True, taaHistoryWeight=.80, superResolution=0,
        iblEnabled=True, environment=dict(intensity=1.2, diffuseIntensity=.85, specularIntensity=2.2),
        toneMapping=dict(acesEnabled=True), bloomExposure=1, bloomEnabled=True, bloomStrength=.055,
        bloom=dict(threshold=1.2, softKnee=.4, spread=.6, clamp=4),
        shadowMapResolution=2048, ssaoEnabled=True, ambientOcclusionMode=0,
        ssaoHalfResolution=False, ssaoPower=3, ssaoRadius=.42, ssaoBias=.017, ssaoStrength=.82,
        ssrEnabled=False, ssgi=dict(enabled=False), volumetricLighting=dict(enabled=False),
        hlodEnabled=False, particlesEnabled=False, frustumCullingEnabled=True,
    )
    model = dict(id="studio", asset=MODEL, transform=offset, physicsType=0, mass=-1)
    return dict(schemaVersion=1, entities=items, models=[model], particles=[], renderSettings=settings)


def main():
    document = scene(model_parts())
    copy_runtime_files()
    studio_map()
    path = PACKAGE / "Scenes/Main.scene.json"
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(json.dumps(document, indent=2, ensure_ascii=False, allow_nan=False) + "\n", encoding="utf-8")
    print(f"Wrote {path} with {len(document['entities'])} entities")


if __name__ == "__main__":
    main()
