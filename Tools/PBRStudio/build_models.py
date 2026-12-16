"""Build the editable material check sphere and Steer Engine's embedded GLBs.
Run with Blender in background factory-startup mode. No download is required.
"""
import json
import math
from pathlib import Path
import struct
import zlib

import bpy
import numpy as np
from mathutils import Quaternion, Vector

ROOT = Path(__file__).resolve().parents[2]
OUT = ROOT / "Projects/PBRStudio/PBRStudio.steer/Assets/Models"
WORK = ROOT / "Intermediate/Diagnostics/pbr-studio"
OUT.mkdir(parents=True, exist_ok=True)
WORK.mkdir(parents=True, exist_ok=True)
TAU = math.tau
DATA = {}
IMAGES = {}
MESHES = {}


def png(*channels):
    """Pack data or sRGB channels into an 8-bit PNG without a color transform."""
    if len(channels) == 1:
        channels *= 3
    a = np.stack(np.broadcast_arrays(*channels), axis=-1)
    a = np.rint(np.clip(a, 0, 1) * 255).astype(np.uint8)
    h, w, d = a.shape

    def chunk(tag, payload):
        return (struct.pack(">I", len(payload)) + tag + payload +
                struct.pack(">I", zlib.crc32(tag + payload)))

    header = struct.pack(">IIBBBBB", w, h, 8, 2 if d == 3 else 6, 0, 0, 0)
    a[:, 1:] = a[:, 1:] - a[:, :-1]
    raw = b"".join(b"\x01" + row.tobytes() for row in a)
    return b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", header) + chunk(b"IDAT", zlib.compress(raw, 7)) + chunk(b"IEND", b"")


def smooth(lo, hi, x):
    t = np.clip((x-lo)/(hi-lo), 0, 1)
    return t*t*(3-2*t)


def normal_map(height, strength):
    dy, dx = np.gradient(height)
    dx[:, 0] = dx[:, -1] = (height[:, 1] - height[:, -2]) * .5
    x, y = -dx*strength, dy*strength
    scale = .5 / np.sqrt(x*x+y*y+1)
    return png(.5+x*scale, .5+y*scale, .5+scale)


