#!/usr/bin/env python3
"""Prove the production musl executable's link origin, ELF and one JS result."""
import datetime
import hashlib
import json
import os
from pathlib import Path
import re
import subprocess
import sys

build, engine, sdk = (Path(p).resolve() for p in sys.argv[1:])
binary, link_map = build / 'src/freej', build / 'src/freej.map'
proof = json.loads((engine / 'stage/share/mozjs-161/provenance.json').read_text())
archive = (engine / 'stage/lib/libmozjs-161.a').resolve()
sdk_archive = sdk / 'x86_64-linux-musl/lib/libmozjs-161.a'

def sha(path):
    with path.open('rb') as stream:
        return hashlib.file_digest(stream, 'sha256').hexdigest()

assert sha(archive) == proof['archive_sha256'], 'engine digest changed'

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
origin = inspect_map(text)
for control in ['', text.replace(str(archive), str(sdk_archive))]:
    try:
        inspect_map(control)
    except AssertionError:
        pass
    else:
        raise AssertionError('missing/wrong archive trace accepted')
# The merged engine appears once in the actual executable's link statement.
ninja = (build / 'build.ninja').read_text()
block = ninja.split('build src/freej: CXX_EXECUTABLE_LINKER', 1)[1].split('\n\n', 1)[0]
link_statement = re.search(r'(?m)^  LINK_LIBRARIES = (.*)$', block)
assert link_statement and link_statement[1].count(str(archive)) == 1, 'merged engine linked more than once'
target_archives = sorted(set(re.findall(r'(?m)^LOAD (/.+\.a)$', text)))
for value in target_archives:
    path = Path(value).resolve()
    assert path.is_relative_to(sdk) or path.is_relative_to(engine / 'stage') or path.is_relative_to(build), value
elf = {}
for option in ['-hW', '-lW', '-dW']:
    elf[option] = subprocess.check_output(['readelf', option, str(binary)], text=True)
    (build / ('freej.readelf' + option + '.txt')).write_text(elf[option])
assert 'Advanced Micro Devices X86-64' in elf['-hW'], 'wrong ELF machine'
assert not re.search(r'^\s*INTERP\s', elf['-lW'], re.M), 'ELF has interpreter'
assert '(NEEDED)' not in elf['-dW'], 'ELF has dynamic dependency'
smoke = build / 'smoke'
smoke.mkdir()
script = smoke / 'evaluation.js'
marker = 'FREEJ_SOURCE_BUILT_MUSL_JS_42'
script.write_text('const value = [6, 7].reduce((a, b) => a * b, 1);\n'
                  'if (value !== 42) throw new Error("musl JS evaluation failed");\n'
                  'echo("' + marker + '");\nquit();\n')
binary_sha = sha(binary)
command = [str(binary), '-j', str(script)]
start = datetime.datetime.now(datetime.timezone.utc).isoformat()
result = subprocess.run(command, cwd=smoke,
                        env=os.environ | {'SDL_VIDEODRIVER': 'dummy', 'SDL_AUDIODRIVER': 'dummy'},
                        capture_output=True, text=True, timeout=30)
end = datetime.datetime.now(datetime.timezone.utc).isoformat()
(smoke / 'stdout.txt').write_text(result.stdout)
(smoke / 'stderr.txt').write_text(result.stderr)
assert result.returncode == 1, 'unexpected startup-script quit status: ' + str(result.returncode)
assert result.stdout.splitlines().count(marker) == 1, result.stdout + result.stderr
assert sha(binary) == binary_sha and sha(archive) == proof['archive_sha256'], 'tested bytes changed'
report = {'binary': str(binary), 'binary_sha256': binary_sha,
          'engine_sha256': proof['archive_sha256'], 'origin': origin,
          'map': str(link_map), 'map_sha256': sha(link_map),
          'sdk_engine_members': 0, 'target_archives': {p: sha(Path(p)) for p in target_archives},
          'elf': {'x86_64': True, 'interpreter': False, 'needed': False},
          'evaluation': {'command': command, 'cwd': str(smoke), 'startUTC': start,
                         'endUTC': end, 'exit': result.returncode, 'expectedExit': 1,
                         'marker': marker, 'invocations': 1,
                         'script_sha256': sha(script), 'stdout_sha256': sha(smoke / 'stdout.txt'),
                         'stderr_sha256': sha(smoke / 'stderr.txt')}}
(build / 'musl-proof.json').write_text(json.dumps(report, indent=2) + '\n')
print('musl production proof: 8 checks passed; JS marker=' + marker + '; startup quit=1')
print('engine=' + proof['archive_sha256'] + ' binary=' + binary_sha)
print('JS_NewContext supplied by ' + str(archive) + '(' + origin['member'] + ')')
