"""Helpers for models made by script (import gamekit). Blender's own bpy does everything else.
1 unit = 1 metre. Build things facing -Y (Blender's front view), standing on z = 0: in Unity they then face +Z and stand on y = 0."""
import bpy, math, os
from mathutils import Vector


def reset():
    """An empty file: no cube, camera or lamp, nothing left from before."""
    bpy.ops.wm.read_factory_settings(use_empty=True)
    bpy.context.scene.unit_settings.system = 'METRIC'


def material(name, color, metallic=0.0, roughness=0.6, emission=0.0, texture=None):
    """color: '#rrggbb' or (r, g, b) as seen on the screen. texture: an image file, used as the colour (the mesh needs UVs)."""
    if isinstance(color, str):
        color = [int(color[i:i + 2], 16) / 255 for i in (1, 3, 5)]
    lin = [c / 12.92 if c <= 0.04045 else ((c + 0.055) / 1.055) ** 2.4 for c in color[:3]] + [1.0]
    m = bpy.data.materials.new(name)
    if not m.node_tree:
        m.use_nodes = True
    b = next(n for n in m.node_tree.nodes if n.type == 'BSDF_PRINCIPLED')
    b.inputs['Base Color'].default_value = lin
    b.inputs['Metallic'].default_value = metallic
    b.inputs['Roughness'].default_value = roughness
    if emission:
        b.inputs['Emission Color'].default_value = lin
        b.inputs['Emission Strength'].default_value = emission
    if texture:
        t = m.node_tree.nodes.new('ShaderNodeTexImage')
        t.image = bpy.data.images.load(os.path.abspath(texture))
        m.node_tree.links.new(t.outputs['Color'], b.inputs['Base Color'])
    m.diffuse_color = lin
    return m


def models(objects=None):
    return list(objects) if objects else [o for o in bpy.context.scene.objects if o.type in ('MESH', 'ARMATURE', 'EMPTY')]


def stats(objects=None):
    """Prints size, triangles and problems of every mesh."""
    dg = bpy.context.evaluated_depsgraph_get()
    total = 0
    for o in models(objects):
        if o.type != 'MESH':
            continue
        e = o.evaluated_get(dg)
        me = e.to_mesh()
        me.calc_loop_triangles()
        n = len(me.loop_triangles)
        total += n
        notes = [] if me.uv_layers else ['no UVs']
        if not me.materials:
            notes.append('no material')
        if o.matrix_world.determinant() < 0:
            notes.append('mirrored scale: faces will be inside out')
        print(f"{o.name}: {n} triangles, {' x '.join(f'{d:.2f}' for d in o.dimensions)} m {' '.join(f'[{x}]' for x in notes)}")
        e.to_mesh_clear()
    print(f"total: {total} triangles")


def _bounds(objs):
    dg = bpy.context.evaluated_depsgraph_get()
    pts = [o.matrix_world @ Vector(c) for o in objs if o.type == 'MESH' for c in o.evaluated_get(dg).bound_box]
    if not pts:
        raise RuntimeError('nothing to show: no meshes')
    lo = Vector(min(p[i] for p in pts) for i in range(3))
    hi = Vector(max(p[i] for p in pts) for i in range(3))
    return (lo + hi) / 2, max((hi - lo).length / 2, 0.01)