def textures():
    # The pole of the UV chart follows the circular inspection window.
    v, u = np.mgrid[:768, :1536].astype(np.float32)
    u, v = (u+.5)/1536, (v+.5)/768
    # Keep a non-zero radial derivative across the visible equator.
    r = 2.94*v*(1-smooth(.665,1.,v))
    x, y = r*np.cos(TAU*u), r*np.sin(TAU*u)

    # Hexagonal ceramic relief with bevels and a matching linear height field.
    a = 6.7*x
    b = 6.7*y
    def cell(px, py):
        q = np.abs((px+.5) % 1 - .5)
        s = np.abs((py+math.sqrt(3)/2) % math.sqrt(3) - math.sqrt(3)/2)
        return np.maximum(q, .5*q+.8660254*s)
    d = np.minimum(cell(a, b), cell(a-.5, b-.8660254))
    h = 1-smooth(.32,.46,d)
    grain = np.sin(15*x+35*y+np.sin(9*x))
    IMAGES['Relief height'] = png(h)
    IMAGES['Relief normals'] = normal_map(h, 2.8)
    IMAGES['Honeycomb'] = png(.31+.67*h, .23+(.53+grain*.10)*h, .115+(.30+grain*.12)*h)

    # Pebbled graphite. Dimples are lit by the actual normal map.
    a, b = 12*x, 12*y
    dist = np.hypot((a + (np.floor(b)%2)*.5)%1-.5,b%1-.5)
    pebbles = smooth(.085,.42,dist)
    IMAGES['Graphite relief'] = normal_map(pebbles, 3.1)
    IMAGES['Graphite AO'] = png(.42+.58*pebbles)

    # Twill with crossing warp/weft highlights. Fade to a solid finish at the poles.
    a, b = 14*(x+y), 14*(x-y)
    warp = ((np.floor(a) + np.floor(b)) % 4) < 2
    strand = np.where(warp, a, b)
    twill = (.53+.42*np.sin(np.pi*(strand%1))**2 + .05*np.sin(6*TAU*strand))
    twill *= np.where(warp, 1, .64)
    IMAGES['Twill'] = png(twill, twill, twill)
    IMAGES['Twill normals'] = normal_map(twill, 1.9)
    satin = .78+.11*np.sin(44*TAU*x)*np.sin(47*TAU*y)+.09*np.sin(66*TAU*y)
    IMAGES['Loom'] = normal_map(satin, 1.8)

    # Thin-film optical thickness (G), leaf pigment and reverse lighting (A).
    wave = .5+.33*np.sin(4*x+4*y+np.sin(6*x-4*y))+.14*np.cos(7*x-2*y)
    IMAGES['Oxide film'] = png(1, wave, 1)
    veins = np.abs(np.sin(30*x-14*y+2*np.sin(6*y+2*x)))
    leaf = .38+.5*smooth(.04,.44,veins)+.09*np.sin(8*y)
    IMAGES['Jade veins'] = png(.50+.39*leaf, .58+.4*leaf, .33+.45*leaf)
    IMAGES['Jade transmission'] = png(1,1,1,leaf)

    # The thickness texture is a conservative approximation of a ball's chord.
    # It follows the cap axis, not the camera or a screen-space capture.
    IMAGES['Glass depth'] = png(1, .22+.78*np.abs(np.cos(np.pi*v)), 1)

    # Electric blue instrument markings. Darkness between lines is reflective.
    def stripe(s, width):
        return 1-smooth(width,width+.002, np.abs(s))
    dial = np.maximum(stripe(v-.191,.006), stripe(v-.202,.001))
    dial += stripe(v-.154,.016)*smooth(.63,.82,np.cos(52*TAU*u))
    dial += stripe(v-.105,.002)+stripe(v-.039,.004)+stripe(v-.382,.005)
    dial += stripe(v-.074,.026)*smooth(.0,.15,np.sin(5*TAU*u+v*60))
    IMAGES['Dial emission'] = png(np.clip(dial,0,1))


def linear(code):
    color = [int(code[i:i+2],16)/255 for i in (0,2,4)]
    return [round(c/12.92 if c<=.04045 else ((c+.055)/1.055)**2.4, 6) for c in color]


def tex(name, **extra):
    return dict(index=name, **extra)


def material(name, color, metal, rough, *, maps=None, base=None, glow=None, steer=None, **extensions):
    m = bpy.data.materials.new(name)
    rgb = linear(color)
    m.diffuse_color = (*rgb, 1.0)
    m.metallic, m.roughness = metal, rough
    pbr = dict(baseColorFactor=[*rgb,1], metallicFactor=metal, roughnessFactor=rough)
    if base:
        pbr['baseColorTexture'] = tex(base)
    info = dict(name=name, pbrMetallicRoughness=pbr, **(maps or {}))
    if glow:
        info['emissiveFactor'] = glow
    if steer:
        info['extras'] = {'steer':steer}
    if extensions:
        info['extensions'] = {'KHR_materials_'+k:v for k,v in extensions.items()}
    DATA[name] = info
    return m


