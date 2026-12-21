"""Build the two uncompressed, metre-scale GLBs with plain Python 3.

The grip and cork centres are the respective local origins. Both the racket
shaft and the feather skirt extend along +Y. Design dimensions below are mm.
"""
import json
from math import cos, pi, sin, sqrt, tau
from pathlib import Path
import struct


OUT = Path(__file__).resolve().parents[2] / "Projects/Badminton/Badminton.steer/Assets/Models"

# sRGB, roughness, metallic
materials = {
    "Carbon": ("#182232", .27, .36),
    "Flame": ("#ff4a1d", .25, .21),
    "Porcelain": ("#f8faf6", .26, .09),
    "Overgrip": ("#343d50", .69, .0),
    "String": ("#fdf6d6", .52, .0),
    "Leather": ("#fcf4e6", .55, .0),
    "Vanes": ("#f8fbff", .63, .0),
    "Quills": ("#e7dfce", .44, .0),
}


def sub(a, b):
    return tuple(x - y for x, y in zip(a, b))


def cross(a, b):
    return (a[1]*b[2] - a[2]*b[1], a[2]*b[0] - a[0]*b[2], a[0]*b[1] - a[1]*b[0])


def unit(v):
    length = sqrt(sum(x*x for x in v))
    return tuple(x / length for x in v)


def angles(n):
    return (tau * j / n for j in range(n))


class Mesh:
    """Sweep rings, smoothing through changes in paint but not between parts."""

    def __init__(self):
        self.parts = {}

    def sweep(self, rings, paint, closed=False, open_strip=False):
        n = len(rings[0])
        if closed:
            rings.append(rings[0])
        faces, normals = [], {}
        for i, (row, nxt) in enumerate(zip(rings, rings[1:])):
            name = paint if isinstance(paint, str) else paint[i]
            for j in range(n - int(open_strip)):
                k = (j + 1) % n
                a, b, c, d = row[j], nxt[j], nxt[k], row[k]
                for points in ((a, b, c), (a, c, d)):
                    if len(set(points)) < 3:  # cap fan
                        continue
                    x, y, z = points
                    normal = unit(cross(sub(y, x), sub(z, x)))
                    for p in points:
                        total = normals.setdefault(p, [0., 0., 0.])
                        for axis in range(3):
                            total[axis] += normal[axis]
                    faces.append((name, points))
        indices = {}
        for name, points in faces:
            pos, norm, tris = self.parts.setdefault(name, ([], [], []))
            for p in points:
                if (name, p) not in indices:
                    indices[name, p] = len(pos)
                    pos.append(tuple(v / 1000 for v in p))
                    norm.append(unit(normals[p]))
                tris.append(indices[name, p])

    def turn(self, name, profile, n=24):
        self.sweep([[(r*cos(a), h, r*sin(a)) for a in angles(n)] for h, r in profile], name)

    def tube(self, name, start, end, r0, r1, n=6):
        axis = unit(sub(end, start))
        u = unit(cross(axis, (0, 0, 1)))
        v = cross(u, axis)
        rings = [[tuple(p[i] + r*(cos(a)*u[i] + sin(a)*v[i]) for i in range(3))
                  for a in angles(n)] for p, r in ((start, r0), (end, r1))]
        self.sweep(rings, name)


def head(t):
    # A slightly broader crown, with flatter shoulders than an ellipse.
    c = cos(t)
    return 100*sin(t)*(1 + .115*c + .17*c*c), 462 + 128*c


