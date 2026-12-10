"""Run the liquid emblem replay using the production script host."""
import os
from pathlib import Path
import subprocess
import sys
import tempfile

here = Path(__file__).resolve().parent
script = "\n".join(("const LIQUID_EMBLEM_REPLAY = true;",
                    (here / "liquid-emblem-live.js").read_text(),
                    (here / "liquid-emblem-replay.js").read_text()))

with tempfile.TemporaryDirectory(prefix="freej-emblem-") as directory:
    root = Path(directory)
    source = root / "liquid-emblem.js"
    source.write_text(script)
    env = dict(os.environ, HOME=directory, SDL_VIDEODRIVER="dummy", SDL_AUDIODRIVER="dummy")
    test = subprocess.run([Path(sys.argv[1]).resolve(), "sample-frame", source, root / "screen.bgra"],
                          cwd=root, env=env, capture_output=True, text=True, timeout=30)
    assert test.returncode == 0, (test.stdout[-4000:], test.stderr[-4000:])
    summary = "PASS liquid emblem morph, loop and filter attachment/removal"
    assert summary in test.stdout.splitlines(), (test.stdout[-4000:], test.stderr[-4000:])
    print(summary)