def samples():
    return [
        ("PORCELAIN",material("01 Pearl porcelain","FFF1DA",0,.285,ior=dict(ior=1.55),
            specular=dict(specularFactor=.82,specularColorFactor=[1,.97,.90]))),
        ("GOLD",material("02 Yellow gold","FFD38A",1,.215)),
        ("ROSE GOLD",material("03 Rose gold","FFA288",1,.34)),
        ("CHROME",material("04 Polished chrome","E2EBF4",1,.085)),
        ("GRAPHITE",material("05 Embossed graphite","626875",.55,.37,maps={
            'normalTexture':tex('Graphite relief',scale=.85),'occlusionTexture':tex('Graphite AO',strength=.72)})),
        ("CLEAR COAT",material("06 Vermilion lacquer","DC2425",.40,.44,
            clearcoat=dict(clearcoatFactor=1,clearcoatRoughnessFactor=.095))),
        ("VELVET",material("07 Mulberry velvet","591843",0,.87,maps={'normalTexture':tex('Loom',scale=.36)},
            sheen=dict(sheenColorFactor=[.95,.26,.76],sheenRoughnessFactor=.55))),
        ("BRUSHED",material("08 Brushed titanium","83AED9",1,.27,
            anisotropy=dict(anisotropyStrength=.94,anisotropyRotation=.33))),
        ("BACKLIGHT",material("09 Translucent jade","5FAD88",0,.47,base="Jade veins",
            diffuse_transmission=dict(diffuseTransmissionFactor=.72,
                diffuseTransmissionColorFactor=[.16,.72,.25],diffuseTransmissionTexture=tex('Jade transmission')))),
        ("PARALLAX",material("10 Honeycomb relief","FFE6AA",.23,.44,base='Honeycomb',
            maps={'normalTexture':tex('Relief normals',scale=.8)},
            steer=dict(heightTexture=tex('Relief height'),heightSource=0,parallaxScale=.015,parallaxSteps=40))),
        ("GLASS",material("11 Sea glass","F5FFFE",0,.12,
            ior=dict(ior=1.48),transmission=dict(transmissionFactor=1),
            volume=dict(thicknessFactor=1.82,thicknessTexture=tex("Glass depth"),
                        attenuationColor=[.075,.72,.66],attenuationDistance=1.18))),
        ("WAX",material("12 Apricot wax","FFAD82",0,.52,steer=dict(subsurfaceFactor=.96,
            subsurfaceColor=[1,.52,.22],subsurfaceRadius=.22))),
        ("THIN FILM",material("13 Oxide film","7E808A",.87,.245,
            iridescence=dict(iridescenceFactor=1,iridescenceIor=1.47,
                iridescenceThicknessMinimum=135,iridescenceThicknessMaximum=470,
                iridescenceThicknessTexture=tex("Oxide film")))),
        ("EMISSION",material("14 Blue dial","14253C",.67,.33,glow=[.035,.61,1],
            emissive_strength=dict(emissiveStrength=3.7),maps={'emissiveTexture':tex('Dial emission')})),
        ("CARBON",material("15 Carbon twill","8E9AAA",.74,.39,base="Twill",
            maps={'normalTexture':tex('Twill normals',scale=.58)},
            clearcoat=dict(clearcoatFactor=.88,clearcoatRoughnessFactor=.155))),
    ]


def new_object(name, mesh, mat, location, rotation=None):
    obj = bpy.data.objects.new(name,mesh)
    bpy.context.collection.objects.link(obj)
    if not mesh.materials:
        mesh.materials.append(mat)
    if mesh.materials[0] != mat:
        obj.material_slots[0].link = 'OBJECT'
        obj.material_slots[0].material = mat
    obj.location = location
    if rotation is not None:
        obj.rotation_mode = 'QUATERNION'
        obj.rotation_quaternion = rotation
    return obj


def lathe(name, profile, segments=128):
    """Turn a continuous section from north pole to south. Use separate loop
    UVs at the seam so shading normals stay smooth across the back."""
    verts, rings, faces, coords = [], [], [], []
    distances = [0.]
    for i,(r,z) in enumerate(profile):
        if i:
            distances.append(distances[-1]+math.dist(profile[i], profile[i-1]))
        ring = []
        for j in range(segments if r else 1):
            t = TAU*j/segments
            ring.append(len(verts))
            verts.append((r*math.cos(t),r*math.sin(t),z))
        rings.append(ring)
    for i,(start,end) in enumerate(zip(rings,rings[1:])):
        v0, v1 = [1-distances[k]/distances[-1] for k in (i,i+1)]
        for j in range(segments):
            a = j
            b = (j+1)%segments
            u, w = j/segments, (j+1)/segments
            if len(start)==1:
                faces.append((start[0],end[a],end[b]))
                coords.extend([((u+w)/2,v0),(u,v1),(w,v1)])
            elif len(end)==1:
                faces.append((start[a],end[0],start[b]))
                coords.extend([(u,v0),((u+w)/2,v1),(w,v0)])
            else:
                faces.append((start[a],end[a],end[b],start[b]))
                coords.extend([(u,v0),(u,v1),(w,v1),(w,v0)])
    mesh = bpy.data.meshes.new(name)
    mesh.from_pydata(verts,[],faces)
    mesh.update()
    mesh.polygons.foreach_set('use_smooth',[True]*len(faces))
    uv = mesh.uv_layers.new(name='UVMap')
    uv.data.foreach_set('uv', np.array(coords,dtype=np.float32).ravel())
    return mesh


