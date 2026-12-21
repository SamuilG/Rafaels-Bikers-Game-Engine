"""Generate the court and net. Blender 4.5 in background mode, no add-ons.
Geometry in this file uses Blender axes (+Z up). Export is glTF (+Y up).
"""
import math
from math import cos, sin, pi, tau
from pathlib import Path
import sys

import bpy
import bmesh
import numpy as np
from mathutils import Vector, Matrix

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / 'Tools/PBRStudio'))
from build_models import png, linear, smooth

OUT = ROOT / 'Projects/Badminton/Badminton.steer/Assets/Models'
TMP = ROOT / 'Intermediate/Badminton'
for directory in (TMP, OUT):
    directory.mkdir(parents=True, exist_ok=True)


def tile_noise(n, cells, rng):
    """Smooth interpolation across a wrapping lattice."""
    p = np.arange(n, dtype='f') * cells / n
    i = p.astype('i')
    t = smooth(0, 1, p-i).astype('f')
    field = rng.standard_normal((cells, cells), dtype='f')
    field = field[:, i] * (1-t) + field[:, (i+1) % cells] * t
    return field[i] * (1-t[:, None]) + field[(i+1) % cells] * t[:, None]


def maps(tag, pigment, rough, height):
    # Height is signed, measured in texels. Differentiate across wrap boundaries.
    nx, ny = [np.roll(height, 1, axis) - np.roll(height, -1, axis) for axis in (1, 0)]
    gain = .5 / np.sqrt(4 + nx**2 + ny**2)
    data = [png(pigment), png(1, rough, 0), png(.5+gain*nx, .5-gain*ny, .5+2*gain)]
    images = []
    for kind, pixels in zip(('Color', 'ORM', 'Normal'), data):
        path = TMP / f'{tag}_{kind}.png'
        path.write_bytes(pixels)
        image = bpy.data.images.load(str(path))
        if kind != 'Color':
            image.colorspace_settings.name = 'Non-Color'
        images.append(image)
    return images


def vinyl():
    # A 1.5 metre roll repeat. Irregular grains with rounded shoulders and
    # fine valleys, plus longer burnished swipes in the roughness channel.
    n, cells = 2048, 314
    rng = np.random.default_rng(763)
    def noise(step):
        return tile_noise(n, step, rng)
    y, x = np.mgrid[:n, :n].astype('f') * (cells/n)
    x += .17 * noise(180) + .047 * noise(580)
    y += .17 * noise(180) + .047 * noise(580)
    i, j = np.floor(x).astype('i'), np.floor(y).astype('i')
    x, y = x-i, y-j
    jitter = rng.uniform(.075, .925, (cells, cells, 2)).astype('f')
    a = b = np.full((n, n), 9., 'f')
    for u in (-1, 0, 1):
        for v in (-1, 0, 1):
            pt = jitter[(i+u) % cells, (j+v) % cells]
            d = np.hypot(x-u-pt[:, :, 0], y-v-pt[:, :, 1]).astype('f')
            a, b = np.minimum(a, d), np.minimum(b, np.maximum(a, d))
    pebble = smooth(0, .39, b-a)*.58 + .42*(1-smooth(.06, .76, a))
    grit = noise(1260)
    cloud = .35*noise(6) + .35*noise(21) + .50*noise(77)
    wipe = np.zeros_like(pebble)
    for _ in range(42):
        cx, cy = rng.integers(220, n-220, 2)
        yy, xx = np.mgrid[-215:215, -215:215].astype('f')
        angle = rng.uniform(-pi, pi)
        r = xx*cos(angle)+yy*sin(angle)
        s = -xx*sin(angle)+yy*cos(angle)+r*r*rng.uniform(-.004, .004)
        stroke = np.exp(-((r/rng.uniform(25, 110))**2+(s/rng.uniform(1.2, 8.5))**2))
        wipe[cy-215:cy+215, cx-215:cx+215] += stroke * rng.uniform(.28, 1.)
    tint = .923 + .057*pebble + .012*cloud + .011*grit - .025*wipe
    rough = .596 - .107*pebble + .033*grit + .033*cloud - wipe*.095
    height = .34*pebble + .067*grit + .034*noise(810) + .09*cloud
    return maps('PVC', tint, rough, height)


