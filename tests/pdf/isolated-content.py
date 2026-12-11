#!/usr/bin/env python3
"""Run using only a copied PDF, an empty font search config, and no asset paths."""
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile

binary, fixture = map(lambda value: Path(value).resolve(), sys.argv[1:])
with tempfile.TemporaryDirectory(prefix='freej-pdf-content-') as name:
    root = Path(name)
    shutil.copyfile(fixture, root / 'deck.pdf')
    (root / 'fonts.conf').write_text('<?xml version="1.0"?><!DOCTYPE fontconfig SYSTEM "urn:fontconfig:fonts.dtd"><fontconfig></fontconfig>\n')
    env = dict(os.environ, HOME=name, XDG_DATA_HOME=name, XDG_CACHE_HOME=name,
               FONTCONFIG_FILE=str(root / 'fonts.conf'), FONTCONFIG_PATH=name)
    result = subprocess.run([str(binary), str(root / 'deck.pdf')], cwd=root, env=env)
    raise SystemExit(result.returncode)
