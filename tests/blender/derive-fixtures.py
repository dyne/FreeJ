"""CC0-1.0: metadata-only variants of the original Blender exports."""
import copy
import hashlib
import math
from pathlib import Path
import sys

from fixture_glb import read, write

out = Path(sys.argv[1])
doc, binary = read(out/'baked-linear.glb')
for filename, names in [('duplicate-names.glb', ['Accent', 'Accent']),
                        ('empty-names.glb', [None, ''])]:
    variant = copy.deepcopy(doc)
    for node, name in zip(variant['nodes'][:2], names):
        if name is None:
            node.pop('name', None)
        else:
            node['name'] = name
    write(out/filename, variant, binary)

doc, binary = read(out/'static.glb')
for filename in ['perspective-camera.glb', 'orthographic-camera.glb', 'punctual-light.glb']:
    variant = copy.deepcopy(doc)
    nodes = variant['nodes']
    parent, child = len(nodes), len(nodes)+1
    nodes.extend([{'name': 'RigParent', 'children': [child], 'translation': [2,3,4],
                   'rotation': [0, math.sqrt(0.5), 0, math.sqrt(0.5)]},
                  {'name': 'AuthoredView', 'translation': [0,0,5]}])
    if filename != 'orthographic-camera.glb':
        # Face the triangles toward +X: visible from the camera and illuminated
        # by a light whose rays travel along -X. The mesh buffers stay original.
        for node in nodes[:2]:
            node['rotation'] = [0, math.sqrt(0.5), 0, math.sqrt(0.5)]
    variant['scenes'][variant.get('scene', 0)]['nodes'].append(parent)
    if filename == 'perspective-camera.glb':
        variant['cameras'] = [{'type': 'perspective', 'perspective': {
            'yfov': math.pi/2, 'aspectRatio': 2, 'znear': 0.1, 'zfar': 100}}]
        nodes[child]['camera'] = 0
    elif filename == 'orthographic-camera.glb':
        nodes[parent].pop('rotation')
        nodes[parent]['translation'] = [0,0,0]
        nodes[child]['translation'] = [0,0,4]
        variant['cameras'] = [{'type': 'orthographic', 'orthographic': {
            'xmag': 2, 'ymag': 1, 'znear': 0.1, 'zfar': 10}}]
        nodes[child]['camera'] = 0
    else:
        nodes[child]['name'] = 'KeyLight'
        nodes[child]['extensions'] = {'KHR_lights_punctual': {'light': 0}}
        variant['extensionsUsed'] = ['KHR_lights_punctual']
        variant['extensions'] = {'KHR_lights_punctual': {'lights': [
            {'name': 'WarmKey', 'type': 'directional', 'color': [1,0.5,0.25], 'intensity': 3}]}}
    write(out/filename, variant, binary)

(out/'SHA256SUMS').write_text(''.join(
    hashlib.sha256(path.read_bytes()).hexdigest()+'  '+path.name+'\n'
    for path in sorted(out.iterdir()) if path.suffix in ('.glb', '.json')))