def canvas():
    # Tabby weave with slightly uneven picks and a stitched double hem.
    n = 512
    rng = np.random.default_rng(9556)
    y, x = np.mgrid[:n, :n].astype('f') / n
    x = x*66 + .038*tile_noise(n, 31, rng)
    v = y*76 + .036*tile_noise(n, 27, rng)
    pick = (np.floor(x)+np.floor(v)) % 2 == 0
    weave = np.sin(pi*(np.where(pick, x, v) % 1))**.6
    thread = np.where(pick, .93, .69)*weave
    fibre = tile_noise(n, 386, rng)
    seam = np.exp(-((y-.884)/.019)**2) + np.exp(-((y-.223)/.021)**2)
    point = smooth(.9, .99, np.cos(x/6*tau)) * seam
    stitch = seam*smooth(.06, .55, np.abs(np.sin(x/12*tau)))
    tone = .794+.21*thread+.037*fibre-.21*seam-.32*point+.16*stitch
    return maps('Binding', tone, .725+.08*thread-.06*fibre,
                .77*thread+.088*fibre-2.25*seam-1.1*point+2.4*stitch)


def material(name, color, rough=.5, metal=0., images=None, bump=1.):
    m = bpy.data.materials.new(name)
    m.use_nodes = True
    m.use_backface_culling = True
    tree = m.node_tree
    bsdf = tree.nodes.get('Principled BSDF')
    rgba = (*linear(color), 1.)
    m.diffuse_color = rgba
    bsdf.inputs['Base Color'].default_value = rgba
    bsdf.inputs['Roughness'].default_value = rough
    bsdf.inputs['Metallic'].default_value = metal
    if not images:
        return m

    def node(kind, x, y):
        item = tree.nodes.new('ShaderNode'+kind)
        item.location = x, y
        return item
    color_map, packed, normal = [node('TexImage', -990, y) for y in (505, 134, -240)]
    for item, data in zip((color_map, packed, normal), images):
        item.image = data
    mul = node('Mix', -570, 530)
    mul.data_type = 'RGBA'
    mul.blend_type = 'MULTIPLY'
    mul.inputs[0].default_value = 1.
    mul.inputs[7].default_value = rgba
    link = tree.links.new
    link(color_map.outputs[0], mul.inputs[6])
    link(mul.outputs[2], bsdf.inputs['Base Color'])
    split = node('SeparateColor', -657, 100)
    link(packed.outputs[0], split.inputs[0])
    link(split.outputs[2], bsdf.inputs['Metallic'])
    link(split.outputs[1], bsdf.inputs['Roughness'])
    normals = node('NormalMap', -535, -255)
    normals.inputs['Strength'].default_value = bump
    link(normal.outputs[0], normals.inputs['Color'])
    link(normals.outputs[0], bsdf.inputs['Normal'])
    return m


def obj(name, data, mat):
    data.materials.append(mat)
    result = bpy.data.objects.new(name, data)
    bpy.context.collection.objects.link(result)
    return result


def mesh(name, verts, faces, mat, uvs=None, soft=False):
    data = bpy.data.meshes.new(name)
    data.from_pydata(verts, [], faces)
    data.update()
    if soft:
        data.polygons.foreach_set('use_smooth', [True]*len(faces))
    if uvs:
        layer = data.uv_layers.new()
        uv = np.asarray(uvs, 'f')
        layer.data.foreach_set('uv', uv[np.asarray([k.vertex_index for k in data.loops], dtype='i')].ravel())
    return obj(name, data, mat)


