"""v4: export Stacy in her flight suit + helmet as the game's talking-character GLB (tools/export_stacy_flightsuit.py).

Same pipeline as tools/export_talking_character.py (t400) but the visible body is the MPFB basemesh + the CC0 flight suit
(green_tomato_rei_ayanami, fitted through MPFB) and the modelled helmet, instead of the nude proxy body.  Run headless on a COPY:
  blender --background <work>/stacy_v4_ready.blend --python tools/export_stacy_flightsuit.py -- \
      --work <work dir> --ref <copy of a .blend with the "Idle" action> --out <work>/stacy_flightsuit.glb [--visor open|closed]
What it does: appends the Idle action (same MPFB rig), bakes every non-viseme shape key (body morphs) into the base mesh and keeps the
15 viseme keys as morph targets, deletes masked-out geometry (body under the suit, helpers, hair under the helmet), skins every helmet
part rigidly to the head bone (the game ignores node hierarchy), puts the visor in its open (slid back) or closed state, bakes the
procedural eye shader, flattens MPFB node-group materials to Principled + diffuse, splits the cornea, exports <out> and <out>_tablet.glb
(textures capped at 1024 px).  The visor is its own mesh node ("Helmet_Visor") skinned to the head bone.
"""
import bpy, bmesh, os, sys, argparse, math
from mathutils import Vector, Matrix
ap = argparse.ArgumentParser(); ap.add_argument("--work", required=True); ap.add_argument("--ref", required=True); ap.add_argument("--out", required=True)
ap.add_argument("--visor", default="open", choices=["open", "closed"])
ap.add_argument("--no-tablet", action="store_true", help="skip the <out>_tablet.glb (1024 px texture) export")
a = ap.parse_args(sys.argv[sys.argv.index("--") + 1:] if "--" in sys.argv else [])
W = os.path.abspath(a.work); REF = os.path.abspath(a.ref); OUT = os.path.abspath(a.out)
assert os.path.abspath(bpy.data.filepath).startswith(W + os.sep), "open a copy inside --work, never the original file"
for im in bpy.data.images: print("IMG", im.name, tuple(im.size), "packed" if im.packed_file else im.filepath)
rig = bpy.data.objects["Character.rig"]
# 0) drop what is hidden in the animation file (nude proxy body fog collider, lingerie)
for o in [o for o in bpy.data.objects if o.type == 'MESH' and o.hide_render]:
    print("DROP", o.name); bpy.data.objects.remove(o, do_unlink=True)
# 1) Idle action from the earlier rig (same bone names)
with bpy.data.libraries.load(REF, link=False) as (src, dst): dst.actions = ["Idle"]
idle = bpy.data.actions["Idle"]
if not rig.animation_data: rig.animation_data_create()
rig.animation_data.action = idle
try:
    if idle.slots: rig.animation_data.action_slot = idle.slots[0]
except Exception as e: print("slot", e)
for pb in rig.pose.bones: pb.matrix_basis.identity()
print("IDLE", idle.name, tuple(idle.frame_range))
# 2) bake body morph shape keys into the mesh, keep visemes (relative to Basis; MPFB keys are plain)
def bake_morphs(o):
    me = o.data
    if not me.shape_keys: return
    kb = me.shape_keys.key_blocks; names = [k.name for k in kb][1:]
    keep = [n for n in names if n.startswith("viseme")]
    basis = [d.co.copy() for d in kb[0].data]; mix = [c.copy() for c in basis]
    for k in kb[1:]:
        if k.name in keep or k.mute or k.value == 0.0: continue
        ref = k.relative_key
        for i in range(len(mix)): mix[i] += (k.data[i].co - ref.data[i].co) * k.value
    deltas = {n: [kb[n].data[i].co - basis[i] for i in range(len(basis))] for n in keep}
    o.shape_key_clear()
    for i, v in enumerate(me.vertices): v.co = mix[i]
    if keep:
        o.shape_key_add(name="Basis", from_mix=False)
        for n in keep:
            nk = o.shape_key_add(name=n, from_mix=False)
            for i in range(len(mix)): nk.data[i].co = mix[i] + deltas[n][i]
    print("MORPHBAKE", o.name, "baked", len(names) - len(keep), "kept", len(keep))
