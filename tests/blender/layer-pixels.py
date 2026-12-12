"""CC0: metadata variants preserve the real Blender geometry and image bytes."""
import copy
from pathlib import Path
import subprocess
import sys
import tempfile
from fixture_glb import read, write

exe, source, *arguments = sys.argv[1:]
source = Path(source)
with tempfile.TemporaryDirectory(prefix='freej-blender-pixels-') as name:
    out = Path(name)
    for kind in ['static', 'perspective-camera', 'orthographic-camera']:
        doc, binary = read(source/'fixtures'/f'{kind}.glb')
        doc['materials'][0] = {'extensions': {'KHR_materials_unlit': {}},
                               'pbrMetallicRoughness': {'baseColorFactor': [1,0,0,1]}}
        doc.setdefault('extensionsUsed', []).append('KHR_materials_unlit')
        write(out/f'{kind}.glb', doc, binary)
        if kind == 'perspective-camera':
            automatic = copy.deepcopy(doc)
            automatic['cameras'][0]['perspective'].pop('aspectRatio')
            automatic['cameras'][0]['perspective'].pop('zfar')
            write(out/'automatic-camera.glb', automatic, binary)
    # Direction reversal tests authored light orientation and suppression of the
    # fallback rig independently: reversed Lambert cosine is zero.
    doc, binary = read(source/'fixtures/punctual-light.glb')
    camera_doc, _ = read(source/'fixtures/perspective-camera.glb')
    doc['cameras'] = camera_doc['cameras']
    doc['nodes'].append(copy.deepcopy(camera_doc['nodes'][3]))
    doc['nodes'].append(copy.deepcopy(camera_doc['nodes'][4]))
    doc['nodes'][-2]['children'] = [6]
    doc['scenes'][doc.get('scene',0)]['nodes'].append(5)
    write(out/'toward-light.glb',doc,binary)
    doc['nodes'][3]['rotation'] = [0,-2**-.5,0,2**-.5]
    write(out/'away-light.glb',doc,binary)
    # Two exactly overlapping opaque triangles, nearer red and farther blue.
    doc, binary = read(source/'fixtures/static.glb')
    doc['extensionsUsed'] = ['KHR_materials_unlit']
    doc['materials'] = [{'extensions': {'KHR_materials_unlit': {}},
                         'pbrMetallicRoughness': {'baseColorFactor': color}}
                        for color in [[1,0,0,1],[0,0,1,1]]]
    doc['meshes'][1]['primitives'][0]['material'] = 1
    doc['nodes'][1]['mesh'] = 1
    write(out/'depth.glb',doc,binary)
    doc,binary = read(source/'triangle.glb')
    doc['cameras'] = [{'type':'orthographic','orthographic': {
        'xmag':1,'ymag':1,'znear':.1,'zfar':10}}]
    doc['nodes'].append({'camera':0,'translation':[0,0,3]})
    doc['scenes'][0]['nodes'].append(len(doc['nodes'])-1)
    write(out/'transparent.glb',doc,binary)
    # Native lifecycle sentinel: real baked motion, red nearer/blue farther,
    # authored orthographic eye (3,1,6), fixed xmag4/ymag2. At world (1.1,.2)
    # time0 is red; hiding the first part reveals blue; time .9 is clear.
    doc,binary = read(source/'fixtures/baked-linear.glb')
    doc['extensionsUsed'] = ['KHR_materials_unlit']
    doc['materials'] = [{'extensions': {'KHR_materials_unlit': {}},
                         'pbrMetallicRoughness': {'baseColorFactor': color}}
                        for color in [[1,0,0,1],[0,0,1,1]]]
    doc['meshes'][1]['primitives'][0]['material'] = 1
    doc['cameras'] = [{'type':'orthographic','orthographic': {
        'xmag':4,'ymag':2,'znear':.1,'zfar':100}}]
    doc['nodes'].append({'camera':0,'translation':[3,1,6]})
    doc['scenes'][0]['nodes'].append(len(doc['nodes'])-1)
    write(out/'native.glb',doc,binary)
    typed = copy.deepcopy(doc)
    # This is a valid author name, but a reserved typed token cannot be used
    # as a name by JS. Fresh inventory IDs still address it unambiguously.
    # The fresh JS-show process first opens generation 1. Its stale IDs must
    # remain invalid even when these author names match them exactly.
    typed['nodes'][0]['name'] = '@1:0:part'
    typed['animations'][0]['name'] = '@1:0:clip'
    write(out/'typed-names.glb',typed,binary)
    for i in range(200):
        doc['scenes'][0]['nodes'].append(len(doc['nodes']))
        doc['nodes'].append({'name':f'SnapshotPart{i}'})
    write(out/'native-many.glb',doc,binary)
    result = subprocess.run([exe, *arguments, str(source), str(out)])
    sys.exit(result.returncode)
