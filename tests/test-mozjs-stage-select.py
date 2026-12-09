#!/usr/bin/env python3
"""Exercise CMake's staged engine gate without building another engine."""
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
from mozjs_sdk import library

stage, sdk = (Path(p).resolve() for p in sys.argv[1:])
repo = Path(__file__).resolve().parent.parent
name = library()
archive = f'lib{name}.a'
with tempfile.TemporaryDirectory(prefix='mozjs-select-') as temporary:
    fixture = Path(temporary)
    project = fixture / 'project'
    project.mkdir()
    (project / 'CMakeLists.txt').write_text('''cmake_minimum_required(VERSION 3.24)
project(EngineSelection C CXX)
set(PROJECT_SOURCE_DIR "''' + str(repo) + '''")
set(FREEJ_STRICT_STATIC 1)
include("''' + str(repo / 'cmake/SpiderMonkey.cmake') + '''")
get_target_property(engine freej_mozjs IMPORTED_LOCATION)
file(WRITE "${CMAKE_BINARY_DIR}/selected.txt" "${engine}")
''')

    def configure(name, prefix):
        return subprocess.run(['cmake', '-S', str(project), '-B', str(fixture / name),
                               '-DCMAKE_TOOLCHAIN_FILE=' + str(sdk / 'gcc-musl/settings.cmake'),
                               '-DTOOLCHAIN_PREFIX=' + str(sdk / 'gcc-musl'),
                               '-DTARGET_PREFIX=' + str(sdk / 'x86_64-linux-musl'),
                               '-DFREEJ_MOZJS_STAGE=' + str(prefix)],
                              capture_output=True, text=True)

    result = configure('positive', stage)
    assert result.returncode == 0, result.stdout + result.stderr
    assert Path((fixture / 'positive/selected.txt').read_text()) == stage / 'lib' / archive
    wrong = fixture / 'sdk-substitution'
    (wrong / 'lib').mkdir(parents=True)
    (wrong / 'include').mkdir()
    (wrong / 'include' / name).symlink_to(stage / 'include' / name, target_is_directory=True)
    shutil.copytree(stage / 'share', wrong / 'share')
    substitute = sdk / 'x86_64-linux-musl/lib' / archive
    if not substitute.is_file():
        # SDK v4 no longer ships an engine. A real target zlib archive still
        # exercises foreign bytes under the engine's name, without depending
        # on a malformed archive or weakening the provenance digest check.
        substitute = sdk / 'x86_64-linux-musl/lib/libz.a'
    members = subprocess.check_output([sdk / 'gcc-musl/bin/x86_64-linux-musl-ar',
                                       't', substitute], text=True).splitlines()
    assert members, 'the substitution fixture must be a populated target archive'
    shutil.copyfile(substitute, wrong / 'lib' / archive)
    result = configure('wrong', wrong)
    assert result.returncode != 0 and 'digest mismatch' in result.stderr, result.stdout + result.stderr
    (wrong / 'share' / name / 'provenance.json').unlink()
    result = configure('missing', wrong)
    assert result.returncode != 0 and 'Missing staged SpiderMonkey evidence' in result.stderr, result.stdout + result.stderr
print('staged engine selection: 3 checks passed (job archive selected, SDK substitution rejected, missing provenance rejected)')