for o in [o for o in bpy.data.objects if o.type == 'MESH']: bake_morphs(o)
# 3) game-ready modifiers: keep Armature only; masks -> delete the hidden verts
for o in [o for o in bpy.data.objects if o.type == 'MESH']:
    for m in list(o.modifiers):
        if m.type == 'MASK':
            g = o.vertex_groups.get(m.vertex_group)
            if g and m.show_render:   # a mask switched off in the animation file stays off (MPFB 'Hide base mesh')
                bm = bmesh.new(); bm.from_mesh(o.data); dl = bm.verts.layers.deform.active
                grp = set(v.index for v in bm.verts if dl and g.index in v[dl] and v[dl][g.index] > 0)
                # Mask (not inverted) keeps only the group -> delete verts NOT in group; inverted -> delete verts in group
                sel = [v for v in bm.verts if ((v.index in grp) if m.invert_vertex_group else (v.index not in grp))]
                bmesh.ops.delete(bm, geom=sel, context='VERTS'); bm.to_mesh(o.data); bm.free(); print("MASKDEL", o.name, m.name, len(sel))
            o.modifiers.remove(m)
        elif m.type != 'ARMATURE': o.modifiers.remove(m)
# 4) helmet: visor state, then every helmet part rigidly skinned to the head bone
vis = bpy.data.objects.get("Helmet_Visor")
if vis and a.visor == "open":
    vis.rotation_mode = 'XYZ'; vis.rotation_euler = (vis.get("visor_open_angle_rad", -1.75), 0, 0)
bpy.context.view_layer.update()
rinv = rig.matrix_world.inverted()
for o in [o for o in bpy.data.objects if o.type == 'MESH' and o.name.startswith("Helmet_")]:
    mw = o.matrix_world.copy()
    o.parent = None; o.data.transform(rinv @ mw); o.matrix_world = rig.matrix_world.copy()
    o.parent = rig; o.matrix_parent_inverse = Matrix.Identity(4)
    for vg in list(o.vertex_groups): o.vertex_groups.remove(vg)
    vg = o.vertex_groups.new(name="head"); vg.add(list(range(len(o.data.vertices))), 1.0, 'REPLACE')
    for m in list(o.modifiers): o.modifiers.remove(m)
    am = o.modifiers.new("Armature", 'ARMATURE'); am.object = rig; am.use_vertex_groups = True
    o.animation_data_clear()
    print("HELMET_SKIN", o.name, len(o.data.vertices))
for o in [o for o in bpy.data.objects if o.type == 'EMPTY' and o.name.startswith("Helmet")]: bpy.data.objects.remove(o, do_unlink=True)
# 4b) bake the procedural MPFB eye shader to a texture
eye = bpy.data.objects["Character.high-poly"]; ema = eye.data.materials[0]
eimg = bpy.data.images.new("eye_diffuse", 1024, 1024); eimg.filepath_raw = os.path.join(W, "eye_diffuse.png"); eimg.file_format = 'PNG'
tn = ema.node_tree.nodes.new('ShaderNodeTexImage'); tn.image = eimg; ema.node_tree.nodes.active = tn
for o in bpy.data.objects: o.select_set(False)
eye.select_set(True); bpy.context.view_layer.objects.active = eye
sc = bpy.context.scene; sc.render.engine = 'CYCLES'; sc.cycles.samples = 8; sc.cycles.device = 'CPU'
sc.render.bake.use_pass_direct = False; sc.render.bake.use_pass_indirect = False; sc.render.bake.use_pass_color = True; sc.render.bake.margin = 8
bpy.ops.object.bake(type='DIFFUSE', pass_filter={'COLOR'})
eimg.save(); ema.node_tree.nodes.remove(tn)
# 5) flatten MPFB node-group materials to Principled + diffuse texture
def find_imgs(tree, out):
    for n in tree.nodes:
        if n.type == 'TEX_IMAGE' and n.image: out.append(n.image)
        if n.type == 'GROUP' and n.node_tree: find_imgs(n.node_tree, out)
    return out