def preview(path, objects=None, size=640, frame=None):
    """A picture with four views (front, right, back, three-quarter from above) to look at. Changes nothing in the scene."""
    import numpy as np
    s = bpy.context.scene
    old = (s.render.engine, s.camera, s.world, s.frame_current, s.render.resolution_x, s.render.resolution_y,
           s.render.resolution_percentage, s.render.filepath, s.view_settings.view_transform, s.render.image_settings.file_format)
    if frame is not None:
        s.frame_set(frame)
    c, r = _bounds(models(objects))
    made = []
    cam = bpy.data.objects.new('_cam', bpy.data.cameras.new('_cam'))
    cam.data.lens_unit, cam.data.angle = 'FOV', math.radians(35)
    cam.data.clip_start, cam.data.clip_end = r / 100, r * 100
    made.append(cam)
    for n, d, e in (('_key', (-1, -1.2, 1.6), 3.5), ('_fill', (1.5, -0.6, 0.5), 1.2), ('_rim', (0.4, 1.5, 1.2), 2.0)):
        l = bpy.data.objects.new(n, bpy.data.lights.new(n, 'SUN'))
        l.data.energy, l.data.angle = e, 0.2
        l.rotation_euler = Vector(d).to_track_quat('Z', 'Y').to_euler()
        made.append(l)
    for o in made:
        s.collection.objects.link(o)
    w = bpy.data.worlds.new('_world')
    if not w.node_tree:
        w.use_nodes = True
    bg = next(n for n in w.node_tree.nodes if n.type == 'BACKGROUND')
    bg.inputs['Color'].default_value, bg.inputs['Strength'].default_value = (0.35, 0.38, 0.42, 1), 0.6
    s.world, s.camera, s.render.engine, s.view_settings.view_transform = w, cam, 'BLENDER_EEVEE', 'Standard'
    s.render.resolution_x = s.render.resolution_y = size
    s.render.resolution_percentage, s.render.image_settings.file_format = 100, 'PNG'
    path = os.path.abspath(path)
    parts = []
    try:
        for i, d in enumerate(((0, -1, 0.12), (1, 0, 0.12), (0, 1, 0.12), (0.8, -1, 0.7))):
            v = Vector(d).normalized()
            cam.location = c + v * (r / math.sin(cam.data.angle / 2) * 1.05)
            cam.rotation_euler = v.to_track_quat('Z', 'Y').to_euler()
            s.render.filepath = f'{path}.{i}.png'
            bpy.ops.render.render(write_still=True)
            im = bpy.data.images.load(s.render.filepath)
            a = np.empty(size * size * 4, dtype=np.float32)
            im.pixels.foreach_get(a)
            parts.append(a.reshape(size, size, 4))
            bpy.data.images.remove(im)
            os.remove(s.render.filepath)
        sheet = np.concatenate([np.concatenate(parts[2:], 1), np.concatenate(parts[:2], 1)], 0)   # (rows go from the bottom up)
        out = bpy.data.images.new('_sheet', size * 2, size * 2)
        out.pixels.foreach_set(sheet.ravel())
        out.filepath_raw, out.file_format = path, 'PNG'
        out.save()
        bpy.data.images.remove(out)
    finally:
        for o in made:
            d = o.data
            bpy.data.objects.remove(o)
            (bpy.data.cameras if isinstance(d, bpy.types.Camera) else bpy.data.lights).remove(d)
        (s.render.engine, s.camera, s.world) = old[:3]
        bpy.data.worlds.remove(w)
        s.frame_set(old[3])
        (s.render.resolution_x, s.render.resolution_y, s.render.resolution_percentage, s.render.filepath,
         s.view_settings.view_transform, s.render.image_settings.file_format) = old[4:]
    print(f"preview: {path}")


def export(path, objects=None, animations=True):
    """An FBX for Unity: size 1 = 1 metre, upright, facing +Z. Its pictures land next to it; start send takes them along. Every action becomes an animation clip."""
    path = os.path.abspath(path)
    objs = models(objects)
    for o in bpy.context.scene.objects:
        o.select_set(o in objs)
    arm = any(o.type == 'ARMATURE' for o in objs)
    bpy.ops.export_scene.fbx(filepath=path, use_selection=True, object_types={'MESH', 'ARMATURE', 'EMPTY'},
                             apply_scale_options='FBX_SCALE_ALL', axis_forward='-Z', axis_up='Y', use_space_transform=True,
                             bake_space_transform=not arm, use_mesh_modifiers=True, mesh_smooth_type='FACE', use_tspace=False,
                             add_leaf_bones=False, primary_bone_axis='Y', secondary_bone_axis='X', use_armature_deform_only=True,
                             bake_anim=animations, bake_anim_use_all_actions=arm, bake_anim_use_nla_strips=False,
                             bake_anim_simplify_factor=0.0 if arm else 1.0, path_mode='COPY', embed_textures=False)
    print(f"export: {path} ({os.path.getsize(path) // 1024} KB)")


def save(path):
    """Keeps the .blend too, to open in the window: ~/Blender/start open GAME/FILE.blend"""
    bpy.ops.wm.save_as_mainfile(filepath=os.path.abspath(path), compress=True)
    print(f"save: {path}")
