"""t400: export an MPFB character (.blend) as the game's talking-character GLB (tools/export_talking_character.py).

Run headless on a COPY of the character file; it never saves over its input:
  blender --background <work>/copy.blend --python tools/export_talking_character.py -- \
      --work <work dir> --orig <dir of the original .blend> --ref <copy of a .blend with the "Idle" action> --out <work>/stacy.glb
What it does: appends the Idle action (same MPFB rig), moves the basemesh's 15 viseme shape keys onto the visible
proxy body (Surface Deform), keeps the Armature modifier only, bakes the procedural eye shader to a texture, flattens
MPFB node-group materials to Principled + diffuse, splits the cornea shells off the eyes, exports <out> and a
<out>_tablet.glb with textures capped at 1024 px. TalkingCharacter (talking_character.cpp) plays the result.
"""
import bpy, bmesh, os, sys, argparse
from mathutils import Vector
ap=argparse.ArgumentParser(); ap.add_argument("--work", required=True); ap.add_argument("--orig", required=True)
ap.add_argument("--ref", required=True); ap.add_argument("--out", required=True)
a=ap.parse_args(sys.argv[sys.argv.index("--")+1:] if "--" in sys.argv else [])
W=os.path.abspath(a.work); ORIG=os.path.abspath(a.orig); REF=os.path.abspath(a.ref); OUT=os.path.abspath(a.out)
VIS=['viseme_sil','viseme_PP','viseme_FF','viseme_TH','viseme_DD','viseme_kk','viseme_CH','viseme_SS','viseme_nn','viseme_RR','viseme_aa','viseme_E','viseme_I','viseme_O','viseme_U']
assert os.path.abspath(bpy.data.filepath).startswith(W + os.sep), "open a copy inside --work, never the original file"
# 1) fix relative image paths (copy lives one folder deeper than the original)
for im in bpy.data.images:
    if im.filepath.startswith("//"):
        im.filepath=os.path.normpath(os.path.join(ORIG, im.filepath[2:].replace("\\","/")))
    if im.source=='FILE':
        try: im.reload()
        except Exception as e: pass
    print("IMG", im.name, tuple(im.size), os.path.exists(bpy.path.abspath(im.filepath)) if im.filepath else None)
rig=bpy.data.objects["Character.rig"]
# 2) Idle action from Ryan's earlier rig (same 163 bone names)
with bpy.data.libraries.load(REF, link=False) as (src,dst): dst.actions=["Idle"]
idle=bpy.data.actions["Idle"]
if not rig.animation_data: rig.animation_data_create()
rig.animation_data.action=idle
try:
    if idle.slots: rig.animation_data.action_slot=idle.slots[0]
except Exception as e: print("slot", e)
print("IDLE", idle.name, tuple(idle.frame_range))
base=bpy.data.objects["Character"]; prox=bpy.data.objects["female_generic"]
# 3) transfer visemes basemesh -> proxy via Surface Deform on a helper-free temp copy
tmp=base.copy(); tmp.data=base.data.copy(); tmp.name="TMP_basemesh"; bpy.context.scene.collection.objects.link(tmp)
for m in list(tmp.modifiers): tmp.modifiers.remove(m)
gi=tmp.vertex_groups["body"].index
bm=bmesh.new(); bm.from_mesh(tmp.data); dl=bm.verts.layers.deform.active
kill=[v for v in bm.verts if not (dl and gi in v[dl] and v[dl][gi]>0)]
bmesh.ops.delete(bm, geom=kill, context='VERTS'); bm.to_mesh(tmp.data); bm.free()
print("TMP verts", len(tmp.data.vertices))
saved=[(m, m.show_viewport) for m in prox.modifiers]
for m,_ in saved: m.show_viewport=False
sd=prox.modifiers.new("SD_tmp",'SURFACE_DEFORM'); sd.target=tmp
bpy.ops.object.select_all(action='DESELECT'); prox.select_set(True); bpy.context.view_layer.objects.active=prox
with bpy.context.temp_override(object=prox, active_object=prox):
    bpy.ops.object.surfacedeform_bind(modifier="SD_tmp")
print("SD bound", sd.is_bound)
kb=tmp.data.shape_keys.key_blocks
def evalco():
    for k in kb: pass
    bpy.context.view_layer.update(); dg=bpy.context.evaluated_depsgraph_get()
    e=prox.evaluated_get(dg); me=e.to_mesh(); co=[v.co.copy() for v in me.vertices]; e.to_mesh_clear(); return co
