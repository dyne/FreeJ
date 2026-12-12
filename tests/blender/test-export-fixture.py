"""Offline fixture contract: no Blender, renderer, or third-party Python modules."""
import json
import hashlib
import math
from pathlib import Path
import struct
import sys
import zlib

from fixture_glb import accessor, read

root = Path(sys.argv[1])
expected = json.loads((root/'blender-evaluated.json').read_text())
tol = expected['tolerance']
manifest = dict(line.split('  ',1)[::-1] for line in (root/'SHA256SUMS').read_text().splitlines())
assert len(manifest) == 9
assert set(manifest) == {p.name for p in root.iterdir() if p.suffix in ('.glb','.json')}
for name,digest in manifest.items():
    assert hashlib.sha256((root/name).read_bytes()).hexdigest() == digest


def close(actual, wanted):
    assert abs(actual-wanted) <= tol, (actual, wanted)


def png_pixels(blob):
    assert blob[:8] == b'\x89PNG\r\n\x1a\n'
    pos, compressed = 8, b''
    while pos < len(blob):
        size = struct.unpack_from('>I', blob, pos)[0]
        kind, data = blob[pos+4:pos+8], blob[pos+8:pos+8+size]
        assert zlib.crc32(kind+data) == struct.unpack_from('>I', blob, pos+8+size)[0]
        if kind == b'IHDR':
            w,h,depth,color,compression,filtering,interlace = struct.unpack('>IIBBBBB', data)
            assert (w,h,depth,color,compression,filtering,interlace) == (2,2,8,6,0,0,0)
        if kind == b'IDAT':
            compressed += data
        pos += size+12
    raw = zlib.decompress(compressed)
    previous, rows = [0]*8, []
    for i in range(2):
        mode, row = raw[i*9], list(raw[i*9+1:i*9+9])
        for x in range(8):
            a,b,c = (row[x-4] if x >= 4 else 0), previous[x], (previous[x-4] if x >= 4 else 0)
            if mode == 0: delta = 0
            elif mode == 1: delta = a
            elif mode == 2: delta = b
            elif mode == 3: delta = (a+b)//2
            elif mode == 4:
                p = a+b-c
                delta = min([(abs(p-a),0,a),(abs(p-b),1,b),(abs(p-c),2,c)])[2]
            else: raise AssertionError(mode)
            row[x] = (row[x]+delta) & 255
        rows.append([row[:4],row[4:]])
        previous = row
    return rows[1]+rows[0]  # PNG top-down -> Blender bottom-up.


docs = {}
for path in sorted(root.glob('*.glb')):
    doc, binary = read(path)
    docs[path.name] = (doc, binary)
    assert doc['asset'] == {'generator': 'Khronos glTF Blender I/O v4.5.51', 'version': '2.0'}
    assert expected['blender'] == '4.5.9 LTS'
    assert len(doc['nodes']) >= 3
    assert doc['nodes'][2]['children'] == [0,1]
    assert doc['nodes'][2]['translation'] == [1,0,0]
    assert doc['scenes'][doc.get('scene',0)]['nodes'][0] == 2
    assert 'uri' not in doc['buffers'][0]
    assert len(doc['images']) == 1 and 'uri' not in doc['images'][0]
    image = doc['images'][0]
    assert image['mimeType'] == 'image/png'
    view = doc['bufferViews'][image['bufferView']]
    pixels = png_pixels(binary[view.get('byteOffset',0):view.get('byteOffset',0)+view['byteLength']])
    assert pixels == expected['texture_rgba_bottom_row_first'], pixels
    for mesh in doc['meshes']:
        primitive = mesh['primitives'][0]
        assert primitive.get('mode',4) == 4 and 'TEXCOORD_0' in primitive['attributes']
        assert accessor(doc,binary,primitive['attributes']['POSITION']) == [(0,0,0),(1.5,0,0),(0.25,1,0)]
        material = doc['materials'][primitive['material']]['pbrMetallicRoughness']
        assert material['metallicFactor'] == 0 and material.get('roughnessFactor',1) == 1
        assert material['baseColorTexture']['index'] == 0
assert len(docs) == 8

