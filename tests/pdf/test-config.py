#!/usr/bin/env python3
"""Check optional PDF detection and its generated native SDK contract."""
import os
from pathlib import Path
import subprocess
import sys
import tempfile

build = Path(sys.argv[1]).resolve()
repo = Path(__file__).resolve().parents[2]
cache = dict(line.split('=', 1) for line in (build / 'CMakeCache.txt').read_text().splitlines()
             if '=' in line and not line.startswith(('#', '//')))
enabled = cache['FREEJ_WITH_PDF:BOOL'].upper() in {'ON', 'TRUE', 'YES', 'Y', '1'}
config = (build / 'config.h').read_text()
pc = (build / 'freej.pc').read_text()
capabilities = next(line.split('=', 1)[1].split() for line in pc.splitlines()
                    if line.startswith('capabilities='))
assert ('#define WITH_PDF 1' in config) == enabled
assert ('pdf' in capabilities) == enabled
assert 'poppler' not in next(line for line in pc.splitlines() if line.startswith('Cflags:'))

with tempfile.TemporaryDirectory(prefix='pdf-config-') as temporary:
    root = Path(temporary)
    source = root / 'source'
    source.mkdir()
    (source / 'CMakeLists.txt').write_text('''cmake_minimum_required(VERSION 3.24)
project(PdfSelection NONE)
include("''' + str(repo / 'cmake/PdfBackend.cmake') + '''")
''')
    # A missing module must be harmless with OFF, and diagnosed with ON.
    pkg_config = root / 'no-poppler'
    marker = root / 'queried'
    pkg_config.write_text('#!/bin/sh\n'
                          'if [ "$1" = --version ]; then echo 1.8.1; exit 0; fi\n'
                          'echo queried >> "' + str(marker) + '"\nexit 1\n')
    pkg_config.chmod(0o755)
    def configure(name, *options):
        result = subprocess.run(['cmake', '-S', str(source), '-B', str(root / name),
                                 '-DPKG_CONFIG_EXECUTABLE=' + str(pkg_config), *options],
                                env=os.environ.copy(), capture_output=True, text=True, timeout=30)
        return result.returncode, ' '.join((result.stdout + result.stderr).split())
    status, output = configure('off', '-DFREEJ_WITH_PDF=OFF')
    assert status == 0 and not marker.exists(), output
    status, output = configure('missing', '-DFREEJ_WITH_PDF=ON')
    assert status != 0 and 'requires poppler-cpp: install libpoppler-cpp-dev' in output, output
    status, output = configure('static', '-DFREEJ_WITH_PDF=ON', '-DFREEJ_STRICT_STATIC=ON')
    assert status != 0 and 'verified static Poppler archive closure' in output, output
    marker.unlink(missing_ok=True)
    status, output = configure('foreign-static', '-DFREEJ_WITH_PDF=ON', '-DFREEJ_STRICT_STATIC=ON',
                               '-DFREEJ_MOZJS_STAGE=' + str(root / 'missing-engine'),
                               '-DFREEJ_PDF_SDK=' + str(root / 'foreign-pdf'))
    assert status != 0 and 'PDF target archive qualification failed' in output and not marker.exists(), output
    status, output = configure('wasi', '-DFREEJ_WITH_PDF=ON', '-DCMAKE_SYSTEM_NAME=WASI')
    assert status != 0 and 'FREEJ_WITH_PDF is supported only by native builds' in output, output
# The WASI reactor has its own scene bindings and explicit renderer source list.
# It must not acquire the native PDF source, worker, binding or Poppler dependency.
wasm_build = (repo / 'src/wasm/CMakeLists.txt').read_text()
wasm_bindings = (repo / 'src/wasm/scene.cpp').read_text()
assert not any(name in wasm_build for name in ('pdf_layer', 'pdf_document', 'pdf_page_controller', 'poppler'))
assert 'PDFLayer' not in wasm_bindings
print('PDF configuration: 9 checks passed (macro, capability, private headers, OFF, missing module, '
      'static guard, foreign overlay rejection without host lookup, WASI guard, separate WASI source/binding assembly)')
