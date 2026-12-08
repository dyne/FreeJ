#!/usr/bin/env python3
"""A normal user-directory sentinel must follow the resolved provider."""
import importlib.util
import json
import os
from pathlib import Path
import shlex
import subprocess
import sys
import tempfile

build = Path(sys.argv[1]).resolve()
cache = dict(line.split('=', 1) for line in (build / 'CMakeCache.txt').read_text().splitlines()
             if '=' in line and not line.startswith(('#', '//')))
backend = cache['FREEJ_FREI0R_BACKEND_RESOLVED:INTERNAL']
here = Path(__file__).resolve().parent
spec = importlib.util.spec_from_file_location('fixture', here / 'show-replay/test-effects.py')
fixture = importlib.util.module_from_spec(spec)
spec.loader.exec_module(fixture)
with tempfile.TemporaryDirectory(prefix='frei0r-backend-') as temporary:
    root = Path(temporary)
    plugins = root / 'home/.freej/plugins'
    plugins.mkdir(parents=True)
    # Modules execute on the host. A strict musl binary must ignore this valid
    # glibc module too; the compatibility test establishes its discoverability.
    fixture.build_fixture(plugins, 'sentinel', 'Backend sentinel', 0, 1, [])
    env = os.environ | {'HOME': str(root / 'home'), 'SDL_VIDEODRIVER': 'dummy',
                        'FREEJ_EFFECT_TRACE': str(root / 'trace')}
    subprocess.run([build / 'tests/frei0r-host-test', '--backend-sentinel'],
                   cwd=root, env=env, check=True, timeout=30)
    result = subprocess.run([build / 'src/freej', 'edit', 'capabilities', '--json'],
                            cwd=root, env=env, capture_output=True, text=True, timeout=30)
    assert result.returncode == 0, result.stderr
    catalog = json.loads(result.stdout)
    effects = catalog['effects']
    expected = 'frei0r.builtin' if backend == 'BUNDLE' else 'frei0r.directory'
    assert effects and {effect['provider_id'] for effect in effects} == {expected}
    for effect in effects:
        prefix = 'builtin:' if backend == 'BUNDLE' else 'directory:'
        assert effect['id'] == prefix + effect['plugin_id']
        if backend == 'BUNDLE':
            assert effect['registration'] == effect['plugin_id']
        else:
            assert effect['plugin_id'] == effect['build_sha256']
    assert any(effect['display_name'] == 'Backend sentinel' for effect in effects) == (backend == 'DIRECTORY')
    pc = (build / 'freej.pc').read_text()
    assert 'frei0r_backend=' + backend in pc
    capability = 'frei0r-builtin' if backend == 'BUNDLE' else 'frei0r-directory'
    other = 'frei0r-directory' if backend == 'BUNDLE' else 'frei0r-builtin'
    assert capability in pc and other not in pc
    strict = cache['FREEJ_NATIVE_PROFILE:STRING'] == 'static'
    assert (build / 'src/CMakeFiles/libfreej.dir/static_loader.cpp.o').exists() == strict
    if backend == 'BUNDLE':
        for header in ['frei0r.h', 'frei0r/bundle.h']:
            assert (build / 'frei0r-api' / header).read_bytes() == (
                Path(cache['FREEJ_FREI0R_BUNDLE:PATH']) / 'include' / header).read_bytes()
        if (build / 'compile_commands.json').is_file():
            commands = json.loads((build / 'compile_commands.json').read_text())
            for suffix in ['src/frei0r.cpp', 'src/plugger.cpp', 'src/editor/effects.cpp']:
                args = shlex.split(next(row['command'] for row in commands if row['file'].endswith(suffix)))
                assert args.index('-I' + str(build / 'frei0r-api')) < args.index('-I' + str(here.parent / 'src/include'))
        assert not (root / 'trace').exists(), 'bundled catalog opened the sentinel module'
        for source, symbols in [('plugger', ['scandir']), ('frei0r', ['dlopen', 'dlsym', 'dlclose'])]:
            obj = build / f'src/CMakeFiles/libfreej.dir/{source}.cpp.o'
            undefined = subprocess.check_output(['nm', '-u', obj], text=True)
            assert not any(line.split()[-1].split('@')[0] in symbols for line in undefined.splitlines())
    else:
        # Reconfiguring a previous BUNDLE tree may leave unused generated files.
        # Its current compiler inputs, rather than scratch-file presence, govern
        # which API can be used by the directory provider.
        if (build / 'compile_commands.json').is_file():
            commands = json.loads((build / 'compile_commands.json').read_text())
            for suffix in ['src/frei0r.cpp', 'src/plugger.cpp', 'src/editor/effects.cpp']:
                args = shlex.split(next(row['command'] for row in commands if row['file'].endswith(suffix)))
                assert '-I' + str(build / 'frei0r-api') not in args
        assert 'sentinel init' in (root / 'trace').read_text()
        for source, symbols in [('plugger', {'scandir'}), ('frei0r', {'dlopen', 'dlsym', 'dlclose'})]:
            obj = build / f'src/CMakeFiles/libfreej.dir/{source}.cpp.o'
            undefined = subprocess.check_output(['nm', '-u', obj], text=True)
            assert symbols <= {line.split()[-1].split('@')[0] for line in undefined.splitlines()}
print(f'frei0r backend {backend}: 7 checks passed (sentinel, provider identity, capability, metadata, compiled loader guards, independent static wrapper, selected API headers)')
