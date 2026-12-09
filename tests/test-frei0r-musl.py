#!/usr/bin/env python3
"""Verify the portable stage bytes and identity against the source-built engine."""
import json
from pathlib import Path
import sys

from musl_inputs import inputs, portable_sdk_identity, sha256
from mozjs_sdk import library

stage, engine = (Path(value).resolve() for value in sys.argv[1:3])
proof = json.loads((stage / 'provenance.json').read_text())
manifest = json.loads((stage / 'manifest.json').read_text())
catalog = json.loads((stage / 'plugins.json').read_text())
omissions = json.loads((stage / 'omissions.json').read_text())
assert proof['source'] == inputs()['frei0r']
assert proof['bundle_profile'] == 'all' and proof['cairo'] is True
engine_proof = json.loads((engine / 'stage/share' / library() / 'provenance.json').read_text())
assert portable_sdk_identity(proof['sdk']) == portable_sdk_identity(engine_proof['sdk'])
assert all(proof['sdk'][key] == value for key, value in inputs()['sdk'].items())
assert all(sha256(stage / path) == digest for path, digest in proof['files'].items())
assert all(sha256(path) == digest for path, digest in proof['sdk']['compilers'].items())
ids = {plugin['id'] for plugin in catalog['plugins']}
assert len(ids) == manifest['plugin_count'] == len(catalog['plugins'])
assert {'cairoblend', 'cairogradient', 'cairoaffineblend', 'brightness', 'invert0r'} <= ids
excluded = {name for names in omissions.values() for name in names}
assert excluded == {'facebl0r', 'facedetect', 'rgbparade', 'scale0tilt', 'vectorscope', 'shadert0y'}
assert not ids & excluded
for path in ('lib/libfrei0r-bundle-static.a', 'include/frei0r.h', 'include/frei0r/bundle.h',
             'lib/pkgconfig/frei0r-bundle.pc', 'share/licenses/frei0r/COPYING',
             'share/licenses/dyne-musl/cairo/COPYING'):
    assert (stage / path).is_file(), path
if len(sys.argv) == 4:
    assert json.loads(Path(sys.argv[3]).read_text()) == proof['sdk']
print(f'portable stage: 8 checks passed; {len(ids)} plugins, 6 omissions; SDK matches engine'
      + (' and FreeJ' if len(sys.argv) == 4 else ''))
