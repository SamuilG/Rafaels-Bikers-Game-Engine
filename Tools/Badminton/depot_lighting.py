"""Cycles counterpart to the in-game depot. Coordinates here are Blender Z-up."""
from math import radians
from mathutils import Vector
import bpy


def light_depot(scene,studio):
    def place(data,eye,aim):
        ob = bpy.data.objects.new(data.name,data)
        studio.objects.link(ob)
        ob.location = eye
        ob.rotation_euler = (Vector(aim)-ob.location).to_track_quat('-Z','Y').to_euler()
        return ob

    def area(name,eye,aim,w,h,power,color):
        lamp = bpy.data.lights.new(name,'AREA')
        lamp.shape = 'RECTANGLE'
        lamp.size,lamp.size_y = w,h
        lamp.energy,lamp.color = power,color
        return place(lamp,eye,aim)

    scene.world.color = (.27,.34,.43)
    scene.view_settings.exposure = -.55
    scene.view_settings.look = 'AgX - High Contrast'
    scene.cycles.max_bounces = 6
    scene.cycles.volume_bounces = 0
    scene.cycles.sample_clamp_indirect = 7
    sun = bpy.data.lights.new('October | West','SUN')
    sun.energy = 29
    sun.angle = radians(.68)
    sun.color = (1,.686,.361)
    place(sun,(-10,4.8,6.5),(0,0,0))
    for j in range(8):
        y = 12.05-j*3.9
        area('Window %02d'%(j+1),(-8.63,y,5.46),(-.4,y-1.1,1.2),3.22,4.22,
             290,(1,.851,.662))
    for y in (11.36,4.25,-2.79,-9.36,-15.1):
        for x in (-4.74,4.74):
            z = 5.93 if y>-9 else 7.09
            panel = area('Porcelain shade',(x,y,z),(x,y,.1),.75,.75,102,(1,.696,.436))
            panel.data.shape = 'DISK'
            panel.data.spread = radians(126)
    area('Roof bounce',(2.7,-.6,7.93),(.35,2.3,.9),7,11,530,(.67,.79,1.))
    area('Door bounce',(1.,8.1,6.14),(1,13.1,1.95),6,2.1,285,(1,.83,.68))
    area('Specular strip',(-6.85,9.58,4.35),(-4.8,11.3,2.2),1.42,3.55,328,(1,.74,.49))
    for name,energy in (('outside',5.4),('lamp',12.1),('glow',2.0)):
        material = bpy.data.materials.get(name)
        if material and material.use_nodes:
            node = next(n for n in material.node_tree.nodes if n.type=='BSDF_PRINCIPLED')
            node.inputs['Emission Strength'].default_value = energy
            material.cycles.emission_sampling = 'NONE'

    # Air is restricted to the building. The yard stays clear behind the glass.
    bpy.ops.mesh.primitive_cube_add(location=(0,-1.6,4.27))
    air = bpy.context.object
    air.name = 'Suspended dust'
    air.dimensions = (16.68,31.1,8.61)
    air.display_type = 'WIRE'
    for c in list(air.users_collection):
        c.objects.unlink(air)
    studio.objects.link(air)
    mat = bpy.data.materials.new('Raking light | haze')
    mat.use_nodes = True
    nodes = mat.node_tree
    nodes.nodes.clear()
    scatter = nodes.nodes.new('ShaderNodeVolumeScatter')
    scatter.inputs['Density'].default_value = .004
    scatter.inputs['Color'].default_value = (.95,.86,.72,1)
    scatter.inputs['Anisotropy'].default_value = .54
    output = nodes.nodes.new('ShaderNodeOutputMaterial')
    nodes.links.new(scatter.outputs[0],output.inputs['Volume'])
    air.data.materials.append(mat)


def views():
    for name,eye,target,mm in (
        ('Rally',(2.05,-8.14,2.13),(-.60,1.64,1.84),21.3),
        ('Court',(3.38,-14.42,3.55),(-.63,.68,1.40),24.5),
        ('Service',(1.54,4.24,1.50),(-4.69,11.55,2.22),40),
        ('Sideline',(-2.02,-3.65,1.42),(-6.56,2.1,1.47),35),
        ('Receive',(.9,-5.68,1.79),(-.33,2.25,1.52),24)):
        if name not in bpy.data.objects:
            c = bpy.data.objects.new(name,bpy.data.cameras.new(name))
            bpy.data.collections['Studio | cameras and light'].objects.link(c)
        c = bpy.data.objects[name]
        c.location = eye
        c.rotation_euler = (Vector(target)-c.location).to_track_quat('-Z','Y').to_euler()
        c.data.lens = mm
        c.data.clip_end = 150
