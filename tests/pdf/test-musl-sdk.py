#!/usr/bin/env python3
"""Negative controls against a real qualified PDF overlay, not mock libraries."""
import importlib.util
import json
from pathlib import Path
import shutil
import sys
import tempfile

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
spec = importlib.util.spec_from_file_location('pdf_sdk', Path(__file__).resolve().parents[1] / 'pdf-musl-sdk.py')
sdk = importlib.util.module_from_spec(spec)
spec.loader.exec_module(sdk)
stage, cc, cxx, target = sys.argv[1:]
stage, target = Path(stage).resolve(), Path(target).resolve()
sdk.verify(stage, cc, cxx, target)
checks = 1
with tempfile.TemporaryDirectory(prefix='pdf-sdk-controls-') as name:
    copy = Path(name) / 'stage'
    shutil.copytree(stage, copy)
    original = (copy / 'manifest.json').read_text()
    def rejected(reason):
        global checks
        try:
            sdk.verify(copy, cc, cxx, target)
        except (ValueError, KeyError, OSError):
            checks += 1
        else:
            raise AssertionError('accepted ' + reason)
    for field in ('lock_sha256', 'toolchain_sha256', 'flags'):
        proof = json.loads(original)
        proof[field] = 'invalid'
        (copy / 'manifest.json').write_text(json.dumps(proof))
        rejected(field)
    proof = json.loads(original)
    proof['sdk']['compilers'] = {}
    (copy / 'manifest.json').write_text(json.dumps(proof))
    rejected('compiler identity')
    (copy / 'manifest.json').write_text(original)
    archive = copy / 'lib/libjpeg.a'
    with archive.open('r+b') as output:
        output.write(b'BROKEN!!')
    rejected('changed JPEG archive')
    shutil.copyfile(stage / 'lib/libjpeg.a', archive)
    header = copy / 'include/poppler/cpp/poppler-document.h'
    header.unlink()
    header.symlink_to(stage / 'include/poppler/cpp/poppler-document.h')
    rejected('header escaping stage')
print(f'PDF SDK integrity: {checks} checks passed (real stage plus 6 negative controls)')