def racket():
    mesh = Mesh()
    # Flared butt cap, synthetic grip with a continuous raised overlap.
    mesh.turn("Carbon", [(-80, 0), (-80, 13), (-79.6, 14), (-78, 15),
                         (-74, 15), (-69, 13.1), (-65, 12.7), (94, 12.7)])
    mesh.turn("Flame", [(-77, 15), (-76.8, 15.15), (-74.4, 15.15), (-74, 15)])
    wraps = []
    for i in range(13):
        for dh, r in [(0, 12.8), (.7, 13.05), (9.65, 13.36), (10.7, 13.4)]:
            wraps.append([(r*cos(a), -70 + 11.8*(i + a/tau) + dh, r*sin(a)) for a in angles(16)])
    # Close each turn against the corresponding section of the next turn.
    for i in range(len(wraps)):
        wraps[i].append(wraps[i+4][0] if i+4 < len(wraps) else
                        (wraps[i][0][0], wraps[i][0][1] + 11.8, 0.))
    # The helix is an open strip, not an axisymmetric surface.
    mesh.sweep(wraps, "Overgrip", open_strip=True)
    mesh.turn("Carbon", [(82, 12), (83, 13.65), (95, 13.65), (97, 13),
                         (99, 11), (116, 6), (119, 5.2), (122, 4), (122, 3.2)])
    mesh.turn("Flame", [(89, 13.7), (94, 13.7)])
    mesh.turn("Porcelain", [(86, 13.7), (87, 13.7)])

    # Conical shaft and reinforced T-joint.
    shaft = [(117, 3.55), (142, 3.55), (145, 3.55), (149, 3.55),
             (150, 3.55), (245, 3.38), (276, 3.35), (279, 3.35), (284, 3.35),
             (308, 3.4), (312, 3.6), (316, 3.8), (325, 4.65), (332, 6.0)]
    mesh.turn(["Carbon", "Flame", "Carbon", "Porcelain", "Carbon", "Porcelain",
               "Carbon", "Flame", "Carbon", "Flame", "Carbon", "Carbon", "Carbon"],
              shaft, 16)

    # Paint runs around the rim. Smooth normals continue across each colour break.
    rings, colors = [], []
    for i, a in enumerate(angles(144)):
        x, y = head(a)
        dx, dy = sub(head(a + .001), head(a - .001))
        nx, ny = unit((-dy, dx))
        r = 4.7 + max(0, -cos(a))**12 * 1.1
        rings.append([(x + r*nx*cos(b), y + r*ny*cos(b), -5.7*sin(b)) for b in angles(10)])
        k = min(i, 143-i)
        colors.append("Flame" if k < 12 or 40 <= k < 50 or 62 <= k < 65 else
                      "Porcelain" if k in (13, 37, 38, 51, 60) else "Carbon")
    mesh.sweep(rings, colors, closed=True)

    # Clip the 22 mains and 23 crosses to the same hoop, allowing room for
    # grommets. The two perpendicular families touch at their outside radii.
    for axis, count, spacing in [(0, 22, 8.45), (1, 23, 10.1)]:
        for j in range(count):
            offset = (j - (count-1)/2) * spacing
            endpoints = []
            for sign in (-1, 1):
                lo, hi = ((0., sign*pi) if axis else
                          (pi/2, 0. if sign > 0 else pi))
                for _ in range(24):
                    mid = (lo + hi)/2
                    if head(mid)[axis] > (462 + offset if axis else abs(offset)):
                        lo = mid
                    else:
                        hi = mid
                x, y = head(mid)
                endpoints.append((x if axis or offset > 0 else -x, y, .46 if axis else -.46))
            p, q = endpoints
            mesh.tube("String", p, q, .46, .46, 5)
            for a, b in [(p, q), (q, p)]:
                direction = unit(sub(b, a))
                tip = tuple(a[k] + 7.2*direction[k] for k in range(3))
                mesh.tube("Carbon", a, tip, 1.45, 1.12)
                mesh.tube("Carbon", tip, tuple(tip[k] + .6*direction[k] for k in range(3)), 1.12, .46)
    return mesh.parts


