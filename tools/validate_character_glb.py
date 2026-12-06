"""Headless (blender -b, no window) load + sanity render of a character GLB with the cutscene camera:\n  blender -b --factory-startup -P tools/validate_character_glb.py -- <glb> <out_prefix>"""
import bpy, sys, math, json, struct
from mathutils import Vector
glb, pre = sys.argv[sys.argv.index("--")+1:][:2]
bpy.ops.wm.read_factory_settings(use_empty=True)
bpy.ops.import_scene.gltf(filepath=glb)
arm=[o for o in bpy.data.objects if o.type=='ARMATURE'][0]
meshes=[o for o in bpy.data.objects if o.type=='MESH']
act=bpy.data.actions[0]
print("VALID bones",len(arm.data.bones),"meshes",len(meshes),"anim",act.name,tuple(act.frame_range))
bpy.context.scene.frame_set(1); bpy.context.view_layer.update()
dg=bpy.context.evaluated_depsgraph_get()
lo=Vector((1e9,)*3); hi=Vector((-1e9,)*3); bad=0
for o in meshes:
    e=o.evaluated_get(dg); me=e.to_mesh()
    for v in me.vertices:
        w=e.matrix_world@v.co
        if not all(math.isfinite(c) for c in w): bad+=1
        for i in range(3): lo[i]=min(lo[i],w[i]); hi[i]=max(hi[i],w[i])
    e.to_mesh_clear()
    print("  mesh",o.name,len(o.data.vertices),"shapekeys",len(o.data.shape_keys.key_blocks)-1 if o.data.shape_keys else 0, "mats",[m.name for m in o.data.materials if m])
print("VALID bbox lo",tuple(round(x,3) for x in lo),"hi",tuple(round(x,3) for x in hi),"nonfinite",bad)
sc=bpy.context.scene; sc.render.engine='BLENDER_WORKBENCH'; sc.display.shading.light='STUDIO'; sc.display.shading.color_type='TEXTURE'
sc.render.resolution_x=700; sc.render.resolution_y=700
cam=bpy.data.objects.new("c",bpy.data.cameras.new("c")); sc.collection.objects.link(cam); sc.camera=cam
def shot(name, target, dist, el=8, az=-25, ortho=None):
    a=math.radians(az); e=math.radians(el)
    cam.location=target+Vector((math.sin(a)*math.cos(e),-math.cos(a)*math.cos(e),math.sin(e)))*dist
    d=target-cam.location; cam.rotation_euler=d.to_track_quat('-Z','Y').to_euler()
    cam.data.lens=60; sc.render.filepath=pre+"_"+name+".png"; bpy.ops.render.render(write_still=True)
head=Vector((0,0,0))
hb=arm.matrix_world@arm.pose.bones['head'].head
print("headpos",tuple(hb))
shot("body", Vector(((lo.x+hi.x)/2,(lo.y+hi.y)/2,(lo.z+hi.z)/2)), (hi.z-lo.z)*1.6, el=4)
shot("head", hb+Vector((0,0,0.05)), 0.9, el=5, az=-30)

# the game's TalkingCharacter::camera() (raylib Y-up -> Blender Z-up: (x,y,z)->(x,-z,y)); glTF import already maps +Z-facing to -Y
def gcam(p): return Vector((p[0],-p[2],p[1]))
cam.location=gcam((-0.36,1.91,1.50)); tgt=gcam((0,1.705,0.03))
cam.rotation_euler=(tgt-cam.location).to_track_quat('-Z','Y').to_euler()
cam.data.lens_unit='FOV'; cam.data.sensor_fit='VERTICAL'; cam.data.angle=math.radians(25.5)
sc.render.resolution_x=600; sc.render.resolution_y=800; sc.render.filepath=pre+"_gamecam2.png"; bpy.ops.render.render(write_still=True)


