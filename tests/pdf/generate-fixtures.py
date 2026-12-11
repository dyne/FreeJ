#!/usr/bin/env python3
# SPDX-License-Identifier: CC0-1.0
"""Generate the original two-page fixture using only Python's standard library."""
import argparse
import hashlib
from pathlib import Path


def two_pages():
    objects = [
        b'<< /Type /Catalog /Pages 2 0 R >>',
        b'<< /Type /Pages /Kids [3 0 R 5 0 R] /Count 2 >>',
        b'<< /Type /Page /Parent 2 0 R /MediaBox [0 0 101 73] /Resources << >> /Contents 4 0 R >>',
        None,
        b'<< /Type /Page /Parent 2 0 R /MediaBox [0 0 79 113] /Resources << >> /Contents 6 0 R >>',
        None,
    ]
    for index, content in [(3, b'1 0 0 rg 0 0 101 73 re f\n'),
                           (5, b'0 0 1 rg 0 0 79 113 re f\n')]:
        objects[index] = (b'<< /Length ' + str(len(content)).encode() + b' >>\nstream\n'
                          + content + b'endstream')
    pdf = bytearray(b'%PDF-1.4\n% FreeJ original public-domain test artwork\n')
    offsets = [0]
    for number, body in enumerate(objects, 1):
        offsets.append(len(pdf))
        pdf.extend(str(number).encode() + b' 0 obj\n' + body + b'\nendobj\n')
    xref = len(pdf)
    pdf.extend(b'xref\n0 7\n0000000000 65535 f \n')
    for offset in offsets[1:]:
        pdf.extend(f'{offset:010d} 00000 n \n'.encode())
    pdf.extend(b'trailer\n<< /Size 7 /Root 1 0 R >>\nstartxref\n'
               + str(xref).encode() + b'\n%%EOF\n')
    return bytes(pdf)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--check', action='store_true', help='Compare the fixture without writing it')
    parser.add_argument('--output', type=Path, default=Path(__file__).with_name('two-pages.pdf'))
    args = parser.parse_args()
    data = two_pages()
    if args.check:
        if args.output.read_bytes() != data:
            raise SystemExit('Fixture differs from its reproducible source')
    else:
        args.output.write_bytes(data)
    print(f'{args.output.name}: {len(data)} bytes; SHA256 {hashlib.sha256(data).hexdigest()}')


if __name__ == '__main__':
    main()