def ball():
    # Spherical centre, recessed groove, rolled lip and a tangent return to
    # the main shell. The bezel is integral to the mesh, including on glass.
    profile = []
    for i in range(23):
        r = .621*i/22
        profile.append((r, math.sqrt(1.04**2-r*r)-.117))
    profile.extend([
        (.629,.709),(.635,.701),(.639,.693),(.641,.684),(.641,.669),
        (.642,.649),(.644,.639),(.648,.634),(.653,.632),(.661,.632),
        (.666,.634),(.670,.638),(.672,.644),(.674,.662),(.675,.677),
        (.678,.685),(.682,.690),(.688,.693),(.697,.694),(.724,.694),
        (.734,.693),(.742,.690),(.750,.685),(.757,.678),(.762,.669),
        (.765,.659),(.768,.646),(.770,.637),(.774,.629),(.780,.623),
        (.787,.616)])
    for a in np.linspace(math.radians(52.5),math.pi,75)[:-1]:
        profile.append((math.sin(a),math.cos(a)))
    profile.append((0.,-1.))
    return lathe('Recessed study sphere',profile,160)


def box(name, location, size, bevel, mat):
    key = size,bevel
    if key not in MESHES:
        bpy.ops.mesh.primitive_cube_add(size=1)
        cube = bpy.context.object
        cube.dimensions = size
        bpy.ops.object.transform_apply(location=False,rotation=False,scale=True)
        if bevel:
            mod = cube.modifiers.new('Rolled edge','BEVEL')
            mod.width = bevel
            mod.segments = 5
            mod.harden_normals = True
            bpy.ops.object.modifier_apply(modifier=mod.name)
            mod = cube.modifiers.new('Planar faces','WEIGHTED_NORMAL')
            mod.keep_sharp = True
            bpy.ops.object.modifier_apply(modifier=mod.name)
        MESHES[key] = cube.data
        cube.data.name = name
        bpy.data.objects.remove(cube,do_unlink=True)
    return new_object(name,MESHES[key],mat,location)


def lettering(text, x, y, z, mat):
    curve = bpy.data.curves.new(text,'FONT')
    curve.body = text
    curve.size = .177
    curve.space_character = 1.10
    curve.align_x, curve.align_y = 'CENTER','CENTER'
    curve.resolution_u = 5
    curve.extrude = .0015
    obj = bpy.data.objects.new(text,curve)
    bpy.context.collection.objects.link(obj)
    bpy.context.view_layer.update()
    mesh = bpy.data.meshes.new_from_object(obj.evaluated_get(bpy.context.evaluated_depsgraph_get()))
    bpy.data.objects.remove(obj,do_unlink=True)
    bpy.data.curves.remove(curve)
    # A flat UV chart also makes the nameplates usable by the source mesh loader.
    uv = mesh.uv_layers.new(name='UVMap')
    for loop in mesh.loops:
        v = mesh.vertices[loop.vertex_index].co
        uv.data[loop.index].uv = (v.x*.5+.5, v.y+.5)
    mark = new_object('Stand / '+text,mesh,mat,(x,y,z))
    mark.rotation_euler = (math.pi/2,0,0)