for ma in bpy.data.materials:
    if not ma.use_nodes or not any(n.type == 'GROUP' for n in ma.node_tree.nodes): continue
    imgs = find_imgs(ma.node_tree, [])
    if ma.name == 'Character.high-poly': imgs = [bpy.data.images['eye_diffuse']]
    diff = [i for i in imgs if not any(t in i.name.lower() for t in ('norm', 'sss', 'spec', 'rough', 'bump', 'disp', 'metal', 'ao', 'mask'))]
    nt = ma.node_tree; nt.nodes.clear()
    out = nt.nodes.new('ShaderNodeOutputMaterial'); bs = nt.nodes.new('ShaderNodeBsdfPrincipled')
    nt.links.new(bs.outputs[0], out.inputs[0]); bs.inputs['Roughness'].default_value = 0.55
    if diff:
        tx = nt.nodes.new('ShaderNodeTexImage'); tx.image = diff[0]; nt.links.new(tx.outputs['Color'], bs.inputs['Base Color'])
    else:
        bs.inputs['Base Color'].default_value = (0.85, 0.66, 0.58, 1)
    print("MATFLAT", ma.name, [i.name for i in imgs], "->", diff[0].name if diff else None)
# 5b) split the eye's cornea shells (UVs in the texture's empty corner) into their own glossy layer
def comps_of(me):
    bm = bmesh.new(); bm.from_mesh(me); uvl = bm.loops.layers.uv.active; bm.verts.ensure_lookup_table()
    seen = set(); out = []
    for v in bm.verts:
        if v.index in seen: continue
        st = [v]; comp = []
        while st:
            x = st.pop()
            if x.index in seen: continue
            seen.add(x.index); comp.append(x.index)
            for e in x.link_edges: st.append(e.other_vert(x))
        us = [l[uvl].uv.x for f in bm.verts[comp[0]].link_faces for l in f.loops]
        out.append((comp, min(us) > 0.85))
    bm.free(); return out
def keep_only(o, want_cornea):
    bm = bmesh.new(); bm.from_mesh(o.data); cs = comps_of(o.data); bm.verts.ensure_lookup_table()
    kill = [bm.verts[i] for comp, isc in cs if isc != want_cornea for i in comp]
    bmesh.ops.delete(bm, geom=kill, context='VERTS'); bm.to_mesh(o.data); bm.free()
corn = eye.copy(); corn.data = eye.data.copy(); corn.name = "Character.cornea"; bpy.context.scene.collection.objects.link(corn)
keep_only(corn, True); keep_only(eye, False)
cm = bpy.data.materials.new("Character.cornea"); cm.use_nodes = True; corn.data.materials.clear(); corn.data.materials.append(cm)
for ma in bpy.data.materials:
    if ma.use_nodes:
        if ma.name == 'Character.green_tomato_rei_ayanami': continue   # v5: keep the suit normal map so the _no00 normal is embedded
        for n in list(ma.node_tree.nodes):
            if n.type == 'NORMAL_MAP': ma.node_tree.nodes.remove(n)
# 5c) v5: option B hair + suit. The B ready file has no "Hide under helmet" hair mask, so the full hair cards export; make sure the
# scalp cap is exported too, and drop its unused duplicate datablocks (.001) so the GLB names stay clean. The suit's normal map sits
# behind a Bump node, which the glTF exporter does not follow: connect the Normal Map node straight to Principled.
cap = bpy.data.objects.get("Character.hair_cap")
print("HAIRCAP", "present" if cap else "MISSING", "hide_render", cap.hide_render if cap else None)
for dup, base in (("hair_cap_blonde.001", "hair_cap_blonde"), ("hair_cap_streaks.png.001", "hair_cap_streaks.png")):
    coll = bpy.data.materials if dup.startswith("hair_cap_b") else bpy.data.images
    d = coll.get(dup)
    if d:
        b = coll.get(base)
        if b and b.users == 0: coll.remove(b)
        elif b: b.name = base + "_unused"
        d.name = base; print("RENAME", dup, "->", d.name)
