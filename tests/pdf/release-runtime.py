#!/usr/bin/env python3
"""Exercise the extracted PDF CLI using embedded assets and no external tools."""
import datetime
import hashlib
import json
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys

binary, fixture, evidence = (Path(value).resolve() for value in sys.argv[1:])
evidence.mkdir(parents=True)
shutil.copyfile(fixture, evidence / 'content-slides.pdf')
for license_path in (fixture.with_name('LICENSE-fixtures.txt'),
                     fixture.parent / 'assets/LICENSE-DejaVu.txt'):
    shutil.copyfile(license_path, evidence / license_path.name)
script = Path(__file__).with_name('release-show.js')
shutil.copyfile(script, evidence / script.name)
(evidence / 'empty-home').mkdir()
(evidence / 'fonts.conf').write_text('<fontconfig></fontconfig>\n')
env = dict(PATH='/no-external-tools', HOME=str(evidence / 'empty-home'), LANG='C',
    FONTCONFIG_FILE=str(evidence / 'fonts.conf'), FONTCONFIG_PATH=str(evidence),
    SDL_VIDEODRIVER='dummy', SDL_AUDIODRIVER='dummy', FREI0R_PATH='/no-external-modules')
# A compatibility artifact retains its explicitly selected runtime closure.
if os.environ.get('LD_LIBRARY_PATH'):
    env['LD_LIBRARY_PATH'] = os.environ['LD_LIBRARY_PATH']
command = [str(binary), '-j', script.name]
started = datetime.datetime.now(datetime.timezone.utc).isoformat()
try:
    result = subprocess.run(command, cwd=evidence, env=env, capture_output=True, timeout=60)
except subprocess.TimeoutExpired as error:
    (evidence / 'stdout.txt').write_bytes(error.stdout or b'')
    (evidence / 'stderr.txt').write_bytes(error.stderr or b'')
    raise
(evidence / 'stdout.txt').write_bytes(result.stdout)
(evidence / 'stderr.txt').write_bytes(result.stderr)
assert result.returncode == 1, (result.returncode, result.stderr[-2048:])  # startup quit contract
match = re.search(rb'PDF_RELEASE_PROOF=(\{[^\n]+\})', result.stdout + result.stderr)
assert match, (result.stdout[-2048:], result.stderr[-2048:])
proof = json.loads(match[1])
assert proof['checks'] == 81 and proof['pages'] == [2, 3, 1, 2, 3, 1], proof
proof.update(command=command, cwd=str(evidence), exit=result.returncode, expectedExit=1,
    startedAt=started, completedAt=datetime.datetime.now(datetime.timezone.utc).isoformat(),
    binarySha256=hashlib.sha256(binary.read_bytes()).hexdigest(),
    fixtureSha256=hashlib.sha256(fixture.read_bytes()).hexdigest(),
    scriptSha256=hashlib.sha256(script.read_bytes()).hexdigest(), environment=env)
(evidence / 'proof.json').write_text(json.dumps(proof, indent=2) + '\n')
print('PASS packaged PDF CLI: 81 pixel checks, 6 exact pages, 300 cache-hit selections, embedded JPEG/mask/vector/font')