def shuttle():
    mesh = Mesh()
    # The speed band is integral to the leather-covered cork, not a decal.
    cap = [(-13., 0.)] + [(-13*cos(i*pi/16), 13*sin(i*pi/16)) for i in range(1, 9)]
    cap.extend([(3., 13), (3.35, 13.18), (6.5, 13.18), (7.2, 13.18),
                (9., 13.18), (9.25, 13), (11., 12.9), (11.9, 12.5),
                (12.25, 11.5), (12.25, 0.)])
    mesh.turn(["Leather"]*9 + ["Carbon", "Carbon", "Flame", "Carbon", "Carbon"]
              + ["Leather"]*4, cap, 32)

    def radius(y):
        return 9.85 + .34*(y-12)

    # Two loops of binding around all sixteen shafts.
    for y in (20, 28):
        r = radius(y) + .64
        mesh.sweep([[(cos(a)*(r + .55*cos(t)), y + .78*sin(t),
                      sin(a)*(r + .55*cos(t))) for a in angles(32)]
                    for t in angles(6)], "Vanes", closed=True)

    for a in angles(16):
        def point(y, s=0.):
            # Roll each vane so adjacent feathers overlap like fan blades.
            t = a + .0026*(y-12)
            r = radius(y) - .245*s - .013*s*s
            return (r*cos(t) - s*sin(t), y, r*sin(t) + s*cos(t))

        # Bare quills continue through the plumage as fine tapered ribs.
        mesh.tube("Quills", point(11), point(35), .98, .70)
        mesh.tube("Quills", point(35), point(55), .70, .49)
        mesh.tube("Quills", point(55), point(73), .49, .10)
        profile = [(31, 0, 0), (35, -2.7, 3.85), (40, -4.3, 5.7),
                   (55, -5.45, 7.1), (65, -5.9, 7.45), (69, -5.65, 6.95),
                   (72, -4.1, 5.8), (73.7, -1.85, 3.45), (74, 0, 0)]
        mesh.sweep([[point(y, s) for s in (left, 0., right)]
                    for y, left, right in profile], "Vanes", open_strip=True)
    return mesh.parts


def linear(hex_code):
    rgb = (c/255 for c in bytes.fromhex(hex_code[1:]))
    return [round(c/12.92 if c <= .04045 else ((c+.055)/1.055)**2.4, 6) for c in rgb]


def write_glb(name, parts):
    """One identity node, one indexed primitive per finish, no external files."""
    binary = bytearray()
    accessors, views, primitives, finishes = [], [], [], []

    def accessor(values, indices=False, bounds=False):
        binary.extend(bytes(-len(binary) % 4))
        start = len(binary)
        if indices:
            binary.extend(struct.pack(f"<{len(values)}H", *values))
        else:
            for xyz in values:
                binary.extend(struct.pack("<3f", *xyz))
        info = dict(bufferView=len(views), count=len(values),
                    componentType=5123 if indices else 5126, type="SCALAR" if indices else "VEC3")
        if bounds:
            info.update(min=list(map(min, zip(*values))), max=list(map(max, zip(*values))))
        views.append(dict(buffer=0, byteOffset=start, byteLength=len(binary)-start,
                          target=34963 if indices else 34962))
        accessors.append(info)
        return len(accessors)-1

    for finish, (positions, normals, triangles) in parts.items():
        assert len(triangles) % 3 == 0 and len(positions) == len(normals)
        assert min(triangles) == 0 and max(triangles) == len(positions)-1
        assert all(abs(sum(v*v for v in normal)-1) < .0001 for normal in normals)
        color, rough, metal = materials[finish]
        pbr = dict(baseColorFactor=linear(color) + [1], roughnessFactor=rough, metallicFactor=metal)
        primitives.append(dict(attributes=dict(POSITION=accessor(positions, bounds=True),
                                               NORMAL=accessor(normals)),
                               indices=accessor(triangles, indices=True), material=len(finishes)))
        finishes.append(dict(name=finish, pbrMetallicRoughness=pbr, doubleSided=finish == "Vanes"))
    doc = dict(asset=dict(version="2.0", generator="Steer / Badminton"),
               scene=0, scenes=[dict(nodes=[0])], nodes=[dict(name=name, mesh=0)],
               meshes=[dict(name=name, primitives=primitives)], materials=finishes,
               accessors=accessors, bufferViews=views, buffers=[dict(byteLength=len(binary))])
    header = json.dumps(doc, separators=(",", ":")).encode()
    header += b" " * (-len(header) % 4)
    binary.extend(bytes(-len(binary) % 4))
    file = OUT / f"{name}.glb"
    file.write_bytes(struct.pack("<4sIII4s", b"glTF", 2, 28+len(header)+len(binary),
                                 len(header), b"JSON") + header +
                     struct.pack("<I4s", len(binary), b"BIN\0") + binary)
    print(file.name, sum(len(t)//3 for _, _, t in parts.values()), "triangles")


if __name__ == "__main__":
    OUT.mkdir(parents=True, exist_ok=True)
    write_glb("Racket", racket())
    write_glb("Shuttle", shuttle())
