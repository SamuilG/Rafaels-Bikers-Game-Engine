"""Assemble the exported GLBs into an editable 60 Hz Blender 4.5 rally study."""
from pathlib import Path
import json
import sys
import math

import bpy
import numpy as np
from mathutils import Matrix, Vector, Quaternion

ROOT = Path(__file__).resolve().parents[2]
PROJECT = ROOT / "Projects/Badminton"
PACKAGE = PROJECT / "Badminton.steer"
TEMP = ROOT / "Intermediate/Badminton"
TEMP.mkdir(parents=True, exist_ok=True)
ARGS = sys.argv[sys.argv.index('--')+1:] if '--' in sys.argv else []
DRAFT = 'draft' in ARGS
PREVIEWS = TEMP if DRAFT else PROJECT / 'Previews'
PREVIEWS.mkdir(parents=True, exist_ok=True)
bpy.ops.wm.read_factory_settings(use_empty=True)
scene = bpy.context.scene
scene.name = "Badminton | forehand exchange"
scene.render.fps = 60
scene.frame_start, scene.frame_end = 0, 95
scene.world = bpy.data.worlds.new('Slate')
scene.world.color = (.024, .037, .066)
scene.render.engine = 'CYCLES'
scene.render.resolution_x, scene.render.resolution_y = 2160, 1350
scene.render.resolution_percentage = 55 if DRAFT else 100
scene.render.image_settings.file_format = 'PNG'
scene.render.image_settings.color_mode = 'RGB'
scene.cycles.samples = 8 if DRAFT else 48
scene.cycles.max_bounces = 5
scene.cycles.use_denoising = True
scene.cycles.adaptive_threshold = .017
scene.view_settings.view_transform = 'AgX'
scene.view_settings.look = 'AgX - Medium High Contrast'
scene.view_settings.exposure = -1.48
assets, rigs = {}, {}
basis = Matrix.Rotation(math.pi/2, 4, 'X')


def group(name):
    result = bpy.data.collections.new(name)
    scene.collection.children.link(result)
    return result


def install(model):
    name = model['id']
    pack = group(name)
    mount = bpy.data.objects.new(name+' | origin', None)
    mount.empty_display_size = .08
    pack.objects.link(mount)
    entries = model['transform']
    m = Matrix([entries[i:i+4] for i in range(0,16,4)]).transposed()
    mount.matrix_world = basis @ m @ basis.inverted()
    assets[name] = mount
    existing = set(scene.objects)
    bpy.ops.import_scene.gltf(filepath=str(PACKAGE / model['asset']), import_pack_images=True,
                              disable_bone_shape=True)
    for ob in set(scene.objects)-existing:
        for old in list(ob.users_collection):
            old.objects.unlink(ob)
        pack.objects.link(ob)
        if not ob.parent:
            ob.parent = mount
        if ob.type == 'ARMATURE':
            rigs[name] = ob
            ob.name = name+' | rig'
            ob.show_in_front = True
            ob.data.display_type = 'STICK'
            anim = ob.animation_data
            swing = next(t.strips[0].action for t in anim.nla_tracks if t.name.startswith('Forehand'))
            ready = next(t.strips[0].action for t in anim.nla_tracks if t.name.startswith('Ready'))
            # The runtime indexes GLB clips, while Blender names NLA tracks.
            animator = model['animator']
            states = {s['animIndex']:s['name'] for s in animator['states']}
            contacts = {states[e['animIndex']]:round(scene.render.fps*e['time'])
                        for e in animator['events'] if e['name']=='RacketContact'}
            for track in anim.nla_tracks:
                action = track.strips[0].action
                if track.name in contacts:
                    action.pose_markers.new('RacketContact').frame = contacts[track.name]
                action.name = name+' | '+track.name
                action.use_fake_user = True
                track.mute = True
            anim.action = None
            loop = anim.nla_tracks.new()
            loop.name = 'Exchange'
            for f in ([0, 96] if name=='Player_A' else [-48, 48]):
                strip = loop.strips.new('Forehand', f, swing)
                strip.extrapolation = 'HOLD'
                # Small rebound between strokes instead of a held end frame.
                if f+72 < 96:
                    reset = loop.strips.new('Recover', f+72, ready)
                    reset.action_frame_end = 48
                    reset.scale = .5


