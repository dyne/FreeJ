#!/usr/bin/env python3
"""Prove the production musl executable's link origin, ELF and one JS result."""
import datetime
import hashlib
import json
import os
from pathlib import Path
import re
import shlex
import subprocess
import sys
from musl_link_map import inspect_bundle_map
from musl_inputs import portable_sdk_identity
from mozjs_sdk import library

build, engine, sdk, bundle = (Path(p).resolve() for p in sys.argv[1:])
binary, link_map = build / 'src/freej', build / 'src/freej.map'
name = library()
proof = json.loads((engine / 'stage/share' / name / 'provenance.json').read_text())
archive = (engine / 'stage/lib' / f'lib{name}.a').resolve()
sdk_archive = sdk / 'x86_64-linux-musl/lib' / archive.name
bundle_archive = bundle / 'lib/libfrei0r-bundle-static.a'
sdk_bundle = sdk / 'x86_64-linux-musl/lib/libfrei0r-bundle-static.a'
bundle_proof = json.loads((bundle / 'provenance.json').read_text())

def sha(path):
    with path.open('rb') as stream:
        return hashlib.file_digest(stream, 'sha256').hexdigest()

assert sha(archive) == proof['archive_sha256'], 'engine digest changed'
assert sha(bundle_archive) == bundle_proof['files']['lib/libfrei0r-bundle-static.a'], 'bundle digest changed'
assert portable_sdk_identity(bundle_proof['sdk']) == portable_sdk_identity(proof['sdk']), 'engine/bundle SDK mismatch'

def inspect_map(text):
    assert not re.search(re.escape(str(sdk_archive)) + r'\(', text), 'SDK engine member linked'
    lines = text.splitlines()
    for i, line in enumerate(lines[:-1]):
        if line.strip() == '.text._Z13JS_NewContextjP9JSRuntime':
            match = re.search(re.escape(str(archive)) + r'\(([^)]+)\)', lines[i + 1])
            if match:
                return {'symbol': 'JS_NewContext(unsigned int, JSRuntime*)',
                        'member': match[1], 'archive': str(archive), 'map_line': i + 2}
    raise AssertionError('missing staged archive attribution for JS_NewContext')

text = link_map.read_text()
if '#define FREEJ_WITH_BLENDER 1' in (build / 'config.h').read_text().splitlines():
    assert re.search(r'libRay[.]a\(Ray[.]cpp[.]o\)', text), 'missing Ray renderer from musl binary'
    assert not re.search(r'(EglContext|GLRenderer|Renderer(?:VK|DX|Mtl))[.]cpp[.]o', text), (
        'graphics backend objects leaked into the CPU Blender binary')
origin = inspect_map(text)
bundle_origin = inspect_bundle_map(text, bundle_archive, sdk_bundle)
for control in ['', text.replace(str(archive), str(sdk_archive))]:
    try:
        inspect_map(control)
    except AssertionError:
        pass
    else:
        raise AssertionError('missing/wrong archive trace accepted')
for control in ['', text.replace(str(bundle_archive), str(sdk_bundle))]:
    try:
        inspect_bundle_map(control, bundle_archive, sdk_bundle)
    except AssertionError:
        pass
    else:
        raise AssertionError('missing/wrong frei0r archive trace accepted')
# The merged engine appears once in the actual executable's link statement.
ninja = (build / 'build.ninja').read_text()
block = ninja.split('build src/freej: CXX_EXECUTABLE_LINKER', 1)[1].split('\n\n', 1)[0]
link_statement = re.search(r'(?m)^  LINK_LIBRARIES = (.*)$', block)
assert link_statement and link_statement[1].count(str(archive)) == 1, 'merged engine linked more than once'
assert link_statement[1].count(str(bundle_archive)) == 1, 'portable bundle not linked exactly once'
if '#define WITH_LUNASVG 1' in (build / 'config.h').read_text().splitlines():
    inputs = [build / value for value in shlex.split(link_statement[1])]
    for path in (build / 'lunasvg/liblunasvg.a', build / 'lunasvg/plutovg/libplutovg.a'):
        selected = [value.resolve() for value in inputs if value.name == path.name]
        assert selected == [path], f'{path.name} did not resolve once to the pinned renderer: {selected}'
        assert f'{path.relative_to(build)}(' in text, f'No linked member from {path}'
target_archives = sorted({str((build / value).resolve())
                          for value in re.findall(r'(?m)^LOAD (.+\.a)$', text)})
