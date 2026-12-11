#!/usr/bin/env python3
"""Build/verify the optional PDF archive overlay without modifying the musl SDK."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tarfile
import urllib.request

from musl_inputs import portable_sdk_identity, sdk_identity

LOCK = Path(__file__).with_name('pdf-musl.lock')
FLAGS = ('-static -g0 -O2 -march=x86-64 -mtune=generic -fstack-protector-all '
         '-D_FORTIFY_SOURCE=2 -fno-strict-overflow -ffunction-sections -fdata-sections')
POPPLER_OPTIONS = dict(BUILD_SHARED_LIBS='OFF', ENABLE_CPP='ON', ENABLE_GLIB='OFF',
    ENABLE_QT5='OFF', ENABLE_QT6='OFF', ENABLE_UTILS='OFF', ENABLE_BOOST='OFF',
    ENABLE_LIBCURL='OFF', ENABLE_LIBTIFF='OFF', ENABLE_NSS3='OFF', ENABLE_GPGME='OFF',
    ENABLE_LIBOPENJPEG='none', ENABLE_LCMS='ON', FONT_CONFIGURATION='generic',
    BUILD_GTK_TESTS='OFF', BUILD_QT5_TESTS='OFF', BUILD_QT6_TESTS='OFF',
    BUILD_CPP_TESTS='OFF', BUILD_MANUAL_TESTS='OFF')
DEPENDENCIES = ('freetype', 'png', 'z', 'lcms2')
OWN_ARCHIVES = ('poppler-cpp', 'poppler', 'jpeg')


def sha(path):
    with Path(path).open('rb') as stream:
        return hashlib.file_digest(stream, 'sha256').hexdigest()


def run(command, log):
    with log.open('wb') as output:
        result = subprocess.run(command, stdout=output, stderr=subprocess.STDOUT)
    if result.returncode:
        raise RuntimeError(f'{command[0]} exited {result.returncode}; see {log}')


def verify(stage, cc, cxx, target):
    stage, target = stage.resolve(), target.resolve()
    proof = json.loads((stage / 'manifest.json').read_text())
    toolchain = Path(cc).resolve().parent.parent / 'settings.cmake'
    if proof['schema'] != 1 or proof['toolchain_sha256'] != sha(toolchain):
        raise ValueError('PDF toolchain mismatch')
    if proof['lock_sha256'] != sha(LOCK) or proof['sources'] != json.loads(LOCK.read_text()):
        raise ValueError('PDF source lock mismatch')
    if proof['sdk'] != portable_sdk_identity(sdk_identity(cc, cxx)):
        raise ValueError('PDF compiler/SDK identity mismatch')
    if proof['options'] != POPPLER_OPTIONS or proof['flags'] != FLAGS:
        raise ValueError('PDF build options mismatch')
    for relative, digest in proof['files'].items():
        path = (stage / relative).resolve()
        if not path.is_relative_to(stage) or sha(path) != digest:
            raise ValueError(f'PDF SDK file mismatch: {relative}')
    archives = []
    for name in OWN_ARCHIVES:
        relative = f'lib/lib{name}.a'
        if relative not in proof['files']:
            raise ValueError(f'missing PDF archive: {name}')
        archives.append(str(stage / relative))
    for name in DEPENDENCIES:
        path = target / f'lib/lib{name}.a'
        if sha(path) != proof['dependencies'][name]:
            raise ValueError(f'PDF target archive mismatch: {name}')
        archives.append(str(path))
    return dict(archives=archives, include=str(stage / 'include/poppler/cpp'))


def build(args):
    identity = portable_sdk_identity(sdk_identity(args.cc, args.cxx))
    compiler = Path(args.cc).resolve()
    sdk = compiler.parent.parent.parent
    target = sdk / 'x86_64-linux-musl'
    work = args.work.resolve()
    work.mkdir(parents=True, exist_ok=False)
    stage = work / 'stage'
    lock = json.loads(LOCK.read_text())
    sources = {}
    for name, pin in lock.items():
        archive = work / pin['url'].rsplit('/', 1)[1]
        cached = args.download_cache / archive.name if args.download_cache else None
        if cached and cached.is_file():
            shutil.copyfile(cached, archive)
        else:
            with urllib.request.urlopen(pin['url'], timeout=120) as source, archive.open('wb') as output:
                shutil.copyfileobj(source, output)
        if sha(archive) != pin['sha256']:
            raise ValueError(f'{name} source checksum mismatch')
        with tarfile.open(archive) as source:
            top = {Path(member.name).parts[0] for member in source.getmembers()}
            if len(top) != 1:
                raise ValueError(f'{name}: expected one source directory')
            source.extractall(work, filter='data')
        sources[name] = work / top.pop()
    common = ['-G', 'Ninja', '-DCMAKE_BUILD_TYPE=Release',
        f'-DCMAKE_TOOLCHAIN_FILE={sdk}/gcc-musl/settings.cmake',
        f'-DTOOLCHAIN_PREFIX={sdk}/gcc-musl', f'-DTARGET_PREFIX={target}',
        f'-DCMAKE_INSTALL_PREFIX={stage}', '-DCMAKE_INSTALL_LIBDIR=lib',
        f'-DCMAKE_C_FLAGS={FLAGS}', f'-DCMAKE_CXX_FLAGS={FLAGS}']
    if cache := shutil.which('ccache'):
        common += [f'-DCMAKE_C_COMPILER_LAUNCHER={cache}', f'-DCMAKE_CXX_COMPILER_LAUNCHER={cache}']
    recipes = [('jpeg', dict(ENABLE_SHARED='OFF', ENABLE_STATIC='ON', WITH_TOOLS='OFF',
                             WITH_TESTS='OFF', WITH_TURBOJPEG='OFF', WITH_SIMD='OFF')),
               ('poppler', POPPLER_OPTIONS | dict(JPEG_LIBRARY=str(stage / 'lib/libjpeg.a'),
                                                 JPEG_INCLUDE_DIR=str(stage / 'include')))]
    for name, options in recipes:
        directory = work / f'build-{name}'
        run(['cmake', '-S', str(sources[name]), '-B', str(directory), *common,
             *(f'-D{key}={value}' for key, value in options.items())], work / f'{name}-configure.log')
        run(['cmake', '--build', str(directory), '--parallel', str(args.jobs)], work / f'{name}-build.log')
        run(['cmake', '--install', str(directory)], work / f'{name}-install.log')
    notices = stage / 'share/doc/freej-pdf'
    notices.mkdir(parents=True)
    for source, files in [('poppler', ['COPYING', 'COPYING3', 'README.md']),
                          ('jpeg', ['LICENSE.md', 'README.ijg'])]:
        for name in files:
            shutil.copyfile(sources[source] / name, notices / f'{source}-{name}')
    shutil.copyfile(LOCK, notices / LOCK.name)
    for name in ('freetype', 'lcms2', 'libpng'):
        shutil.copytree(target / 'share/licenses' / name, notices / name)
    # zlib's complete license is in its public header in this SDK.
    shutil.copyfile(target / 'include/zlib.h', notices / 'zlib.h')
    proof = dict(schema=1, sources=lock, lock_sha256=sha(LOCK), sdk=identity,
                 toolchain_sha256=sha(sdk / 'gcc-musl/settings.cmake'),
                 options=POPPLER_OPTIONS, flags=FLAGS,
                 dependencies={name: sha(target / f'lib/lib{name}.a') for name in DEPENDENCIES},
                 files={str(path.relative_to(stage)): sha(path) for path in sorted(stage.rglob('*'))
                        if path.is_file()})
    (stage / 'manifest.json').write_text(json.dumps(proof, indent=2) + '\n')
    verify(stage, args.cc, args.cxx, target)
    print(stage)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    commands = parser.add_subparsers(dest='operation', required=True)
    create = commands.add_parser('build')
    create.add_argument('work', type=Path)
    create.add_argument('--download-cache', type=Path)
    create.add_argument('--jobs', type=int, default=4)
    check = commands.add_parser('verify')
    check.add_argument('stage', type=Path)
    check.add_argument('cc')
    check.add_argument('cxx')
    check.add_argument('target', type=Path)
    args = parser.parse_args()
    if args.operation == 'build':
        args.cc, args.cxx = os.environ['CC'], os.environ['CXX']
        if args.jobs <= 0:
            parser.error('--jobs must be positive')
        build(args)
    else:
        print(json.dumps(verify(args.stage, args.cc, args.cxx, args.target)))


if __name__ == '__main__':
    main()