def court():
    grain = vinyl()
    play = material('Jade | embossed sport vinyl', '15966E', images=grain)
    outer = material('Ocean | safety apron', '145483', images=grain)
    paint = material('Chalk | polyurethane ink', 'FCFDF7', images=grain, bump=.69)
    weld = material('Jade | heat weld', '118260', .42)
    blue_weld = material('Ocean | heat weld', '144971', .45)
    lip = material('Foam | cut edge', '112E40', .76)
    # Use a partition of the finished surface, not decals. All marking widths
    # include end intersections. There is no white line directly below the net.
    xs = {0., .02, 2.55, 2.59, 3.01, 3.05, 3.75, 5.30}
    ys = {0., 1.98, 2.02, 5.90, 5.94, 6.66, 6.70, 7.50, 9.}
    for x in (.75, 2.25, 3.75):
        xs.update([x-.002, x+.002])
    ys.update([7.498, 7.502])
    def spans(points):
        grid = sorted(points | {-p for p in points})
        return zip(grid[:-1], grid[1:])

    def finish(x, y):
        x, y = abs(x), abs(y)
        if x <= 3.05 and y <= 6.7 and (
                x>3.01 or 2.55<x<2.59 or (x<.02 and y>1.98) or
                1.98<y<2.02 or 5.90<y<5.94 or y>6.66):
            return paint
        if x < 3.75 and y < 7.50:
            return weld if abs(x % 1.5 - .75)<.002 or y>7.498 else play
        return blue_weld if abs(y-7.5)<.002 or abs(x-3.75)<.002 else outer

    tiles = {mat: ([], [], []) for mat in (paint, play, outer, weld, blue_weld)}
    for a, b in spans(xs):
        for c, d in spans(ys):
            mat = finish((a+b)/2, (c+d)/2)
            verts, faces, uv = tiles[mat]
            faces.append(tuple(range(len(verts), len(verts)+4)))
            # Offset the tile at each roll, keep printed lines registered.
            shift = ((a+b)*.5+.75)//1.5 * .371
            for x, y in ((a, c), (b, c), (b, d), (a, d)):
                verts.append((x, y, 0))
                uv.append((x/1.5, y/1.5+shift))
    for mat, (verts, faces, uv) in tiles.items():
        mesh(mat.name, verts, faces, mat, uv if mat in (paint, play, outer) else None)
    # Side faces and backing only. No coplanar second surface under the mat.
    corners = [(-5.3, -9), (5.3, -9), (5.3, 9), (-5.3, 9)]
    mesh('Cushion | closed cell backing', [(x,y,z) for z in (0,-.008) for x,y in corners],
         [(i,i+4,(i+1)%4+4,(i+1)%4) for i in range(4)]+[(7,6,5,4)], lip)


def export(name):
    bpy.ops.export_scene.gltf(filepath=str(OUT / (name+'.glb')), export_format='GLB',
        export_yup=True, export_cameras=False, export_lights=False, export_materials='EXPORT',
        export_normals=True, export_texcoords=True, export_animations=False,
        export_skins=False, export_morph=False, export_apply=True, export_tangents=True)


def reset():
    bpy.ops.wm.read_factory_settings(use_empty=True)



class Cord:
    """Collect many swept filaments into a single draw, without transparency."""
    def __init__(self, mat, name):
        self.mat, self.name = mat, name
        self.vertices, self.faces = [], []

    def add(self, points, radius, sides=6):
        pts = list(map(Vector, points))
        ring = [Vector((cos(tau*j/sides), sin(tau*j/sides))) for j in range(sides)]
        u = (pts[1]-pts[0]).orthogonal().normalized()
        for i, point in enumerate(pts):
            t = (pts[min(len(pts)-1, i+1)]-pts[max(0, i-1)]).normalized()
            v = t.cross(u).normalized()
            u = v.cross(t)
            off = len(self.vertices)
            self.vertices.extend(point+radius*(a*u+b*v) for a,b in ring)
            if i:
                for j in range(sides):
                    a, b = off+j, off+(j+1)%sides
                    self.faces.append((a-sides, b-sides, b, a))

    def finish(self):
        mesh(self.name, self.vertices, self.faces, self.mat, soft=True)


def crown(x):
    return 1.524 + .026*(x/3.05)**2


