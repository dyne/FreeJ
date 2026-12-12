#!/usr/bin/env python3
"""Generate original FreeJ GLB fixtures; no upstream model assets are copied."""
import copy
import json
from pathlib import Path
import struct
import subprocess
import zlib

root = Path(__file__).resolve().parent
def chunk(kind, data):
    return struct.pack('>I', len(data)) + kind + data + struct.pack('>I', zlib.crc32(kind + data))
png = b'\x89PNG\r\n\x1a\n' + chunk(b'IHDR', struct.pack('>IIBBBBB', 1, 1, 8, 6, 0, 0, 0)) + chunk(b'IDAT', zlib.compress(b'\x00\xff\xff\xff\xff')) + chunk(b'IEND', b'')
jpeg = subprocess.run(['ffmpeg', '-v', 'error', '-f', 'lavfi', '-i', 'color=white:s=2x2', '-frames:v', '1', '-c:v', 'mjpeg', '-threads', '1', '-f', 'image2pipe', '-'], check=True, stdout=subprocess.PIPE).stdout
positions = struct.pack('<9f', -.8, .15, 0, .8, .15, 0, 0, .9, 0)
uv = struct.pack('<6f', 0, 0, 1, 0, .5, 1)
base = {
    'asset': {'version': '2.0', 'generator': 'FreeJ original playback fixture'},
    'scene': 0, 'scenes': [{'nodes': [0]}], 'nodes': [{'name': 'Triangle', 'mesh': 0}],
    'meshes': [{'primitives': [{'attributes': {'POSITION': 0, 'TEXCOORD_0': 1}, 'material': 0}]}],
    'materials': [{'extensions': {'KHR_materials_unlit': {}}, 'alphaMode': 'BLEND', 'doubleSided': True,
                   'pbrMetallicRoughness': {'baseColorFactor': [1, 0, 0, .5]}}],
    'extensionsUsed': ['KHR_materials_unlit'],
    'bufferViews': [{'buffer': 0, 'byteOffset': 0, 'byteLength': len(positions)},
                    {'buffer': 0, 'byteOffset': len(positions), 'byteLength': len(uv)}],
    'accessors': [{'bufferView': 0, 'componentType': 5126, 'count': 3, 'type': 'VEC3', 'min': [-.8,.15,0], 'max': [.8,.9,0]},
                  {'bufferView': 1, 'componentType': 5126, 'count': 3, 'type': 'VEC2'}],
}
def write(name, document, binary):
    document['buffers'] = [{'byteLength': len(binary)}]
    data = json.dumps(document, sort_keys=True, separators=(',', ':')).encode()
    data += b' ' * (-len(data) % 4)
    binary += b'\x00' * (-len(binary) % 4)
    body = struct.pack('<II', len(data), 0x4e4f534a) + data + struct.pack('<II', len(binary), 0x004e4942) + binary
    (root / name).write_bytes(struct.pack('<III', 0x46546c67, 2, 12 + len(body)) + body)
write('triangle.glb', copy.deepcopy(base), positions + uv)
for name, image, mime in [('png', png, 'image/png'), ('jpeg', jpeg, 'image/jpeg')]:
    doc = copy.deepcopy(base)
    doc['bufferViews'].append({'buffer': 0, 'byteOffset': len(positions + uv), 'byteLength': len(image)})
    doc['images'] = [{'bufferView': 2, 'mimeType': mime}]
    doc['textures'] = [{'source': 0}]
    doc['materials'][0]['pbrMetallicRoughness']['baseColorTexture'] = {'index': 0}
    write(name + '.glb', doc, positions + uv + image)
doc = copy.deepcopy(base)
doc['bufferViews'][0]['extensions'] = {'EXT_meshopt_compression': {'buffer': 0, 'byteOffset': 0, 'byteLength': len(positions), 'byteStride': 12, 'count': 3, 'mode': 'ATTRIBUTES'}}
write('meshopt.glb', doc, positions + uv)
print('4 original GLB fixtures generated')
