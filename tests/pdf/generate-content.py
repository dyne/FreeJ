#!/usr/bin/env python3
# SPDX-License-Identifier: CC0-1.0
"""Build a self-contained slide-content PDF from checked, licensed assets."""
import argparse
import hashlib
from pathlib import Path
import subprocess
import zlib

import importlib.util

ROOT = Path(__file__).resolve().parent
spec = importlib.util.spec_from_file_location('slide_geometry', ROOT / 'generate-slides.py')
geometry = importlib.util.module_from_spec(spec)
spec.loader.exec_module(geometry)
pdf = geometry.pdf


def stream(data, attributes=b''):
    return b'<< /Length ' + str(len(data)).encode() + b' ' + attributes + b' >>\nstream\n' + data + b'\nendstream'


def jpeg_source():
    # Original 16x16 four-color artwork, no third-party image inputs.
    return b'P6\n16 16\n255\n' + bytes(channel for y in range(16) for x in range(16)
        for channel in [(240, 16, 16), (16, 240, 16), (16, 16, 240), (240, 240, 16)][(y // 8) * 2 + x // 8])


def content():
    jpeg = (ROOT / 'assets/quadrants.jpg').read_bytes()
    font = (ROOT / 'assets/DejaVuSans.ttf').read_bytes()
    if hashlib.sha256(font).hexdigest() != '57f73e11f51999432bf7ab22ce55b6f945d5eca1bf824404cfa9ec2e3718c84e':
        raise SystemExit('Unexpected font bytes')
    objects = [b'<< /Type /Catalog /Pages 2 0 R >>',
        b'<< /Type /Pages /Count 3 /Kids [3 0 R 4 0 R 5 0 R] >>']
    for page, (width, height) in enumerate([(320, 180), (180, 320), (400, 225)]):
        objects.append((f'<< /Type /Page /Parent 2 0 R /MediaBox [0 0 {width} {height}] '
            f'/Resources << /XObject << /J 9 0 R /L 10 0 R >> /Font << /F1 12 0 R >> >> '
            f'/Contents {6 + page} 0 R >>').encode())
    for page, (width, height) in enumerate([(320, 180), (180, 320), (400, 225)]):
        commands = (f'q {width / 320:g} 0 0 {height / 180:g} 0 0 cm\n'
            'q 121.6 0 0 75.6 25.6 86.4 cm /J Do Q\n'
            'q 112 0 0 75.6 176 86.4 cm /L Do Q\n'
            # Orange vector rectangle overlaps the JPEG and crosses its quadrants.
            '1 .5 0 rg 80 102.6 64 21.6 re f\n'
            '0 0 0 rg BT /F1 36 Tf 26 20 Td (HI) Tj ET\n')
        # A distinct bottom-right vector swatch identifies each actual slide.
        commands += [('1 0 0', 'FIRST'), ('0 1 0', 'PORTRAIT'), ('0 0 1', 'LAST')][page][0] + ' rg 240 18 48 36 re f\nQ\n'
        objects.append(stream(commands.encode()))
    objects.append(stream(jpeg, b'/Type /XObject /Subtype /Image /Width 16 /Height 16 /ColorSpace /DeviceRGB /BitsPerComponent 8 /Filter /DCTDecode'))
    # Lossless cyan pixels with 0/25/50/100 percent opacity, over blank paper.
    objects.append(stream(zlib.compress(bytes([0, 128, 255] * 8)), b'/Type /XObject /Subtype /Image /Width 4 /Height 2 /ColorSpace /DeviceRGB /BitsPerComponent 8 /Filter /FlateDecode /SMask 11 0 R /Interpolate false'))
    objects.append(stream(zlib.compress(bytes([0, 64, 128, 255] * 2)), b'/Type /XObject /Subtype /Image /Width 4 /Height 2 /ColorSpace /DeviceGray /BitsPerComponent 8 /Filter /FlateDecode /Interpolate false'))
    objects.append(b'<< /Type /Font /Subtype /TrueType /BaseFont /DejaVuSans /FirstChar 72 /LastChar 73 /Widths [752 295] /Encoding /WinAnsiEncoding /FontDescriptor 13 0 R >>')
    objects.append(b'<< /Type /FontDescriptor /FontName /DejaVuSans /Flags 32 /FontBBox [-1021 -463 1793 1232] /ItalicAngle 0 /Ascent 928 /Descent -236 /CapHeight 729 /StemV 80 /FontFile2 14 0 R >>')
    objects.append(stream(zlib.compress(font), f'/Filter /FlateDecode /Length1 {len(font)}'.encode()))
    return pdf(objects)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--check', action='store_true')
    parser.add_argument('--regenerate-jpeg', action='store_true', help='Requires FFmpeg; ordinary PDF regeneration does not')
    args = parser.parse_args()
    if args.regenerate_jpeg:
        subprocess.run(['ffmpeg', '-hide_banner', '-loglevel', 'error', '-f', 'image2pipe', '-vcodec', 'ppm', '-i', 'pipe:0',
            '-frames:v', '1', '-c:v', 'mjpeg', '-q:v', '1', '-pix_fmt', 'yuvj444p', '-threads', '1', '-y', str(ROOT / 'assets/quadrants.jpg')], input=jpeg_source(), check=True)
    data = content()
    target = ROOT / 'content-slides.pdf'
    if args.check:
        if target.read_bytes() != data:
            raise SystemExit('Content fixture differs from its source')
    else:
        target.write_bytes(data)
    print(f'{target.name}: {len(data)} bytes; SHA256 {hashlib.sha256(data).hexdigest()}')


if __name__ == '__main__':
    main()