def build(plain=False):
    bpy.ops.wm.read_factory_settings(use_empty=True)
    MESHES.clear()
    DATA.clear()
    sphere = ball()
    foot = lathe('Turned mounting cup',[
        (0,.495),(.53,.495),(.586,.495),(.612,.494),(.625,.490),(.637,.483),
        (.646,.473),(.65,.462),(.65,.453),(.646,.444),(.637,.436),(.618,.425),
        (.605,.415),(.60,.405),(.603,.394),(.615,.386),(.647,.379),(.687,.371),
        (.706,.362),(.714,.352),(.715,.336),(.709,.322),(.699,.317),(.685,.316),(0,.316)])
    band = lathe('Inlay',[(0,.344),(.709,.344),(.716,.343),(.719,.340),
                            (.719,.328),(.716,.325),(.709,.324),(0,.324)])
    if plain:
        clay = material('Preview clay','E7AB83',0,.46)
        colors = [('CLAY',clay)]
        frame = trim = collar = ink = clay
    else:
        colors = samples()
        frame = material('Plinth - black anodized','303946',.39,.34)
        trim = material('Plinth - champagne inlay','D5AE79',.84,.32)
        collar = material('Plinth - satin titanium','8B8990',.78,.31)
        ink = material('Lettering - ivory','FCECDC',.08,.45,glow=[.44,.40,.34])
    for i,(label,mat) in enumerate(colors):
        row,col = divmod(i,5)
        x,y,z = (0,0,0) if plain else ((col-2)*2.75,(1-row)*2.9,(2-row)*2.31)
        tag = f"{i+1:02d}"
        # Angles are relative to the front of the engine view (-Y in Blender).
        yaw = math.radians(-24 if plain else (-30,21,0,-21,30)[col])
        tilt = math.radians(28 if plain else (26,31,30)[row])
        axis = Vector((math.sin(yaw)*math.cos(tilt),-math.cos(yaw)*math.cos(tilt),math.sin(tilt)))
        rotation = axis.to_track_quat('Z','Y')
        new_object(f'Ball {tag} {label}',sphere,mat,(x,y,z+1.34),rotation)
        box('Stand '+tag+' / Foundation',(x,y,z+.038),(2.13,2.13,.076),.021,frame)
        box('Stand '+tag+' / Inlay',(x,y,z+.084),(2.102,2.102,.016),.006,trim)
        box('Stand '+tag+' / Plinth',(x,y,z+.204),(2.15,2.15,.224),.026,frame)
        new_object('Stand '+tag+' / Cup',foot,collar,(x,y,z))
        new_object('Stand '+tag+' / Band',band,trim,(x,y,z))
        if not plain:
            lettering(tag+"   /   "+label,x,y-1.077,z+.205,ink)
    if plain:
        return

    # A continuous dark set keeps the environment visible in reflections only.
    stage = material('Studio - charcoal','292F39',.04,.72)
    wall = material('Studio - marine slate','232A38',0,.92)
    accent = material('Studio - satin graphite','444F5B',.45,.49)
    box('Studio / Floor',(0,0,-.12),(19,11,.24),.05,stage)
    box('Studio / Backdrop',(0,5.33,4.6),(19,.32,9.2),.06,wall)
    for i in range(2):
        h = 2.31*(i+1)
        front = -1.45+i*2.90
        depth = 5.17-front
        box(f'Studio / Tier {i+1}',(0,front+depth/2,h-1.155),(19,depth,2.31),.044,stage)
        box(f'Studio / Edge {i+1}',(0,front-.001,h-.075),(18.9,.006,.023),.002,accent)
    # Refraction needs a visible background. A fluted panel fits behind glass.
    frost = material('Studio - frosted strips','CBC0A6',.12,.39,glow=[.15,.092,.065])
    for k in range(-5,6):
        # A circular silhouette keeps the strips inside the glass in the main view.
        height = 2*math.sqrt(.91**2-(.154*k)**2)
        box(f'Studio / Flute {k+6:02d}',(-5.72+.154*k,-1.476,1.045),
            (.079,.05,height),.015,trim if k%3==0 else frost)