for filename, mode, count in [('authored-cubic.glb','CUBICSPLINE',2), ('baked-linear.glb','LINEAR',25)]:
    doc,binary = docs[filename]
    assert len(doc['animations']) == 1
    clip = doc['animations'][0]
    assert clip['name'] == 'Animation' and len(clip['channels']) == 2
    assert {c['target']['node'] for c in clip['channels']} == {0,1}
    for channel in clip['channels']:
        assert channel['target']['path'] == 'translation'
        node = channel['target']['node']
        sampler = clip['samplers'][channel['sampler']]
        assert sampler['interpolation'] == mode
        times = [t[0] for t in accessor(doc,binary,sampler['input'])]
        values = accessor(doc,binary,sampler['output'])
        assert len(times) == count
        close(times[0],0); close(times[-1],1)
        endpoint = [4,-2][node]
        if mode == 'CUBICSPLINE':
            assert len(values) == 6
            close(values[1][0],0); close(values[4][0],endpoint)
            close(values[2][0],0); close(values[3][0],3*endpoint)
        else:
            assert len(values) == count
            for pose in expected['poses']:
                index = next(i for i,t in enumerate(times) if abs(t-pose['seconds']) < tol)
                x = values[index][0]
                close(x, endpoint*pose['seconds']**3)
                close(x, pose['local_x'][node])
                close(1+x, pose['world_x'][node])
                close(values[index][1],0)
                close(values[index][2],[0,-2][node])
            # At the midpoint this authored ease differs greatly from endpoint interpolation.
            assert abs(values[12][0] - endpoint*0.5) > 0.5

base,buf = docs['baked-linear.glb']
for filename,names in [('duplicate-names.glb',['Accent','Accent']),('empty-names.glb',[None,''])]:
    variant,vbuf = docs[filename]
    assert [n.get('name') for n in variant['nodes'][:2]] == names
    assert vbuf == buf and variant['animations'] == base['animations']
    for i in range(2):
        a,b = dict(base['nodes'][i]),dict(variant['nodes'][i])
        a.pop('name',None); b.pop('name',None)
        assert a == b
assert 'animations' not in docs['static.glb'][0]

# Independent rigid-transform and projection calculations, without threepp.
def rotate(q,v):
    x,y,z,w=q; a,b,c=v
    return [(1-2*y*y-2*z*z)*a+(2*x*y-2*z*w)*b+(2*x*z+2*y*w)*c,
            (2*x*y+2*z*w)*a+(1-2*x*x-2*z*z)*b+(2*y*z-2*x*w)*c,
            (2*x*z-2*y*w)*a+(2*y*z+2*x*w)*b+(1-2*x*x-2*y*y)*c]

for filename in ['perspective-camera.glb','orthographic-camera.glb','punctual-light.glb']:
    doc,_ = docs[filename]
    parent,child = doc['nodes'][3:5]
    assert parent['children'] == [4] and 3 in doc['scenes'][doc.get('scene',0)]['nodes']
    q=parent.get('rotation',[0,0,0,1])
    offset=rotate(q,child['translation'])
    eye=[a+b for a,b in zip(parent['translation'],offset)]
    forward=rotate(q,[0,0,-1])
    if filename == 'orthographic-camera.glb':
        assert eye == [0,0,4]
        camera=doc['cameras'][child['camera']]['orthographic']
        close(1/camera['xmag'],0.5); close(0.5/camera['ymag'],0.5)
    else:
        for a,b in zip(eye,[7,3,4]): close(a,b)
        for a,b in zip(forward,[-1,0,0]): close(a,b)
        if filename == 'perspective-camera.glb':
            camera=doc['cameras'][child['camera']]['perspective']
            delta=[a-b for a,b in zip([3,4,4],eye)]
            local=rotate([-q[0],-q[1],-q[2],q[3]],delta)
            close(local[0]/(-local[2]*math.tan(camera['yfov']/2)*camera['aspectRatio']),0)
            close(local[1]/(-local[2]*math.tan(camera['yfov']/2)),0.25)
            assert camera['znear'] == 0.1 and camera['zfar'] == 100
            # A real triangle vertex, transformed by mesh and Assembly parents,
            # lies inside this frustum (camera looks along -X).
            vertex=rotate(doc['nodes'][0]['rotation'],[0.25,1,0])
            world=[vertex[0]+1,vertex[1],vertex[2]]
            local=rotate([-q[0],-q[1],-q[2],q[3]],[a-b for a,b in zip(world,eye)])
            close(local[0]/(-local[2]*2),4.25/12)
            close(local[1]/(-local[2]),-1/3)
        else:
            light=doc['extensions']['KHR_lights_punctual']['lights'][child['extensions']['KHR_lights_punctual']['light']]
            assert light['type'] == 'directional' and light['color'] == [1,0.5,0.25] and light['intensity'] == 3
            normal=rotate(doc['nodes'][0]['rotation'],[0,0,1])
            close(-sum(a*b for a,b in zip(normal,forward)),1)
print('8 attributable GLBs: hierarchy, texture colors, distinct channels, cubic/linear ease, cameras and light verified')