def web():
    nylon = material('Cord | mulberry nylon', '3A2026', .52)
    bound = material('Tape | braided selvage', '202337', .68)
    tape = material('Tape | woven cotton', 'FFFDF2', images=canvas())
    net = Cord(nylon, 'Net | interlaced 18.3 mm')
    # Tension at the posts, with slight displacement along the lower edge.
    nx, ny, width = 332, 39, 3.034
    def point(i, j, sign):
        x = (2*i/nx - 1)*width
        w = sin(pi*i/nx)
        d = j/ny
        y = (.003*sin(x*4.4) + .005*sin(x*1.9))*w*d
        y += sign*.00072*(-1 if (i+j)%2 else 1)
        z = crown(x) - .036 - d*.713 - .0028*w*sin(j*pi/ny)
        return (x, y, z)
    for i in range(nx+1):
        net.add([point(i, j, 1) for j in range(ny+1)], .00086)
    for j in range(ny+1):
        net.add([point(i, j, -1) for i in range(nx+1)], .00086)
    net.finish()
    # Two real faces of a folded tape, rounded over a taut cable. Small waves
    # at the hem break up the grazing highlights without disturbing net height.
    def ribbon(name, profile, mat, lower):
        vs, uv, fs = [], [], []
        m = len(profile)
        for i in range(nx+1):
            x = (2*i/nx-1)*3.05
            bend = (sin(18*x)+.5*sin(62*x)+.18*sin(145*x))*sin(pi*i/nx)
            y = point(i, ny, 0)[1] if lower else 0
            for k, (offset, drop) in enumerate(profile):
                wrinkling = .0008*bend*(1 if lower else drop/.0375)
                vs.append((x, y+offset+wrinkling, crown(x)-drop))
                uv.append((x/.0375, 1-drop/.0375))
                if i:
                    a, b = (i-1)*m+k, (i-1)*m+(k+1)%m
                    fs.append((a, a+m, b+m, b))
        mesh(name, vs, fs, mat, None if lower else uv, True)
    edge = [(-.0016, .0375), (-.00215,.0371), (-.00235,.035), (-.0019,.033),
            (-.00185,.028), (-.0021,.010), (-.0025,.0075), (-.0032,.0058),
            (-.00365,.004), (-.0033,.002), (-.002,.0006)]
    ribbon('Net | top binding', edge+[(0.,0.)]+[(-y,d) for y,d in reversed(edge)], tape, False)
    ribbon('Net | foot binding', [(-.0016,.760),(-.002,.7595),(-.00195,.748),(-.0016,.747),
        (.0016,.747),(.00195,.748),(.002,.7595),(.0016,.760)], bound, True)
    for side in (-1,1):
        block(bound, (side*3.041, 0, 1.158), (.019, .0048, .736), .0013)
    return bound


def block(mat, loc, size, bevel, tilt=0):
    """Rounded rectangular stock; tilt around Y is in radians."""
    bm = bmesh.new()
    bmesh.ops.create_cube(bm, size=1)
    bmesh.ops.scale(bm, vec=Vector(size), verts=bm.verts[:])
    bmesh.ops.bevel(bm, geom=bm.edges[:], offset=bevel, segments=3, profile=.5)
    bm.transform(Matrix.Translation(loc) @ Matrix.Rotation(tilt, 4, 'Y'))
    data = bpy.data.meshes.new(mat.name)
    bm.to_mesh(data)
    bm.free()
    obj(mat.name, data, mat)


def cylinder(mat, loc, r, length, axis='Z', bevel=.00045, sides=28):
    bm = bmesh.new()
    bmesh.ops.create_cone(bm, cap_ends=True, segments=sides, radius1=r, radius2=r, depth=length)
    if bevel:
        bmesh.ops.bevel(bm, geom=[e for e in bm.edges if e.calc_face_angle()>.75 and
            abs((e.verts[0].co-e.verts[1].co).z)<1e-6], offset=bevel, segments=2)
    for face in bm.faces:
        face.smooth = sides>8 and abs(face.normal.z)<.9999
    turns = dict(X=('Y',pi/2), Y=('X',-pi/2), Z=('Z',0))
    direction, angle = turns[axis]
    bm.transform(Matrix.Translation(loc) @ Matrix.Rotation(angle, 4, direction))
    data = bpy.data.meshes.new(mat.name)
    bm.to_mesh(data)
    bm.free()
    obj(mat.name, data, mat)