for k in kb: k.value=0.0
c0=evalco(); orig=[v.co.copy() for v in prox.data.vertices]
assert len(c0)==len(orig)
if not prox.data.shape_keys: prox.shape_key_add(name="Basis", from_mix=False)
for name in VIS:
    for k in kb: k.value=0.0
    kb[name].value=1.0
    ck=evalco(); key=prox.shape_key_add(name=name, from_mix=False); n=0; mx=0
    for i,(a,b) in enumerate(zip(ck,c0)):
        d=a-b
        if d.length>2e-5: key.data[i].co=orig[i]+d; n+=1; mx=max(mx,d.length)
    print("VIS", name, "moved", n, "max", round(mx,4))
for k in kb: k.value=0.0
prox.modifiers.remove(sd)
for m,v in saved: m.show_viewport=v
bpy.data.objects.remove(tmp, do_unlink=True); bpy.data.objects.remove(base, do_unlink=True)
# 4) game-ready modifiers: keep Armature only; masks -> delete the hidden verts (Ryan's own masks)
for o in [o for o in bpy.data.objects if o.type=='MESH']:
    for m in list(o.modifiers):
        if m.type=='MASK':
            g=o.vertex_groups.get(m.vertex_group)
            if g:
                bm=bmesh.new(); bm.from_mesh(o.data); dl=bm.verts.layers.deform.active
                sel=[v for v in bm.verts if dl and g.index in v[dl] and v[dl][g.index]>0]
                if not m.invert_vertex_group: sel=[v for v in bm.verts if v not in set(sel)]
                bmesh.ops.delete(bm, geom=sel, context='VERTS'); bm.to_mesh(o.data); bm.free(); print("MASKDEL", o.name, m.name, len(sel))
            o.modifiers.remove(m)
        elif m.type!='ARMATURE': o.modifiers.remove(m)
# 4b) bake the procedural MPFB eye shader to a texture (glTF cannot carry node groups)
eye=bpy.data.objects["Character.high-poly"]; ema=eye.data.materials[0]
eimg=bpy.data.images.new("eye_diffuse", 1024, 1024); eimg.filepath_raw=os.path.join(W,"eye_diffuse.png"); eimg.file_format='PNG'
tn=ema.node_tree.nodes.new('ShaderNodeTexImage'); tn.image=eimg; ema.node_tree.nodes.active=tn
for o in bpy.data.objects: o.select_set(False)
eye.select_set(True); bpy.context.view_layer.objects.active=eye
sc=bpy.context.scene; sc.render.engine='CYCLES'; sc.cycles.samples=8; sc.cycles.device='CPU'
sc.render.bake.use_pass_direct=False; sc.render.bake.use_pass_indirect=False; sc.render.bake.use_pass_color=True; sc.render.bake.margin=8
bpy.ops.object.bake(type='DIFFUSE', pass_filter={'COLOR'})
eimg.save(); ema.node_tree.nodes.remove(tn)
px=list(eimg.pixels[:]); import statistics
print("EYEBAKE", eimg.size[:], "mean rgb", [round(statistics.mean(px[c::4]),3) for c in range(3)])
# 5) flatten MPFB node-group materials to Principled + diffuse texture (glTF can't read the groups)
def find_imgs(tree, out):
    for n in tree.nodes:
        if n.type=='TEX_IMAGE' and n.image: out.append(n.image)
        if n.type=='GROUP' and n.node_tree: find_imgs(n.node_tree, out)
    return out
for ma in bpy.data.materials:
    if not ma.use_nodes or not any(n.type=='GROUP' for n in ma.node_tree.nodes): continue
    imgs=find_imgs(ma.node_tree, [])
    if ma.name=='Character.high-poly': imgs=[bpy.data.images['eye_diffuse']]
    diff=[i for i in imgs if not any(t in i.name.lower() for t in ('norm','sss','spec','rough','bump','disp'))]
    nt=ma.node_tree; nt.nodes.clear()
    out=nt.nodes.new('ShaderNodeOutputMaterial'); bs=nt.nodes.new('ShaderNodeBsdfPrincipled')
    nt.links.new(bs.outputs[0], out.inputs[0]); bs.inputs['Roughness'].default_value=0.55
    if diff:
        tx=nt.nodes.new('ShaderNodeTexImage'); tx.image=diff[0]; nt.links.new(tx.outputs['Color'], bs.inputs['Base Color'])
    else:
        bs.inputs['Base Color'].default_value=(0.85,0.66,0.58,1)
    ma.blend_method='OPAQUE' if hasattr(ma,'blend_method') else None
    print("MATFLAT", ma.name, [i.name for i in imgs], "->", diff[0].name if diff else None)