sm = bpy.data.materials.get('Character.green_tomato_rei_ayanami')
if sm and sm.use_nodes:
    p = next((n for n in sm.node_tree.nodes if n.type == 'BSDF_PRINCIPLED'), None)
    nm = next((n for n in sm.node_tree.nodes if n.type == 'NORMAL_MAP'), None)
    if p and nm and p.inputs['Normal'].links and p.inputs['Normal'].links[0].from_node != nm:
        sm.node_tree.links.new(nm.outputs['Normal'], p.inputs['Normal']); print("SUIT_NORMAL direct")
    for s in ('Base Color', 'Metallic', 'Roughness'):
        l = p.inputs[s].links[0] if p and p.inputs[s].links else None
        src = l.from_node
        while src and src.type not in ('TEX_IMAGE',) and src.inputs and src.inputs[0].links: src = src.inputs[0].links[0].from_node
        print("SUIT_TEX", s, src.image.name if src and src.type == 'TEX_IMAGE' and src.image else None)
    print("SUIT_TEX Normal", nm.inputs['Color'].links[0].from_node.image.name if nm and nm.inputs['Color'].links else None)
# 5d) v5: the B ready file carries spare actions (Character.rigAction = the 588-frame landing animation, U11_Ship_RootAction) that
# export_animation_mode=ACTIONS would ship in the GLB; keep only Idle, which the game plays.
for ac in list(bpy.data.actions):
    if ac != idle:
        print("DROPACTION", ac.name); ac.use_fake_user = False; bpy.data.actions.remove(ac)
TRIS = 0
for o in bpy.data.objects:
    if o.type == 'MESH':
        t = sum(len(p.vertices) - 2 for p in o.data.polygons); TRIS += t
        print("MESH", o.name, len(o.data.vertices), t, [k.name for k in o.data.shape_keys.key_blocks][1:] if o.data.shape_keys else [])
print("TRIS_TOTAL", TRIS)
bpy.ops.wm.save_as_mainfile(filepath=os.path.splitext(OUT)[0] + "_prep.blend")
# 6) export GLB
bpy.ops.object.select_all(action='DESELECT')
for o in bpy.data.objects:
    if o.type in ('MESH', 'ARMATURE'): o.select_set(True)
bpy.context.view_layer.objects.active = rig
props = set(bpy.ops.export_scene.gltf.get_rna_type().properties.keys())
kw = dict(filepath=OUT, export_format='GLB', use_selection=True, export_apply=False, export_morph=True, export_morph_normal=False,
          export_skins=True, export_animations=True, export_animation_mode='ACTIONS', export_force_sampling=True, export_frame_step=1,
          export_yup=True, export_materials='EXPORT', export_image_format='AUTO', export_lights=False, export_cameras=False,
          export_morph_animation=False, export_anim_slide_to_zero=True, export_def_bones=False, export_extras=False)
kw = {k: v for k, v in kw.items() if k in props}
print("EXPORT", bpy.ops.export_scene.gltf(**kw), os.path.getsize(OUT))
if a.no_tablet:
    print('TABLET skipped (--no-tablet)')
else:
    for im in bpy.data.images:
        if im.size[0] > 1024 or im.size[1] > 1024:
            f = 1024.0 / max(im.size[0], im.size[1]); im.scale(int(im.size[0] * f), int(im.size[1] * f)); im.pack()
    kw['filepath'] = os.path.splitext(OUT)[0] + "_tablet.glb"
    print("EXPORT_TABLET", bpy.ops.export_scene.gltf(**kw), os.path.getsize(kw['filepath']))
