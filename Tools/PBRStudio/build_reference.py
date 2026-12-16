"""Create a linked three-angle Blender study from the original quad mesh."""
from pathlib import Path
import sys
import math
import bpy
from mathutils import Vector

sys.path.insert(0,str(Path(__file__).resolve().parent))
sys.dont_write_bytecode = True
from build_models import ROOT, build, linear

DIRECTORY = ROOT/'Projects/PBRStudio'
(DIRECTORY/'Source').mkdir(parents=True,exist_ok=True)
build(plain=True)
scene = bpy.context.scene
scene.name = 'Material ball - linked studies'
bpy.context.preferences.filepaths.save_version = 0
clay = bpy.data.materials['Preview clay']
clay.use_nodes = True
bsdf = clay.node_tree.nodes.get("Principled BSDF")
bsdf.inputs['Base Color'].default_value = (*linear('E7AB83'),1)
bsdf.inputs['Roughness'].default_value = .46

# All three studies use the same editable mesh and shader nodes.
masters = list(scene.objects)
for side,yaw in ((-1,-32),(1,32),(0,0)):
    assembly = bpy.data.collections.new(('Middle','Right','Left')[side])
    scene.collection.children.link(assembly)
    for obj in masters:
        copy = obj if side==0 else obj.copy()
        if not side:
            for collection in list(obj.users_collection):
                collection.objects.unlink(copy)
        assembly.objects.link(copy)
        copy.location.x = side*2.74
        if copy.name.startswith('Ball'):
            angle, tilt = math.radians(yaw),math.radians(20)
            axis=Vector((math.sin(angle)*math.cos(tilt),-math.cos(angle)*math.cos(tilt),math.sin(tilt)))
            copy.rotation_quaternion = axis.to_track_quat('Z','Y')
        else:
            copy.rotation_euler.z = math.radians(yaw)
rig = bpy.data.collections.new('Photo studio')
scene.collection.children.link(rig)


def aim(name, data, pos, target):
    obj = bpy.data.objects.new(name,data)
    rig.objects.link(obj)
    obj.location = pos
    obj.rotation_euler = (Vector(target)-obj.location).to_track_quat('-Z','Y').to_euler()
    return obj


def softbox(name, pos, size, watts, color):
    lamp = bpy.data.lights.new(name,'AREA')
    lamp.shape='DISK'
    lamp.size=size
    lamp.energy=watts
    lamp.color=color
    aim(name,lamp,pos,(0,0,.96))


softbox('Key',(-4.1,-4.4,6.8),5.2,790,(1,.89,.78))
softbox('Fill',(4.3,-3.6,3.1),4,320,(.85,.90,1))
softbox('Rim',(1,2.3,5.5),3.8,580,(1,.79,.64))
camera = aim('Camera',bpy.data.cameras.new('Long lens'),(0,-22.4,5.25),(0,0,1.11))
camera.data.lens=88
scene.camera = camera
scene.world = bpy.data.worlds.new('Environment')
scene.world.color=(.092,.103,.13)
# Curved sweep with no visible seam at the horizon.
profile = [(-14,0)] + [(2+3*math.sin(t/32*math.pi/2),3*(1-math.cos(t/32*math.pi/2))) for t in range(33)] + [(5,15)]
mesh = bpy.data.meshes.new('Seamless backdrop')
mesh.from_pydata([(x,y,z) for y,z in profile for x in (-24,24)],[],
    [(j,j+1,j+3,j+2) for j in range(0,2*len(profile)-2,2)])
mesh.polygons.foreach_set('use_smooth',[True]*len(mesh.polygons))
dark = bpy.data.materials.new('Graphite sweep')
dark.use_nodes = True
node = dark.node_tree.nodes.get('Principled BSDF')
node.inputs['Base Color'].default_value=(.024,.025,.027,1)
node.inputs['Roughness'].default_value=.79
mesh.materials.append(dark)
rig.objects.link(bpy.data.objects.new('Backdrop',mesh))
scene.render.engine='CYCLES'
scene.render.resolution_x=1800
scene.render.resolution_y=840
scene.render.resolution_percentage=100
scene.render.image_settings.file_format='PNG'
scene.render.image_settings.color_mode='RGB'
scene.render.filepath='//../MaterialBall.png'
scene.cycles.samples=32
scene.cycles.use_denoising=True
scene.cycles.max_bounces=5
scene.view_settings.view_transform='AgX'
for area in bpy.context.screen.areas:
    if area.type=='VIEW_3D':
        area.spaces.active.overlay.show_overlays=False
        area.spaces.active.region_3d.view_perspective='CAMERA'
        area.spaces.active.shading.color_type='MATERIAL'
bpy.ops.object.select_all(action='DESELECT')
ball=bpy.data.objects['Ball 01 CLAY']
ball.select_set(True)
bpy.context.view_layer.objects.active=ball
bpy.ops.wm.save_as_mainfile(filepath=str(DIRECTORY/'Source/MaterialBall.blend'),compress=True)
# Render with the available local GPU, leaving the portable file on CPU.
prefs = bpy.context.preferences.addons['cycles'].preferences
try:
    prefs.compute_device_type='OPTIX'
    prefs.refresh_devices()
    devices=[d for d in prefs.devices if d.type=='OPTIX']
    if devices:
        for d in devices:
            d.use=True
        scene.cycles.device='GPU'
except (RuntimeError,TypeError):
    pass
bpy.ops.render.render(write_still=True)