def order_glass(doc, binary):
    """Steer's transparent pass draws both sides without depth writes. Keep a
    closed sphere, but submit the far side first for the studio's front views.
    All balls share Blender's vertex streams. Only glass gets a new index list.
    """
    glass = next((n for n in doc['nodes'] if n['name']=='Ball 11 GLASS'), None)
    if glass is None:
        return
    prim = doc['meshes'][glass['mesh']]['primitives'][0]
    def read(index):
        acc = doc['accessors'][index]
        view = doc['bufferViews'][acc['bufferView']]
        dtype = np.dtype({5123:'<u2',5125:'<u4',5126:'<f4'}[acc['componentType']])
        width = 3 if acc['type']=='VEC3' else 1
        offset = view.get('byteOffset',0) + acc.get('byteOffset',0)
        stride = view.get('byteStride',dtype.itemsize*width)
        return np.ndarray((acc['count'],width),dtype,binary,offset,(stride,dtype.itemsize)).copy()
    points = read(prim['attributes']['POSITION'])
    faces = read(prim['indices']).reshape(-1,3)
    x,y,z,w = glass['rotation']
    eye = Vector((0,8.67676,37.58260)) - Vector(glass['translation'])
    to_eye = Quaternion((w,x,y,z)).inverted() @ eye.normalized()
    depth = points @ np.asarray(to_eye)
    order = np.argsort(depth[faces].mean(axis=1),kind='stable')
    payload = faces[order].tobytes()
    acc = dict(doc['accessors'][prim['indices']],bufferView=len(doc['bufferViews']),byteOffset=0)
    doc['bufferViews'].append(dict(buffer=0,byteOffset=len(binary),byteLength=len(payload),target=34963))
    prim['indices'] = len(doc['accessors'])
    doc['accessors'].append(acc)
    binary.extend(payload)
    binary.extend(b'\0'*(-len(binary)%4))


def glb(file):
    """Use Blender's glTF writer for geometry, then attach Steer material data
    directly so optional KHR inputs and the custom height map round-trip."""
    path = WORK / 'geometry.glb'
    bpy.ops.export_scene.gltf(filepath=str(path),export_format='GLB',export_yup=True,
        export_cameras=False,export_lights=False,export_materials='EXPORT',
        export_normals=True,export_texcoords=True,export_animations=False,
        export_skins=False,export_morph=False,export_apply=False,export_tangents=True)
    raw = path.read_bytes()
    n = struct.unpack_from('<I',raw,12)[0]
    doc = json.loads(raw[20:20+n])
    binary = bytearray(raw[28+n:])
    order_glass(doc,binary)
    images = {}
    def resolve(obj):
        if not isinstance(obj,dict):
            return obj
        key = obj.get('index')
        if isinstance(key,str):
            if key not in images:
                img = IMAGES[key]
                idx = len(images)
                images[key] = idx
                doc.setdefault('images',[]).append(dict(name=key,mimeType='image/png',
                    bufferView=len(doc['bufferViews'])))
                doc.setdefault('textures',[]).append(dict(source=idx))
                doc['bufferViews'].append(dict(buffer=0, byteOffset=len(binary),byteLength=len(img)))
                binary.extend(img)
                binary.extend(b'\0'*(-len(binary)%4))
            return {**obj,'index':images[key]}
        return {k:resolve(v) for k,v in obj.items()}

    doc['materials'] = [resolve(DATA[m['name']]) for m in doc['materials']]
    used = sorted({k for m in doc['materials'] for k in m.get('extensions',{})})
    if used:
        doc['extensionsUsed'] = used
    else:
        doc.pop('extensionsUsed',None)
    doc['asset']['generator'] += ' / Steer PBR Studio'
    doc['buffers'][0]['byteLength'] = len(binary)
    data = bytearray(json.dumps(doc,separators=(',',':'),ensure_ascii=False).encode())
    data.extend(b' '*(-len(data)%4))
    blob = (struct.pack('<4sIII4s',b'glTF',2,28+len(data)+len(binary),len(data),b'JSON') +
            data + struct.pack('<I4s',len(binary),b'BIN\0') + binary)
    assert len(blob) == struct.unpack_from('<I',blob,8)[0]
    assert set(DATA)=={m['name'] for m in doc['materials']}
    (OUT/file).write_bytes(blob)
    print(file, 'nodes', len(doc['nodes']), 'meshes',len(doc['meshes']),
          'materials',len(doc['materials']),'textures',len(images),'bytes',len(blob))


if __name__ == "__main__":
    build(plain=True)
    glb("MaterialBall.glb")
    textures()
    build()
    glb("PBRStudio.glb")
