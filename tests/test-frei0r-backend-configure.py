#!/usr/bin/env python3
"""Configure the production backend selector across its supported profile matrix."""
from pathlib import Path
import subprocess
import sys
import tempfile

repo = Path(__file__).resolve().parents[1]
bundle = Path(sys.argv[1]).resolve()
with tempfile.TemporaryDirectory(prefix='frei0r-configure-') as temporary:
    root = Path(temporary)
    project = root / 'source'
    project.mkdir()
    (project / 'CMakeLists.txt').write_text('''cmake_minimum_required(VERSION 3.24)
project(BackendSelection NONE)
include("''' + str(repo / 'cmake/Frei0rBackend.cmake') + '''")
file(WRITE "${CMAKE_BINARY_DIR}/provider.txt" "${FREEJ_FREI0R_BACKEND_RESOLVED};${freej_capabilities}")
''')
    count = 0
    def configure(profile, requested, prefix=bundle):
        global count
        count += 1
        build = root / str(count)
        result = subprocess.run(['cmake', '-S', str(project), '-B', str(build),
                                 '-DFREEJ_STRICT_STATIC=' + ('1' if profile == 'static' else '0'),
                                 '-DFREEJ_FREI0R_BACKEND=' + requested,
                                 '-DFREEJ_FREI0R_BUNDLE=' + str(prefix)], capture_output=True, text=True)
        return result, build
    for profile, requested, expected in [('static', 'AUTO', 'BUNDLE'), ('static', 'BUNDLE', 'BUNDLE'),
                                          ('compatibility', 'AUTO', 'DIRECTORY'),
                                          ('compatibility', 'DIRECTORY', 'DIRECTORY'),
                                          ('compatibility', 'BUNDLE', 'BUNDLE')]:
        result, build = configure(profile, requested)
        assert result.returncode == 0, result.stdout + result.stderr
        capability = 'frei0r-builtin' if expected == 'BUNDLE' else 'frei0r-directory'
        assert (build / 'provider.txt').read_text() == expected + ';' + capability
        if expected == 'BUNDLE':
            assert (build / 'frei0r-inventory.h').is_file(), 'included selector must resolve its own metadata template'
        print('PASS', profile, requested, expected)
    incomplete = root / 'headers-only'
    (incomplete / 'include/frei0r').mkdir(parents=True)
    for header in ['include/frei0r.h', 'include/frei0r/bundle.h']:
        (incomplete / header).write_bytes((bundle / header).read_bytes())
    for profile, requested, prefix, error in [
        ('static', 'DIRECTORY', bundle, 'DIRECTORY is incompatible'),
        ('compatibility', 'unknown', bundle, 'must be AUTO, BUNDLE or DIRECTORY'),
        ('compatibility', 'BUNDLE', root / 'absent', 'requires FREEJ_FREI0R_BUNDLE'),
        ('static', 'AUTO', root / 'absent', 'requires FREEJ_FREI0R_BUNDLE'),
        ('compatibility', 'BUNDLE', incomplete, 'lib/libfrei0r-bundle-static.a')]:
        result, _ = configure(profile, requested, prefix)
        assert result.returncode != 0 and error in ' '.join(result.stderr.split()), result.stdout + result.stderr
        print('PASS rejection', profile, requested, error)
print('frei0r configure: 10 checks passed')
