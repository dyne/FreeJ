#!/usr/bin/env python3
# SPDX-License-Identifier: CC0-1.0
"""Reproduce slide geometry fixtures using only the Python standard library."""
import argparse
import hashlib
import struct
from pathlib import Path


def pdf(objects, trailer=b''):
    data = bytearray(b'%PDF-1.4\n% FreeJ original CC0 slide fixtures\n')
    offsets = [0]
    for number, body in enumerate(objects, 1):
        offsets.append(len(data))
        data.extend(str(number).encode() + b' 0 obj\n' + body + b'\nendobj\n')
    xref = len(data)
    data.extend(f'xref\n0 {len(objects) + 1}\n0000000000 65535 f \n'.encode())
    for offset in offsets[1:]:
        data.extend(f'{offset:010d} 00000 n \n'.encode())
    data.extend(f'trailer\n<< /Size {len(objects) + 1} /Root 1 0 R '.encode()
                + trailer + b' >>\nstartxref\n' + str(xref).encode() + b'\n%%EOF\n')
    return bytes(data)


def mixed():
    # Raw CropBox coordinates stay unrotated; rotation is independent metadata.
    geometries = [(0, 0, 320, 180, 0), (0, 0, 120, 200, 0),
                  (20, 30, 260, 165, 0), (20, 30, 260, 165, 90),
                  (20, 30, 260, 165, 180), (20, 30, 260, 165, 270)]
    objects = [b'<< /Type /Catalog /Pages 2 0 R >>',
               b'<< /Type /Pages /Count 6 /Kids [3 0 R 4 0 R 5 0 R 6 0 R 7 0 R 8 0 R] >>']
    for index, (x, y, right, top, rotation) in enumerate(geometries):
        objects.append((f'<< /Type /Page /Parent 2 0 R /MediaBox [0 0 400 400] '
                        f'/CropBox [{x} {y} {right} {top}] /Rotate {rotation} '
                        f'/Resources << >> /Contents {9 + index} 0 R >>').encode())
    for x, y, right, top, rotation in geometries:
        width, height = right - x, top - y
        # Distinct large corner landmarks in PDF coordinates: BL red, BR green,
        # TL blue, TR yellow. Magenta outside CropBox must never appear.
        # Leave the crop interior unpainted to exercise renderer paper color.
        content = (f'1 0 1 rg 0 0 {x} 400 re f\n'
                   f'{right} 0 {400 - right} 400 re f\n'
                   f'{x} 0 {width} {y} re f\n'
                   f'{x} {top} {width} {400 - top} re f\n')
        for color, px, py in [('1 0 0', x, y), ('0 1 0', x + width * .7, y),
                              ('0 0 1', x, y + height * .7), ('1 1 0', x + width * .7, y + height * .7)]:
            content += f'{color} rg {px:g} {py:g} {width * .3:g} {height * .3:g} re f\n'
        data = content.encode()
        objects.append(b'<< /Length ' + str(len(data)).encode() + b' >>\nstream\n' + data + b'endstream')
    return pdf(objects)


def rc4(key, value):
    # PDF standard security revision 2, solely for a password-required fixture.
    state = list(range(256))
    j = 0
    for i in range(256):
        j = (j + state[i] + key[i % len(key)]) % 256
        state[i], state[j] = state[j], state[i]
    i = j = 0
    out = bytearray()
    for byte in value:
        i = (i + 1) % 256
        j = (j + state[i]) % 256
        state[i], state[j] = state[j], state[i]
        out.append(byte ^ state[(state[i] + state[j]) % 256])
    return bytes(out)


def locked():
    padding = bytes.fromhex('28bf4e5e4e758a4164004e56fffa01082e2e00b6d0683e802f0ca9fe6453697a')
    pad = lambda password: (password + padding)[:32]
    identity = hashlib.md5(b'FreeJ CC0 password fixture').digest()
    owner = rc4(hashlib.md5(pad(b'owner')).digest()[:5], pad(b'slides'))
    key = hashlib.md5(pad(b'slides') + owner + struct.pack('<i', -4) + identity).digest()[:5]
    user = rc4(key, padding)
    objects = [b'<< /Type /Catalog /Pages 2 0 R >>',
               b'<< /Type /Pages /Kids [3 0 R] /Count 1 >>',
               b'<< /Type /Page /Parent 2 0 R /MediaBox [0 0 100 100] /Resources << >> >>',
               (f'<< /Filter /Standard /V 1 /R 2 /O <{owner.hex()}> '
                f'/U <{user.hex()}> /P -4 >>').encode()]
    return pdf(objects, f'/Encrypt 4 0 R /ID [<{identity.hex()}> <{identity.hex()}>]'.encode())


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--check', action='store_true')
    args = parser.parse_args()
    fixtures = {'mixed-slides.pdf': mixed(), 'password-required.pdf': locked(),
                'truncated.pdf': b'%PDF-1.4\n1 0 obj\n<< /Type /Catalog /Pages'}
    for name, data in fixtures.items():
        path = Path(__file__).with_name(name)
        if args.check:
            if path.read_bytes() != data:
                raise SystemExit(f'{name} differs from its source')
        else:
            path.write_bytes(data)
        print(f'{name}: {len(data)} bytes; SHA256 {hashlib.sha256(data).hexdigest()}')


if __name__ == '__main__':
    main()
