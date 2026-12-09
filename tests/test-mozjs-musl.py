#!/usr/bin/env python3
"""Focused checks using an actual source-built musl engine workspace."""
import json
import os
import shutil
from pathlib import Path
import subprocess
import sys
import tempfile
from musl_inputs import inputs, sha256
from mozjs_sdk import ENGINE_LOCK, library, source_pin

work = Path(sys.argv[1]).resolve()
recipe = Path(__file__).resolve().parent
stage = work / 'stage'
name = library()
proof = json.loads((stage / 'share' / name / 'provenance.json').read_text())
assert proof['version'] == source_pin(ENGINE_LOCK.read_text())[2] and proof['standalone']
assert proof['rust_target'] == 'x86_64-unknown-linux-musl'
assert proof['archive_members'] > 100
assert (stage / 'include' / name / 'jsapi.h').is_file()
for field, value in inputs()['sdk'].items():
    assert proof['sdk'][field] == value, (field, proof['sdk'])
assert all(sha256(path) == digest for path, digest in proof['sdk']['compilers'].items())
target_zlib = next(Path(p).parent.parent for p in proof['target_zlib'] if p.endswith('/lib/libz.a'))
with tempfile.TemporaryDirectory(prefix='mozjs-musl-check-') as temporary:
    fixture = Path(temporary)
    missing = fixture / 'missing-target'
    missing.mkdir()
    # Establish a host copy, then force target preparation to reject the empty
    # target sysroot despite that host being available to ordinary pkg-config.
    host_env = os.environ.copy()
    for key in ('PKG_CONFIG_PATH', 'PKG_CONFIG_LIBDIR', 'PKG_CONFIG_SYSROOT_DIR'):
        host_env.pop(key, None)
    subprocess.run(['pkg-config', '--exists', 'zlib'], check=True, env=host_env)
    env = host_env | {'FREEJ_MOZJS_SYSROOT': str(missing),
                      'CC': next(p for p in proof['compilers'] if p.endswith('-gcc'))}
    result = subprocess.run(['bash', str(recipe / 'mozjs-musl-build.sh'),
                             proof['source'], str(work), '1'], env=env,
                            capture_output=True, text=True)
    assert result.returncode != 0 and 'Missing target zlib' in result.stderr, result
    print('Missing target zlib rejected with host pkg-config zlib present:', result.returncode)
    assert not (missing / 'lib/libz.a').exists()
    negative_obj = fixture / 'engine-negative'
    negative_obj.mkdir()
    env = host_env | {key: value for key, value in proof['environment'].items() if value is not None}
    env.update(PKG_CONFIG_PATH='', PKG_CONFIG_SYSROOT_DIR='',
               PKG_CONFIG_LIBDIR=str(missing), CARGO_NET_OFFLINE='true',
               MACH_BUILD_PYTHON_NATIVE_PACKAGE_SOURCE='none',
               MOZBUILD_STATE_PATH=str(work / 'toolchain/mozbuild'),
               PATH=str(work / 'toolchain/rust/bin') + ':' + str(work / 'toolchain/cbindgen/bin') + ':' + os.environ['PATH'])
    env.pop('MOZCONFIG', None)
    host = subprocess.check_output([env['HOST_CC'], '-dumpmachine'], text=True).strip()
    command = [str(Path(proof['source']) / 'js/src/configure'), '--host=' + host,
               '--target=x86_64-linux-musl', '--disable-bootstrap', '--disable-tests',
               '--disable-jemalloc', '--disable-debug-symbols', '--disable-shared-js', '--with-system-zlib']
    if cache := shutil.which('ccache'):
        command.append('--with-ccache=' + cache)
    result = subprocess.run(command, cwd=negative_obj, env=env, capture_output=True, text=True)
    (work / 'missing-zlib-configure.log').write_text(result.stdout + result.stderr)
    assert result.returncode != 0 and ('Package zlib was not found' in result.stderr or 'Package zlib was not found' in result.stdout), result
    print('Actual SpiderMonkey configure rejected missing target zlib:', result.returncode)
    project = fixture / 'project'
    project.mkdir()
    (project / 'CMakeLists.txt').write_text('''cmake_minimum_required(VERSION 3.25)
project(TargetZlib C)
find_package(ZLIB REQUIRED)
get_filename_component(header "${ZLIB_INCLUDE_DIRS}" REALPATH)
get_filename_component(archive "${ZLIB_LIBRARIES}" REALPATH)
file(WRITE "${CMAKE_BINARY_DIR}/zlib-paths.txt" "${header}\\n${archive}\\n")
''')
    positive = fixture / 'positive'
    command = ['cmake', '-S', str(project), '-B', str(positive),
               '-DCMAKE_TOOLCHAIN_FILE=' + str(work / 'target-toolchain.cmake')]
    subprocess.run(command, check=True, capture_output=True, text=True)
    paths = (positive / 'zlib-paths.txt').read_text().splitlines()
    assert Path(paths[0]) == target_zlib / 'include', paths
    assert Path(paths[1]) == target_zlib / 'lib/libz.a', paths
    toolchain = fixture / 'missing-toolchain.cmake'
    toolchain.write_text((work / 'target-toolchain.cmake').read_text().replace(str(target_zlib), str(missing)))
    command = ['cmake', '-S', str(project), '-B', str(fixture / 'negative'),
               '-DCMAKE_TOOLCHAIN_FILE=' + str(toolchain)]
    result = subprocess.run(command, capture_output=True, text=True)
    assert result.returncode != 0 and 'Could NOT find ZLIB' in result.stderr, result
    (work / 'missing-zlib-cmake.log').write_text(result.stdout + result.stderr)
print('mozjs musl: 9 checks passed (configuration, archive, headers, locked SDK, target zlib, recipe and actual configure missing-zlib rejection with host present, CMake target search, CMake no-host-fallback)')