pdf_archives = set()
if '#define WITH_PDF 1' in (build / 'config.h').read_text().splitlines():
    cache = dict(line.split('=', 1) for line in (build / 'CMakeCache.txt').read_text().splitlines()
                 if '=' in line and not line.startswith(('#', '//')))
    pdf_stage = Path(cache['FREEJ_PDF_SDK:PATH']).resolve()
    pdf_proof = json.loads((pdf_stage / 'manifest.json').read_text())
    for name in ('poppler-cpp', 'poppler', 'jpeg'):
        path = pdf_stage / f'lib/lib{name}.a'
        assert sha(path) == pdf_proof['files'][f'lib/lib{name}.a'], name
        assert str(path) in target_archives and f'{path}(' in text, f'No PDF archive origin: {name}'
        pdf_archives.add(path)
for value in target_archives:
    path = Path(value).resolve()
    assert (path.is_relative_to(sdk) or path.is_relative_to(engine / 'stage')
            or path.is_relative_to(build) or path == bundle_archive or path in pdf_archives), value
elf = {}
for option in ['-hW', '-lW', '-dW']:
    elf[option] = subprocess.check_output(['readelf', option, str(binary)], text=True)
    (build / ('freej.readelf' + option + '.txt')).write_text(elf[option])
assert 'Advanced Micro Devices X86-64' in elf['-hW'], 'wrong ELF machine'
assert not re.search(r'^\s*INTERP\s', elf['-lW'], re.M), 'ELF has interpreter'
assert '(NEEDED)' not in elf['-dW'], 'ELF has dynamic dependency'
smoke = build / 'smoke'
smoke.mkdir(exist_ok=True)
home = smoke / 'empty-home'
home.mkdir(exist_ok=True)
script = smoke / 'evaluation.js'
marker = 'FREEJ_SOURCE_BUILT_MUSL_JS_42'
script.write_text('const value = [6, 7].reduce((a, b) => a * b, 1);\n'
                  'if (value !== 42) throw new Error("musl JS evaluation failed");\n'
                  'echo("' + marker + '");\nquit();\n')
binary_sha = sha(binary)
command = [str(binary), '-j', str(script)]
start = datetime.datetime.now(datetime.timezone.utc).isoformat()
result = subprocess.run(command, cwd=smoke,
                        env=os.environ | {'HOME': str(home), 'SDL_VIDEODRIVER': 'dummy', 'SDL_AUDIODRIVER': 'dummy'},
                        capture_output=True, text=True, timeout=30)
end = datetime.datetime.now(datetime.timezone.utc).isoformat()
(smoke / 'stdout.txt').write_text(result.stdout)
(smoke / 'stderr.txt').write_text(result.stderr)
assert result.returncode == 1, 'unexpected startup-script quit status: ' + str(result.returncode)
assert result.stdout.splitlines().count(marker) == 1, result.stdout + result.stderr
assert sha(binary) == binary_sha and sha(archive) == proof['archive_sha256'], 'tested bytes changed'
# Render through the exact release CLI, then compare independently decoded
# RGB bytes against the known built-in inversion of two uniform input frames.
raw, movie, output = smoke / 'source.rgb', smoke / 'source.mkv', smoke / 'inverted.mkv'
raw.write_bytes(bytes([24, 80, 160]) * (16 * 16 * 2))
subprocess.run(['ffmpeg', '-v', 'error', '-y', '-f', 'rawvideo', '-pixel_format', 'rgb24',
                '-video_size', '16x16', '-framerate', '25', '-i', str(raw), '-c:v', 'ffv1',
                '-pix_fmt', 'bgr0', '-threads', '1', str(movie)], check=True)
q = lambda num, den=1: {'num': num, 'den': den}
project = smoke / 'invert.json'
project.write_text(json.dumps({'format': 'freej-edit', 'version': 2, 'id': 'musl-proof', 'revision': 1,
    'assets': [{'id': 'asset', 'path': movie.name}], 'tracks': [{'id': 'video', 'kind': 'video'}],
    'clips': [{'id': 'clip', 'asset': 'asset', 'track': 'video', 'stream': 0, 'at': q(0),
               'range': {'unit': 'frames', 'start': 0, 'end': 2}, 'fade_in': q(0), 'fade_out': q(0),
               'transform': {'fit': 'fit', 'rotation': 0, 'crop': None}}],
    'canvas': {'width': 16, 'height': 16}, 'cadence': q(25), 'audio': {'sample_rate': 48000, 'channels': 2},
    'effects': [{'id': 'invert', 'plugin': 'builtin:invert0r', 'bypass': False, 'parameters': {}}]}))