def flight(a, b):
    """Find a launch velocity for two socket contacts 48 frames apart.
    A simple quadratic drag model for the study, not an engine simulation.
    """
    step = 1/240.
    gravity = np.array([0.,0.,-9.81])
    def integrate(velocity):
        p, v = np.array(a), velocity.copy()
        poses = [(Vector(p), Vector(v))]
        for i in range(192):
            half = v+.5*step*(gravity-.19*np.linalg.norm(v)*v)
            p += step*half
            v += step*(gravity-.19*np.linalg.norm(half)*half)
            if i%4 == 3:
                poses.append((Vector(p), Vector(v)))
        return poses
    guess = 2.*(np.array(b)-np.array(a))-.53*gravity
    for _ in range(5):
        end = np.array(integrate(guess)[-1][0])
        residual = np.array(b)-end
        if np.linalg.norm(residual)<1e-5:
            break
        jacobian = np.stack([(np.array(integrate(guess+d)[-1][0])-end)/.01
                             for d in np.eye(3)*.01], axis=1)
        guess += np.linalg.solve(jacobian, residual)
    poses = integrate(guess)
    assert (poses[-1][0]-b).length < .0001
    assert min(p.z for p,v in poses if abs(p.y)<.24) > 1.60
    return poses


def rally():
    contacts = []
    for name, f in (('Player_A',30),('Player_B',78)):
        scene.frame_set(f)
        scene.timeline_markers.new(name+' | RacketContact', frame=f)
        # Read the actual string-bed center from the evaluated skin.
        arm = rigs[name]
        mesh = next(o for o in arm.children if o.type=='MESH')
        evaluated = mesh.evaluated_get(bpy.context.evaluated_depsgraph_get())
        geo = evaluated.data
        strings = {p.material_index for p in geo.polygons if 'string' in
                   mesh.material_slots[p.material_index].material.name.lower()}
        if not strings:
            raise ValueError(list(s.material.name for s in mesh.material_slots))
        ids = {v for p in geo.polygons if p.material_index in strings for v in p.vertices}
        coords = np.array([evaluated.matrix_world @ geo.vertices[i].co for i in ids])
        center = Vector(coords.mean(axis=0))
        normal = Vector(np.linalg.svd(coords-coords.mean(axis=0), full_matrices=False)[2][-1])
        normal *= -1 if normal.y*center.y>0 else 1
        contacts.append(center+.013*normal)
        print('Racket contact:', f, center, normal)
    moves = flight(*contacts)[:-1] + flight(*contacts[::-1])[:-1]
    shuttle = assets['Shuttle']
    shuttle.rotation_mode = 'QUATERNION'
    last = None
    for f in range(97):
        i = (f-30)%96
        p, v = moves[i]
        shuttle.location = p
        q = (-v).to_track_quat('Z','Y')
        # Turn over during the first 50 ms following a strike.
        if i%48<3:
            previous = (-moves[i-i%48-1][1]).to_track_quat('Z','Y')
            q = previous.slerp(q, (i%48)/3.)
        q @= Quaternion((0,0,1), 8*math.pi*f/96)
        if last and last.dot(q)<0:
            q.negate()
        last = q
        shuttle.rotation_quaternion = q
        shuttle.keyframe_insert(data_path='location', frame=f)
        shuttle.keyframe_insert(data_path='rotation_quaternion', frame=f)


for record in json.loads((PACKAGE/'Scenes/Main.scene.json').read_text())['models']:
    install(record)
# glTF's textured base color lives in the multiply node. Use its tint in
# Solid mode too, so the markings remain visible during fast playback.
for mat in bpy.data.materials:
    if mat.use_nodes:
        for node in mat.node_tree.nodes:
            if node.type == 'MIX' and node.data_type == 'RGBA' and node.blend_type == 'MULTIPLY':
                mat.diffuse_color = node.inputs[7].default_value
rally()
studio = group('Studio | cameras and light')


def aim(data, pos, target):
    ob = bpy.data.objects.new(data.name, data)
    studio.objects.link(ob)
    ob.location = pos
    ob.rotation_euler = (Vector(target)-ob.location).to_track_quat('-Z','Y').to_euler()
    return ob


def panel(name, pos, target, size, watts, tint):
    lamp = bpy.data.lights.new(name, 'AREA')
    lamp.shape = 'RECTANGLE'
    lamp.size, lamp.size_y = size
    lamp.energy, lamp.color = watts, tint
    return aim(lamp, pos, target)


