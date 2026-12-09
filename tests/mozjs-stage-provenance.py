#!/usr/bin/env python3
"""Validate and identify the source-built standalone musl stage."""
import hashlib
import json
import os
import shlex
from pathlib import Path
import subprocess
import sys
from musl_inputs import sdk_identity
from mozjs_sdk import ENGINE_LOCK, library, materialize_notices, source_pin

source, work, sysroot, compiler_bin = map(lambda value: Path(value).resolve(), sys.argv[1:])
recipe = Path(__file__).resolve().parent
obj, stage = work / 'obj', work / 'stage'
config = json.loads((obj / 'config.status.json').read_text())
substs = config['substs']
lock = ENGINE_LOCK.read_text()
name = library(lock)
assert substs['MOZILLA_VERSION'] == source_pin(lock)[2], substs.get('MOZILLA_VERSION')
assert substs['JS_STANDALONE'], 'not standalone'
assert substs['RUST_TARGET'] == 'x86_64-unknown-linux-musl', substs['RUST_TARGET']
assert not substs.get('MOZ_SHARED_JS'), 'shared JS enabled'
for key, directory in [('MOZ_ZLIB_CFLAGS', 'include'), ('MOZ_ZLIB_LIBS', 'lib')]:
    flags = substs[key]
    flags = flags if isinstance(flags, list) else shlex.split(flags)
    prefix = '-I' if directory == 'include' else '-L'
    paths = [Path(flag[2:]).resolve() for flag in flags if flag.startswith(prefix)]
    assert paths and all(path == sysroot / directory for path in paths), (key, flags)
archive = stage / 'lib' / f'lib{name}.a'
ar = compiler_bin / 'x86_64-linux-musl-ar'
members = subprocess.check_output([ar, 't', archive], text=True).splitlines()
assert len(members) > 100, 'missing engine/support members'
assert any('jsrust' in m for m in members), 'missing Rust members'
assert any('pure_virtual' in m for m in members), 'missing pure virtual support'
assert not any('interposer' in m.lower() for m in members), 'dynamic interposer included'
assert (stage / 'include' / name / 'jsapi.h').is_file(), 'missing JS API headers'
assert not any(p.is_symlink() for p in (stage / 'include').rglob('*')), 'headers still reference build tree'

def sha(path):
    with path.open('rb') as stream:
        return hashlib.file_digest(stream, 'sha256').hexdigest()

assert sha(archive) == sha(obj / archive.name), 'stage differs from invocation archive'
header_digest = hashlib.sha256()
for path in sorted((stage / 'include').rglob('*')):
    if path.is_file():
        header_digest.update(path.relative_to(stage).as_posix().encode() + b'\0')
        header_digest.update(bytes.fromhex(sha(path)))
provenance = {
    'sdk': sdk_identity(compiler_bin / 'x86_64-linux-musl-gcc',
                        compiler_bin / 'x86_64-linux-musl-g++'),
    'source': str(source), 'work': str(work), 'archive': str(archive),
    'archive_sha256': sha(archive), 'archive_members': len(members),
    'headers_sha256': header_digest.hexdigest(),
    'source_stamp': (source / 'sourcestamp.txt').read_text(),
    'version': substs['MOZILLA_VERSION'], 'standalone': substs['JS_STANDALONE'],
    'rust_target': substs['RUST_TARGET'],
    'target_zlib': {str(sysroot / p): sha(sysroot / p) for p in ['include/zlib.h', 'lib/libz.a']},
    'config_sha256': sha(obj / 'config.status.json'),
    'archive_recipe_sha256': sha(work / 'archive.mri'),
    'aggregate_inputs': {str(obj / p): sha(obj / p) for p in [
        'js/src/build/libjs_static.a',
        'x86_64-unknown-linux-musl/release/libjsrust.a',
        'build/pure_virtual/libpure_virtual.a', 'js/src/shell/js.list']},
    'verified_downloads': {p.name: sha(p) for p in sorted((work / 'inputs').iterdir())},
    'toolchain_sha256': sha(work / 'target-toolchain.cmake'),
    'recipes': {str(p): sha(p) for p in [recipe / 'mozjs-linux-sdk.sh', recipe / 'mozjs-musl-build.sh', recipe / 'mozjs-stage-provenance.py', recipe / 'musl_inputs.py', recipe / 'musl-inputs.lock', recipe / 'mozjs-probe/engine.lock', recipe / 'mozjs-probe/musl.lock', recipe / 'mozjs-probe/native-stack-static.patch']},
    'compilers': {str(compiler_bin / ('x86_64-linux-musl-' + name)): sha(compiler_bin / ('x86_64-linux-musl-' + name)) for name in ['gcc', 'g++']},
    'environment': {key: os.environ.get(key) for key in ['CC', 'CXX', 'HOST_CC', 'HOST_CXX', 'RUSTC', 'CARGO', 'CBINDGEN', 'RUSTFLAGS', 'CARGO_TARGET_X86_64_UNKNOWN_LINUX_MUSL_LINKER', 'PKG_CONFIG_LIBDIR', 'CMAKE_TOOLCHAIN_FILE', 'MUSL_VERSION', 'MUSL_SHA256']},
}
materialize_notices(source, obj, stage)
metadata = stage / 'share' / name
(metadata / 'engine.lock').write_text(lock)
(metadata / 'provenance.json').write_text(json.dumps(provenance, indent=2) + '\n')
(work / 'archive-members.txt').write_text('\n'.join(members) + '\n')
print('musl stage verified:', archive, 'sha256=' + provenance['archive_sha256'], 'members=' + str(len(members)))