render_command = [str(binary), 'edit', 'render', str(project), '-o', str(output), '--json']
output.unlink(missing_ok=True)  # Only this check's owned output, for repeatable proofs.
render_start = datetime.datetime.now(datetime.timezone.utc).isoformat()
render = subprocess.run(render_command, cwd=smoke, env=os.environ | {'HOME': str(home)},
                        capture_output=True, text=True, timeout=60)
render_end = datetime.datetime.now(datetime.timezone.utc).isoformat()
(smoke / 'render.stdout.txt').write_text(render.stdout)
(smoke / 'render.stderr.txt').write_text(render.stderr)
assert render.returncode == 0, render.stdout + render.stderr
pixels = subprocess.check_output(['ffmpeg', '-v', 'error', '-i', str(output), '-pix_fmt', 'rgb24',
                                  '-fps_mode', 'passthrough', '-f', 'rawvideo', '-'])
assert pixels == bytes([231, 175, 95]) * (16 * 16 * 2), 'built-in filter render pixels differ'
(smoke / 'inverted.rgb').write_bytes(pixels)
# A patch constructs instances while repeatedly loading the shipping catalog.
# Construction must not invalidate metadata retained by the native facade.
patch = smoke / 'effects-patch.json'
patch.write_text(json.dumps({'format': 'freej-edit-patch', 'version': 1,
    'expected_revision': 1, 'operations': [
        {'op': 'add_effect', 'id': 'brightness', 'value': {'id': 'brightness',
         'plugin': 'builtin:brightness', 'bypass': False, 'parameters': {}}},
        {'op': 'update_effect', 'id': 'brightness', 'value': {'id': 'brightness',
         'plugin': 'builtin:brightness', 'bypass': False, 'parameters': {
             'p1': {'value': 0.75, 'interpolation': 'hold', 'keys': []}}}}]}))
project_sha = sha(project)
patch_command = [str(binary), 'edit', 'patch', str(project), '--patch', str(patch), '--dry-run', '--json']
patched = subprocess.run(patch_command, cwd=smoke, env=os.environ | {'HOME': str(home)},
                         capture_output=True, text=True, timeout=60)
(smoke / 'patch.stdout.txt').write_text(patched.stdout)
(smoke / 'patch.stderr.txt').write_text(patched.stderr)
assert patched.returncode == 0, patched.stdout + patched.stderr
assert json.loads(patched.stdout)['ok'] and sha(project) == project_sha, 'patch dry-run failed or changed input'
assert sha(binary) == binary_sha and sha(bundle_archive) == bundle_proof['files']['lib/libfrei0r-bundle-static.a'], 'rendered bytes changed'
report = {'binary': str(binary), 'binary_sha256': binary_sha,
          'engine_sha256': proof['archive_sha256'], 'origin': origin,
          'map': str(link_map), 'map_sha256': sha(link_map),
          'sdk_engine_members': 0, 'target_archives': {p: sha(Path(p)) for p in target_archives},
          'bundle': {'archive': str(bundle_archive), 'sha256': sha(bundle_archive),
                     'provenance_sha256': sha(bundle / 'provenance.json'), 'members': bundle_origin,
                     'sdk_bundle_members': 0},
          'render': {'command': render_command, 'exit': render.returncode, 'frames': 2,
                     'startUTC': render_start, 'endUTC': render_end, 'input_sha256': sha(movie),
                     'project_sha256': sha(project), 'output_sha256': sha(output),
                     'rgb_sha256': sha(smoke / 'inverted.rgb'), 'rgb_bytes': len(pixels)},
          'elf': {'x86_64': True, 'interpreter': False, 'needed': False},
          'patch': {'command': patch_command, 'exit': patched.returncode,
                    'patch_sha256': sha(patch), 'project_unchanged': True,
                    'stdout_sha256': sha(smoke / 'patch.stdout.txt')},
          'evaluation': {'command': command, 'cwd': str(smoke), 'startUTC': start,
                         'endUTC': end, 'exit': result.returncode, 'expectedExit': 1,
                         'marker': marker, 'invocations': 1,
                         'script_sha256': sha(script), 'stdout_sha256': sha(smoke / 'stdout.txt'),
                         'stderr_sha256': sha(smoke / 'stderr.txt')}}
(build / 'musl-proof.json').write_text(json.dumps(report, indent=2) + '\n')
print('musl production proof: 13 checks passed; portable archive origin, repeated-catalog patch and 2 exact inverted frames; JS marker=' + marker + '; startup quit=1')
print('engine=' + proof['archive_sha256'] + ' binary=' + binary_sha)
print('JS_NewContext supplied by ' + str(archive) + '(' + origin['member'] + ')')
