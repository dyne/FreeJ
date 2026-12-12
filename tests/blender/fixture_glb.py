"""Small standard-library GLB fixture reader (independent of the playback backend)."""
import json
import struct


def read(path):
    data = path.read_bytes()
    assert struct.unpack_from('<III', data) == (0x46546c67, 2, len(data))
    size, kind = struct.unpack_from('<II', data, 12)
    assert kind == 0x4e4f534a
    doc = json.loads(data[20:20+size])
    offset = 20 + size
    count, kind = struct.unpack_from('<II', data, offset)
    assert kind == 0x004e4942 and offset + 8 + count == len(data)
    return doc, data[offset+8:]


def write(path, doc, binary):
    meta = json.dumps(doc, separators=(',', ':'), ensure_ascii=False).encode()
    meta += b' ' * (-len(meta) % 4)
    binary += b'\0' * (-len(binary) % 4)
    path.write_bytes(struct.pack('<III', 0x46546c67, 2, 28+len(meta)+len(binary)) +
                     struct.pack('<II', len(meta), 0x4e4f534a) + meta +
                     struct.pack('<II', len(binary), 0x004e4942) + binary)


def accessor(doc, binary, index):
    a = doc['accessors'][index]
    v = doc['bufferViews'][a['bufferView']]
    fmt = {5126: 'f', 5125: 'I', 5123: 'H', 5121: 'B'}[a['componentType']]
    width = {'SCALAR': 1, 'VEC2': 2, 'VEC3': 3, 'VEC4': 4}[a['type']]
    item = struct.Struct('<' + fmt * width)
    start = v.get('byteOffset', 0) + a.get('byteOffset', 0)
    stride = v.get('byteStride', item.size)
    return [item.unpack_from(binary, start + i*stride) for i in range(a['count'])]
