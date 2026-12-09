#!/usr/bin/env python3
"""Install the musl SDK, link a standalone pixel consumer and reject a missing stage."""
import json
import os
from pathlib import Path
import re
import shlex
import shutil
import subprocess
import sys

from mozjs_sdk import library
from musl_inputs import sha256
from musl_link_map import inspect_bundle_map

build, engine, sdk, bundle = (Path(value).resolve() for value in sys.argv[1:])
repo = Path(__file__).resolve().parents[1]
evidence = build / 'sdk-proof'
evidence.mkdir(exist_ok=True)
prefix = evidence / 'install'
commands = []


def run(command, name, env=None):
    command = list(map(str, command))
    result = subprocess.run(command, env=env, capture_output=True, text=True, timeout=120)
    (evidence / (name + '.stdout.txt')).write_text(result.stdout)
    (evidence / (name + '.stderr.txt')).write_text(result.stderr)
    commands.append({'command': command, 'exit': result.returncode, 'log': name})
    assert result.returncode == 0, result.stdout[-2000:] + result.stderr[-2000:]
    return result.stdout.strip()


run(['cmake', '--install', build, '--prefix', prefix], 'install')
pc = (prefix / 'lib/pkgconfig/freej.pc').read_text()
assert str(bundle) not in pc, 'installed freej.pc leaks the original portable prefix'
for header in ['frei0r.h', 'frei0r/bundle.h']:
    assert (prefix / 'include/freej' / header).read_bytes() == (bundle / 'include' / header).read_bytes()
installed_archive = prefix / 'lib/freej-sdk/libfrei0r-bundle-static.a'
assert sha256(installed_archive) == sha256(bundle / 'lib/libfrei0r-bundle-static.a')
name = library()
assert sha256(prefix / 'lib/freej-sdk' / f'lib{name}-static.a') == sha256(engine / 'stage/lib' / f'lib{name}.a')
env = os.environ | {'PKG_CONFIG_PATH': '', 'PKG_CONFIG_SYSROOT_DIR': '',
                    'PKG_CONFIG_LIBDIR': str(prefix / 'lib/pkgconfig')}
normal = run(['pkg-config', '--cflags', '--libs', 'freej'], 'pkg-config', env)
static = run(['pkg-config', '--static', '--cflags', '--libs', 'freej'], 'pkg-config-static', env)
assert normal == static, 'normal and static SDK flags disagree'
cflags = shlex.split(run(['pkg-config', '--cflags', 'freej'], 'cflags', env))
libs = shlex.split(run(['pkg-config', '--libs', 'freej'], 'libs', env))
cxx = sdk / 'gcc-musl/bin/x86_64-linux-musl-g++'
source = repo / 'tests/frei0r-sdk-consumer.cpp'
compiler = [cxx]
if cache := shutil.which('ccache'):
    compiler.insert(0, cache)
obj, executable, link_map = (evidence / name for name in ['consumer.o', 'consumer', 'consumer.map'])
run([*compiler, '-std=c++20', '-DNDEBUG', *cflags, '-c', source, '-o', obj], 'compile')
run([cxx, obj, '-Wl,-Map=' + str(link_map), *libs, '-o', executable], 'link')
text = link_map.read_text()
members = inspect_bundle_map(text, installed_archive, sdk / 'x86_64-linux-musl/lib/libfrei0r-bundle-static.a')
for raw in re.findall(r'(?m)^LOAD (/.+\.a)$', text):
    path = Path(raw).resolve()
    assert path.is_relative_to(prefix) or path.is_relative_to(sdk), raw
elf = run(['readelf', '-hW', '-lW', '-dW', executable], 'readelf')
assert 'Advanced Micro Devices X86-64' in elf and '(NEEDED)' not in elf and not re.search(r'^\s*INTERP\s', elf, re.M)
home = evidence / 'empty-home'
home.mkdir(exist_ok=True)
output = run([executable], 'pixels', os.environ | {'HOME': str(home), 'SDL_VIDEODRIVER': 'dummy'})
assert 'installed bundle Invert0r: 128 BGRA pixels verified' in output
# Remove only this run's owned staged archive, restoring it even if the build
# assertion fails. An SDK archive with the same name must not satisfy the link.
archive = bundle / 'lib/libfrei0r-bundle-static.a'
backup = archive.with_suffix('.a.missing-stage-test')
assert not backup.exists()
digest, binary_digest = sha256(archive), sha256(build / 'src/freej')
archive.rename(backup)
try:
    result = subprocess.run(['cmake', '--build', str(build), '--parallel', '1', '--target', 'freej'],
                            capture_output=True, text=True, timeout=60)
    (evidence / 'missing-stage.stdout.txt').write_text(result.stdout)
    (evidence / 'missing-stage.stderr.txt').write_text(result.stderr)
    assert result.returncode != 0 and archive.name in result.stdout + result.stderr, result
    commands.append({'command': ['cmake', '--build', str(build), '--parallel', '1', '--target', 'freej'],
                     'exit': result.returncode, 'expected': 'nonzero, missing staged archive', 'log': 'missing-stage'})
finally:
    backup.rename(archive)
assert sha256(archive) == digest and sha256(build / 'src/freej') == binary_digest
run(['cmake', '--build', build, '--parallel', '1', '--target', 'freej'], 'restored-stage')
report = {'commands': commands, 'prefix': str(prefix), 'consumer_sha256': sha256(executable),
          'source_sha256': sha256(source), 'map_sha256': sha256(link_map),
          'bundle_sha256': digest, 'members': members, 'headers_match': True,
          'static_elf': True, 'pixels': 128, 'missing_stage_rejected': True, 'original_stage_restored': True}
(evidence / 'proof.json').write_text(json.dumps(report, indent=2) + '\n')
print('musl installed SDK: 8 checks passed (headers, archive, pkg-config, consumer origin, static ELF, 128 pixels, missing-stage rejection, restored build)')