def posts(selvage):
    blue = material('Upright | marine enamel', '184887', .31, .22)
    midnight = material('Support | deep indigo', '162D4E', .37, .35)
    accent = material('Safety | saffron enamel', 'F6A91C', .30, .17)
    steel = material('Hardware | brushed alloy', 'C3CCCE', .29, .84)
    rubber = material('Rubber | black EPDM', '191F24', .68)
    polymer = material('Pulley | ivory acetal', 'F2EBCC', .44)
    laces = Cord(polymer, 'Net | side laces and halyards')
    for side in (-1,1):
        def p(x, y, z):
            return (side*(3.05+x), y, z)
        # Low counterweight with rubber pads, axle and two transport wheels.
        for dx in (.074, .59):
            for dy in (-.11, .11):
                cylinder(rubber, p(dx, dy, .011), .031, .022, bevel=.0022)
        block(midnight, p(.347,0,.049), (.694,.309,.061), .014)
        block(blue, p(.414,0,.114), (.522,.285,.092), .021)
        block(accent, p(.417,0,.084), (.529,.288,.016), .005)
        block(midnight, p(.413,0,.160), (.477,.24,.010), .005)
        for dx in (.215,.61):
            for dy in (-.093,.093):
                cylinder(steel, p(dx,dy,.166), .013, .003)
                cylinder(steel, p(dx,dy,.171), .0085, .009, sides=6)
        cylinder(steel,p(.672,0,.058), .009,.392,'Y')
        for k in (-1,1):
            cylinder(rubber,p(.672,.170*k,.058),.054,.038,'Y',.006,40)
            cylinder(steel,p(.672,.190*k,.058),.029,.004,'Y',.001)
            cylinder(midnight,p(.672,.194*k,.058),.016,.009,'Y',.002)
            cylinder(steel,p(.672,.199*k,.058),.008,.007,'Y',sides=6)
        block(blue, p(.027,0,.825),(.054,.054,1.40),.0045)
        block(midnight, p(.034,0,.176),(.068,.074,.21),.004)
        block(accent,p(.034,0,.278),(.069,.075,.022),.002)
        block(midnight,p(.072,0,.09),(.144,.149,.024),.004)
        for k in (-1,1):
            for x in (.025, .115):
                cylinder(steel, p(x,.057*k,.105),.009,.01,sides=6)
        block(blue,p(.171,0,.318),(.042,.045,.396),.003,-side*math.atan2(.255,.318))
        block(midnight,p(.031,0,.468),(.061,.062,.068),.003)
        for k in (-1,1):
            cylinder(steel,p(.032,.031*k,.467),.009,.008,'Y',sides=6)
        # Head roller, cheeks and stainless pin. Tape runs directly into it.
        block(accent,p(.027,0,1.47),(.055,.055,.020),.0016)
        cylinder(polymer,p(.028,0,1.529),.018,.038,'Y')
        cylinder(midnight,p(.028,0,1.529),.015,.040,'Y')
        for k in (-1,1):
            block(blue,p(.027,k*.0235,1.522),(.054,.008,.056),.003)
            cylinder(steel,p(.028,k*.0295,1.529),.007,.006,'Y',sides=6)
        block(midnight,p(.067,0,1.169),(.052,.049,.112),.0035)
        cylinder(steel,p(.092,0,1.178),.024,.086,'Y')
        for k in (-1,1):
            cylinder(accent,p(.092,.023*k,1.178),.032,.007,'Y',.0014)
            cylinder(steel,p(.092,.033*k,1.178),.012,.013,'Y',sides=6)
        block(steel,p(.092,-.045,1.139),(.018,.008,.096),.003)
        cylinder(midnight,p(.092,-.086,1.099),.011,.078,'Y',.0025)
        path = [p(-.004,0,1.546)]
        path.extend(p(.028+.017*sin(a),0,1.529+.017*cos(a)) for a in np.linspace(0,1.4,10))
        path.extend(p(.092+.0255*cos(a),-.017*a/(6*pi),1.178+.0255*sin(a))
                    for a in np.linspace(.17,-6*pi,134))
        laces.add(path,.00235,9)
        # Woven-in loops and bolt heads along the sleeve.
        for h in (.801,.969,1.137,1.305,1.495):
            for k in (-1,1):
                cylinder(steel,p(-.008,k*.0026,h),.0049,.001,'Y',.0002,16)
                cylinder(rubber,p(-.008,k*.0032,h),.0028,.0006,'Y',0,16)
            path = [(-.008,-.003),(-.002,-.026),(.002,-.028),(.05,-.028),
                    (.055,-.024),(.055,.024),(.05,.028),(.002,.028),(-.002,.026),(-.008,.003)]
            laces.add([p(x,y,h+.002*sin(j*pi/9)) for j,(x,y) in enumerate(path)], .0015, 8)
        # Consistent manufacturer-style chevrons on the outer upright.
        for k in (-1,1):
            for z in (.618,.65,.682):
                block(accent, p(.027,.027*k,z),(.035,.0011,.012),.00044,side*.42)
    laces.finish()
    # Collapse small hardware by finish for the engine. Transforms are baked
    # into world-space vertices, so individual groups share the same origin.
    for mat in (blue, midnight, accent, steel, rubber, polymer, selvage):
        pieces = [o for o in bpy.context.scene.objects if o.active_material == mat and
                  not o.name.startswith('Net | side laces')]
        bpy.ops.object.select_all(action='DESELECT')
        for item in pieces:
            item.select_set(True)
        bpy.context.view_layer.objects.active = pieces[0]
        bpy.ops.object.join()
        pieces[0].name = mat.name


if __name__ == '__main__':
    if '--net-only' not in sys.argv:
        reset()
        court()
        export('Court')
    reset()
    posts(web())
    export('Net')