# 5b) split the eye's cornea shells (UVs in the texture's empty corner) into their own glossy layer
eye=bpy.data.objects["Character.high-poly"]
def comps_of(me):
    bm=bmesh.new(); bm.from_mesh(me); uvl=bm.loops.layers.uv.active; bm.verts.ensure_lookup_table()
    seen=set(); out=[]
    for v in bm.verts:
        if v.index in seen: continue
        st=[v]; comp=[]
        while st:
            x=st.pop()
            if x.index in seen: continue
            seen.add(x.index); comp.append(x.index)
            for e in x.link_edges: st.append(e.other_vert(x))
        us=[l[uvl].uv.x for f in bm.verts[comp[0]].link_faces for l in f.loops]
        out.append((comp, min(us) > 0.85))
    bm.free(); return out
def keep_only(o, want_cornea):
    bm=bmesh.new(); bm.from_mesh(o.data)
    cs=comps_of(o.data); bm.verts.ensure_lookup_table()
    kill=[bm.verts[i] for comp,isc in cs if isc!=want_cornea for i in comp]
    bmesh.ops.delete(bm, geom=kill, context='VERTS'); bm.to_mesh(o.data); bm.free()
corn=eye.copy(); corn.data=eye.data.copy(); corn.name="Character.cornea"; bpy.context.scene.collection.objects.link(corn)
keep_only(corn, True); keep_only(eye, False)
cm=bpy.data.materials.new("Character.cornea"); cm.use_nodes=True; corn.data.materials.clear(); corn.data.materials.append(cm)
print("CORNEA", len(corn.data.vertices), "eyeball", len(eye.data.vertices))
# 5c) the game shader has no normal maps: unlink them so they are not embedded
for ma in bpy.data.materials:
    if ma.use_nodes:
        for n in list(ma.node_tree.nodes):
            if n.type=='NORMAL_MAP': ma.node_tree.nodes.remove(n)
for o in bpy.data.objects:
    if o.type=='MESH': print("MESH", o.name, len(o.data.vertices), sum(len(p.vertices)-2 for p in o.data.polygons), [k.name for k in o.data.shape_keys.key_blocks][1:] if o.data.shape_keys else [])
bpy.ops.wm.save_as_mainfile(filepath=os.path.splitext(OUT)[0] + "_prep.blend")
# 6) export GLB
bpy.ops.object.select_all(action='DESELECT')
for o in bpy.data.objects:
    if o.type in ('MESH','ARMATURE'): o.select_set(True)
bpy.context.view_layer.objects.active=rig
props=set(bpy.ops.export_scene.gltf.get_rna_type().properties.keys())
kw=dict(filepath=OUT, export_format='GLB', use_selection=True, export_apply=False, export_morph=True, export_morph_normal=False,
        export_skins=True, export_animations=True, export_animation_mode='ACTIONS', export_force_sampling=True, export_frame_step=1,
        export_yup=True, export_materials='EXPORT', export_image_format='AUTO', export_lights=False, export_cameras=False,
        export_morph_animation=False, export_anim_slide_to_zero=True, export_def_bones=False, export_extras=False)
kw={k:v for k,v in kw.items() if k in props}
print("EXPORT", bpy.ops.export_scene.gltf(**kw), os.path.getsize(OUT))
# 7) tablet variant: same meshes, textures capped at 1024 px (faster load, less memory on the Mali)
for im in bpy.data.images:
    if im.size[0] > 1024 or im.size[1] > 1024:
        f=1024.0/max(im.size[0], im.size[1]); im.scale(int(im.size[0]*f), int(im.size[1]*f)); im.pack()
kw['filepath']=os.path.splitext(OUT)[0] + "_tablet.glb"
print("EXPORT_TABLET", bpy.ops.export_scene.gltf(**kw), os.path.getsize(kw['filepath']))

