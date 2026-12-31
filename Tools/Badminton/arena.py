"""Build the detachable night arena around the existing court. glTF, Y up."""
import json
from math import sqrt
from pathlib import Path
from struct import pack


def minus(a, b):
    return tuple(x-y for x, y in zip(a, b))


def normal(a, b, c):
    x, y, z = minus(b, a)
    u, v, w = minus(c, a)
    d = y*w-z*v, z*u-x*w, x*v-y*u
    length = sqrt(sum(n*n for n in d))
    return tuple(n/length for n in d)


class Arena:
    def __init__(self):
        self.objects = {}
        self.materials = []
        self.view(0)

    def pigment(self, title, rgb, metal=0., glow=(0., 0., 0.)):
        color = [(int(rgb[i:i+2], 16)/255)**2.2 for i in (0, 2, 4)]
        self.materials.append(dict(name=title, emissiveFactor=list(glow), pbrMetallicRoughness=dict(
            baseColorFactor=color+[1.], metallicFactor=metal, roughnessFactor=.58 if metal else .84)))
        return len(self.materials)-1

    def view(self, side):
        # Build a wall in local XY. Local +Z always points toward the court.
        self.side = side

    def point(self, xyz):
        x, y, z = xyz
        for _ in range(self.side):
            x, z = -z, x
        return x, y, z

    def fixture(self, section, name, pivot):
        """Start one editable assembly. Materials stay together under its local pivot."""
        if name in self.objects:
            raise ValueError(f"Duplicate arena fixture: {name}")
        self.origin = self.point(pivot)
        self.parts = {}
        self.objects[name] = (section, self.origin, self.parts)

    def face(self, paint, *corners):
        pts, normals, uv, indices = self.parts.setdefault(paint, ([], [], [], []))
        base = len(pts)//3
        positions = [minus(self.point(p), self.origin) for p in corners]
        n = normal(*positions[:3])
        for p, t in zip(positions, ((0., 0.), (1., 0.), (1., 1.), (0., 1.))):
            pts.extend(p)
            normals.extend(n)
            uv.extend(t)
        indices.extend((base, base+1, base+2))
        if len(corners) == 4:
            indices.extend((base, base+2, base+3))

    def box(self, material, mid, size):
        x, y, z = mid
        a, b, c = [s/2 for s in size]
        pts = [(x+i*a, y+j*b, z+k*c) for k in (-1, 1) for j in (-1, 1) for i in (-1, 1)]
        for corners in ((4, 5, 7, 6), (1, 0, 2, 3), (0, 4, 6, 2), (5, 1, 3, 7), (6, 7, 3, 2), (0, 1, 5, 4)):
            self.face(material, *(pts[i] for i in corners))

    def stripe(self, ink, x, y, z, w, h, shear=0.):
        self.face(ink, (x-w, y-h, z), (x+w, y-h, z), (x+w+shear, y+h, z), (x-w+shear, y+h, z))

    def crest(self, x, y, z, paint, w):
        # Three flights of a shuttle, also used on the score pennants.
        for sign in (-1, 1):
            self.stripe(paint, x+sign*w*.28, y-w*.04, z, w*.127, w*.54, w*.41*sign)
        self.stripe(paint, x, y+w*.24, z, w*.126, w*.78)
        self.face(paint, (x, y-1.12*w, z), (x+.32*w, y-.72*w, z), (x-.32*w, y-.72*w, z))

    def build(self):
        # A hint of diffuse bounce keeps the raked seating legible even on
        # systems running without screen-space or probe lighting.
        shadow = self.pigment("Acoustic liner", "0A101A", 0., (.003, .005, .009))
        tile = self.pigment("Slate", "15222E", .22, (.008, .014, .024))
        rubber = self.pigment("Rubber", "0C1521", 0., (.004, .007, .014))
        steel = self.pigment("Brushed truss", "344553", .56, (.017, .027, .044))
        alloy = self.pigment("Aluminium", "687682", .69, (.030, .042, .062))
        cloth = [self.pigment("Indigo", "163875", 0., (.006, .016, .079)),
                 self.pigment("Madder", "922C13", 0., (.093, .013, .004))]
        ink = self.pigment("Champagne", "BEA579", .13, (.079, .059, .035))
        seats = [self.pigment("Upper stand", "273851", 0., (.012, .026, .051)),
                 self.pigment("Lower stand", "213246", 0., (.009, .018, .039))]
        light = self.pigment("Fluorescent", "CDDFF6", 0., (.72, .82, 1.))
        led = [self.pigment("Ice", "2578BF", 0., (.018, .24, .70)),
               self.pigment("Heat", "D65C26", 0., (.68, .14, .015))]
        box, fixture = self.box, self.fixture
        fixture("Structure", "Arena floor", (0, -.114, 0))
        box(rubber, (0, -.114, 0), (26, .18, 36))
        # Leave the skylight open along the primary light's path so that
        # the athletes and their rackets can cast shadows onto the court.
        for end, x in (("West", -12.2), ("East", 9.6)):
            fixture("Structure", f"{end} roof", (x, 10, 0))
            box(shadow, (x, 10, 0), (3.4, .2, 36))
            for i, z in enumerate((-7., 0., 7.), 1):
                fixture("Lights", f"{end} ceiling lamp {i}", (x, 9.70, z))
                box(alloy, (x, 9.70, z), (2.72, .20, 5.0))
                for side in (-1.,1.):
                    box(light, (x+side*.72, 9.54, z), (.21,.11,4.7))
        for end, z in (("North", -13.), ("South", 13.)):
            fixture("Structure", f"{end} roof", (0, 10, z))
            box(shadow, (0, 10, z), (26, .2, 4.0))
        for side, end in enumerate(("North", "East", "South", "West")):
            self.view(side)
            width, depth = (14.8, 11.3) if side % 2 == 0 else (18.4, 7.4)
            wall = -depth-4
            paint = side//2
            fixture("Structure", f"{end} wall", (0, 0, wall))
            box(shadow, (0, 4.95, wall), (width+9, 10.5, .18))
            # Low barrier with a recessed ribbon and steel kick plate.
            fixture("Barriers", f"{end} barrier", (0, 0, -depth))
            box(rubber, (0, .43, -depth), (width, .87, .17))
            box(steel, (0, .052, -depth+.08), (width, .06, .08))
            box(steel, (0, .89, -depth), (width, .044, .20))
            bays = 6 if side % 2 == 0 else 8
            span = width/bays
            for k in range(bays):
                x = (k-(bays-1)/2)*span
                color = paint if side % 2 == 0 else int((k < bays/2) == (side == 3))
                front = -depth+.10
                fixture("Displays", f"{end} ribbon {k+1}", (x, .46, front))
                self.stripe(tile, x, .46, front, span*.495, .30)
                self.stripe(led[color], x, .799, front, span*.478, .009)
                self.crest(x, .46, front+.01, ink, .17)
                for sign in (-1, 1):
                    self.stripe(steel, x+sign*.68, .46, front+.01, .37, .009)
                # Each stepped bay is a moveable section, including its seating or stairs.
                is_aisle = k in (1, bays-2)
                kind = "aisle" if is_aisle else "stand"
                fixture("Stands", f"{end} {kind} {k+1}", (x, 0, -depth-1.84))
                for row in range(4):
                    y, z = .28+row*.54, -depth-.61-row*.82
                    box(tile, (x, y, z), (span-.014, .32, .79))
                    if is_aisle:
                        box(steel, (x, y+.29, z-.19), (span-.06, .26, .39))
                        self.stripe(ink, x, y+.12, z+.40, span*.46, .013)
                    else:
                        for lane in range(4):
                            sx = x+(lane-1.5)*span/4
                            box(shadow, (sx, y+.35, z), (.47, .13, .43))
                            box(seats[(lane+row+k)%2], (sx, y+.59, z-.2), (.46, .43, .08))
                            self.stripe(steel, sx, y+.76, z-.154, .12, .008)
                fixture("Panels", f"{end} acoustic panel {k+1}", (x, 6., wall+.12))
                box(tile, (x, 6., wall+.12), (span-.03, 6.8, .16))
                for j in range(8):
                    box(shadow, (x+(j-3.5)*span/8, 6.2, wall+.24), (.076, 5.8, .07))
                box(steel, (x-span/2, 4.85, wall+.32), (.14, 9.7, .23))
                if k%2 == 0:
                    fixture("Lights", f"{end} wall lamp {k+1}", (x, 3.22, wall+.72))
                    box(steel, (x, 3.22, wall+.72), (span*.79, .075, .12))
                    self.stripe(light, x, 3.22, wall+.79, span*.38, .021)
                    fixture("Displays", f"{end} chevrons {k+1}", (x, 4.36, wall+.38))
                    for j in range(3):
                        self.stripe(led[color], x-.60+.46*j, 4.36, wall+.38, .116, .44, .41)
                else:
                    z = wall+.91
                    fixture("Banners", f"{end} banner {k+1}", (x, 7.82, z))
                    box(steel, (x, 7.82, z), (1.85, .055, .064))
                    self.stripe(cloth[color], x, 5.30, z, .81, 2.48)
                    self.face(cloth[color], (x, 2.16, z), (x+.81, 2.82, z), (x-.81, 2.82, z))
                    for sign in (-1, 1):
                        self.stripe(ink, x+sign*.721, 5.30, z+.006, .012, 2.46)
                    self.crest(x, 4.55, z+.01, ink, .59)
            fixture("Structure", f"{end} crossbeam", (0, 8.22, wall+.27))
            box(steel, (0, 8.22, wall+.27), (width+9., .36, .6))
            for i, shift in enumerate((-1, 1), 1):
                fixture("Structure", f"{end} upright {i}", (shift*(width*.5-.08), 0, -depth))
                box(alloy, (shift*(width*.5-.08), 4.15, -depth), (.11, 8.3, .11))
            if side % 2 == 1:
                for i, x in enumerate((-10.3, 10.3), 1):
                    fixture("Barriers", f"{end} safety block {i}", (x, 0, -depth))
                    box(rubber, (x, .45, -depth), (2.23, .9, .17))
            # The rim sits behind the furthest legal dodge and camera orbit.
            fixture("Structure", f"{end} lighting truss", (0, 6.64, -depth+.4))
            box(steel, (0, 6.64, -depth+.4), (width+2, .32, .42))
            for i, x in enumerate((-.325, .0, .325), 1):
                fixture("Lights", f"{end} rim lamp {i}", (width*x, 6.44, -depth+.50))
                box(light, (width*x, 6.44, -depth+.50), (width*.23, .072, .215))
        return self

    def write(self, path):
        buf = bytearray()
        views, accessors, meshes, nodes = [], [], [], []

        def stream(data, kind, size, positions=None):
            index = kind == "SCALAR"
            layout = dict(bufferView=len(views), componentType=5125 if index else 5126,
                          count=len(data)//(4*size), type=kind)
            if positions is not None:
                layout.update(min=[min(positions[i::3]) for i in range(3)], max=[max(positions[i::3]) for i in range(3)])
            views.append(dict(buffer=0, byteOffset=len(buf), byteLength=len(data), target=34963 if index else 34962))
            buf.extend(data)
            accessors.append(layout)
            return len(accessors)-1

        # Share identical local meshes. Compare the actual GLB streams so differences
        # in materials, normals, UVs or triangle order cannot collapse two designs.
        prototypes = {}
        for name, (section, origin, parts) in self.objects.items():
            streams = tuple((material, *(pack(f"<{len(values)}{code}", *values)
                                        for values, code in zip(arrays, "fffI")))
                            for material, arrays in parts.items())
            if streams not in prototypes:
                primitives = []
                for material, pts, normals, uv, ids in streams:
                    attrs = dict(POSITION=stream(pts, "VEC3", 3, parts[material][0]),
                                 NORMAL=stream(normals, "VEC3", 3), TEXCOORD_0=stream(uv, "VEC2", 2))
                    primitives.append(dict(attributes=attrs, indices=stream(ids, "SCALAR", 1),
                                           material=material, mode=4))
                prototypes[streams] = len(meshes)
                meshes.append(dict(name=name, primitives=primitives))
            nodes.append(dict(name=name, mesh=prototypes[streams], translation=origin,
                              extras=dict(editId=name.replace(" ", "-"), section=section)))
        gltf = dict(asset=dict(version="2.0", generator="Steer Badminton"), scene=0, scenes=[dict(nodes=list(range(len(nodes))))],
                    nodes=nodes, meshes=meshes, materials=self.materials, buffers=[dict(byteLength=len(buf))],
                    bufferViews=views, accessors=accessors)
        data = json.dumps(gltf, separators=(",", ":"), allow_nan=False).encode()
        data += b" "*(-len(data) % 4)
        path.write_bytes(pack("<4sIII4s", b"glTF", 2, 28+len(buf)+len(data), len(data), b"JSON")+data+
                         pack("<I4s", len(buf), b"BIN\0")+buf)
        return gltf


if __name__ == "__main__":
    Arena().build().write(Path(__file__).resolve().parents[2]/"Projects/Badminton/Badminton.steer/Assets/Models/RacketHall.glb")