panel('Court left',(-3.6,1,6.8),(-1,0,.5),(1.05,7.5),1340,(1,.94,.84))
panel('Court right',(3.3,-1,7.3),(1,0,.5),(.9,7.5),1150,(.77,.90,1))
panel('Bounce',(1,-6,4.8),(0,-1,1),(4.5,4),440,(.86,.94,1))
panel('Kicker',(-2,7,4.4),(0,2,0),(5,.68),990,(.79,.90,1))
panel('Strip',(-5,-3,3.8),(-.5,-1,1),(2.1,.46),570,(1,.96,.89))
panel('Reflection',(5.2,-3.8,3.4),(3,0,1.4),(.48,2.1),190,(1,.93,.86))


def camera(name, pos, target, mm, stop=None):
    lens = bpy.data.cameras.new(name)
    lens.lens = mm
    lens.clip_start = .004
    if stop:
        lens.dof.use_dof = True
        lens.dof.aperture_fstop = stop
        lens.dof.focus_distance = (Vector(pos)-Vector(target)).length
    return aim(lens, pos, target)


wide = camera('Court', (12.6,-9,12.6), (.34,-.86,-1.60), 28.2)
play = camera('Rally', (8.85,-4.3,4.08), (.1,-.06,.73), 37)
net = camera('Net', (3.83,-.91,2.135), (2.946,0,1.31), 48, 7.1)
hem = camera('Weave', (-2.822,-.224,1.583),(-3.009,0,1.507),59, 19)
floor = camera('PVC', (2.29,-2.41,.145), (2.471,-2.07,.017),68,15)
scene.camera = play
scene.frame_set(24)
bpy.context.preferences.filepaths.save_version = 0
bpy.ops.object.select_all(action='DESELECT')
for area in bpy.context.screen.areas:
    if area.type == 'VIEW_3D':
        sp = area.spaces.active
        sp.overlay.show_overlays = False
        sp.region_3d.view_perspective = 'CAMERA'
        sp.shading.background_type = 'WORLD'
        sp.shading.color_type = 'MATERIAL'
        sp.shading.studio_light = 'paint.sl'
        sp.shading.show_cavity = True
scene.render.filepath = '//../Previews/'
if not DRAFT and 'frames' not in ARGS:
    (PROJECT/'Source').mkdir(exist_ok=True)
    bpy.ops.wm.save_as_mainfile(filepath=str(PROJECT/'Source/Rally.blend'), compress=True)
prefs = bpy.context.preferences.addons['cycles'].preferences
try:
    prefs.compute_device_type = 'OPTIX'
    prefs.refresh_devices()
    if any(d.type=='OPTIX' for d in prefs.devices):
        for d in prefs.devices:
            d.use = d.type=='OPTIX'
        scene.cycles.device = 'GPU'
except (RuntimeError, TypeError):
    pass


def shoot(cam, f):
    scene.frame_set(f)
    scene.camera = cam
    scene.render.filepath = str(PREVIEWS / (cam.name+'.png'))
    bpy.ops.render.render(write_still=True)


if 'frames' in ARGS:
    scene.render.resolution_percentage = 100
    scene.render.resolution_x, scene.render.resolution_y = 1600, 1000
    scene.render.filepath = str(TEMP / 'loop' / 'frame_')
    scene.render.use_persistent_data = True
    scene.cycles.samples = 12
    bpy.ops.render.render(animation=True)
elif 'save-only' not in ARGS:
    shoot(play, 24)
    shoot(wide, 34)
if not {'save-only', 'frames', 'rally-only'}.intersection(ARGS):
    for name in rigs:
        bpy.data.collections[name].hide_render = True
    shoot(net, 24)
    shoot(hem, 30)
    # Still life for a centimetre-scale inspection of the ground.
    rest = assets['Shuttle']
    rest.animation_data_clear()
    rest.location = (2.448,-2.09,.013)
    # Tilt until the feather tips touch the vinyl with the cork still grounded.
    vertices = [v.co for v in rest.children[0].data.vertices if v.co.z>.050]
    lo, hi = 0., .5
    for _ in range(16):
        slope = (lo+hi)*.5
        q = Vector((.94,.1,slope)).to_track_quat('Z','Y')
        if min((q @ p).z for p in vertices)<-.013:
            lo = slope
        else:
            hi = slope
    rest.rotation_quaternion = q
    shoot(floor, 0)
