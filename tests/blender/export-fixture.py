"""Run with Blender 4.5.9: blender -b --factory-startup --python this.py -- OUTPUT.

Original FreeJ fixture artwork and generator, SPDX-License-Identifier: CC0-1.0.
Only bpy exports the geometry, material, image and animation buffers. Metadata
variants are produced by derive-fixtures.py, never by rewriting animation data.
"""
import json
from pathlib import Path
import sys

import bpy

assert bpy.app.version[:3] == (4, 5, 9), bpy.app.version_string
out = Path(sys.argv[sys.argv.index('--') + 1]).resolve()
out.mkdir(parents=True, exist_ok=True)
bpy.ops.object.select_all(action='SELECT')
bpy.ops.object.delete(use_global=False)
scene = bpy.context.scene
scene.render.fps = 24
scene.frame_start, scene.frame_end = 0, 24
root = bpy.data.objects.new('Assembly', None)
scene.collection.objects.link(root)
root.location = (1, 0, 0)
image = bpy.data.images.new('FixtureColors', width=2, height=2, alpha=True)
image.pixels = [1, 0, 0, 1, 0, 1, 0, 1, 0, 0, 1, 1, 1, 1, 0, 1]
image.file_format = 'PNG'
image.pack()
material = bpy.data.materials.new('ColorTiles')
material.use_nodes = True
shader = material.node_tree.nodes.get('Principled BSDF')
shader.inputs['Metallic'].default_value = 0
shader.inputs['Roughness'].default_value = 1
texture = material.node_tree.nodes.new('ShaderNodeTexImage')
texture.image = image
texture.interpolation = 'Closest'
material.node_tree.links.new(texture.outputs['Color'], shader.inputs['Base Color'])
parts = []
for name, end, y in [('AccentLeft', 4, 0), ('AccentRight', -2, 2)]:
    mesh = bpy.data.meshes.new(name + 'Mesh')
    mesh.from_pydata([(0, 0, 0), (1.5, 0, 0), (0.25, 0, 1)], [], [(0, 1, 2)])
    uv = mesh.uv_layers.new(name='UVMap')
    for loop, value in zip(uv.data, [(0, 0), (1, 0), (0, 1)]):
        loop.uv = value
    mesh.materials.append(material)
    obj = bpy.data.objects.new(name, mesh)
    scene.collection.objects.link(obj)
    obj.parent = root
    obj.location = (0, y, 0)
    obj.keyframe_insert(data_path='location', frame=0)
    obj.location.x = end
    obj.keyframe_insert(data_path='location', frame=24)
    obj.animation_data.action.name = name + 'Ease'
    for curve in obj.animation_data.action.fcurves:
        for key in curve.keyframe_points:
            key.interpolation = 'BEZIER'
            key.handle_left_type = key.handle_right_type = 'FREE'
        a, b = curve.keyframe_points
        # Linear time handles, cubic value controls 0,0,0,end: x=end*t^3.
        a.handle_right = (8, a.co.y)
        b.handle_left = (16, a.co.y)
    parts.append(obj)

poses = []
for frame in (0, 6, 12, 18, 24):
    scene.frame_set(frame)
    poses.append({'seconds': frame/24,
                  'local_x': [o.evaluated_get(bpy.context.evaluated_depsgraph_get()).location.x for o in parts],
                  'world_x': [o.evaluated_get(bpy.context.evaluated_depsgraph_get()).matrix_world.translation.x for o in parts]})
scene.frame_set(0)
settings = dict(export_format='GLB', export_yup=True, export_animations=True,
                export_frame_range=True, export_frame_step=1,
                export_animation_mode='ACTIVE_ACTIONS', export_optimize_animation_size=False,
                export_anim_slide_to_zero=True, export_current_frame=False)
bpy.ops.export_scene.gltf(filepath=str(out/'authored-cubic.glb'),
                          export_force_sampling=False, **settings)
bpy.ops.export_scene.gltf(filepath=str(out/'baked-linear.glb'),
                          export_force_sampling=True, **settings)
for obj in parts:
    obj.animation_data_clear()
scene.frame_set(0)
for obj, y in zip(parts, (0, 2)):
    obj.location = (0, y, 0)
bpy.ops.export_scene.gltf(filepath=str(out/'static.glb'),
                          export_format='GLB', export_yup=True, export_animations=False)
(out/'blender-evaluated.json').write_text(json.dumps({
    'blender': bpy.app.version_string, 'fps': 24, 'poses': poses,
    'formula': 'local x = endpoint * seconds^3; world x = 1 + local x',
    'tolerance': 0.00002,
    'texture_rgba_bottom_row_first': [[255,0,0,255],[0,255,0,255],[0,0,255,255],[255,255,0,255]]
}, indent=2)+'\n')
