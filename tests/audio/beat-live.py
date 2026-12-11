"""Run a clock-anchored synthetic source and beat-only collector on a private daemon."""
import os
import json
from pathlib import Path
import subprocess
import sys
import tempfile

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from native_profile_services import owned, pipewire_dummy, until

daemon, libdir, source, driver = map(Path, sys.argv[1:])
if not daemon.is_file():
    print(f"SKIP isolated PipeWire daemon unavailable at {daemon}")
    sys.exit(77)
env = dict(os.environ, PIPEWIRE_MODULE_DIR=str(libdir / "pipewire-0.3"),
           SPA_PLUGIN_DIR=str(libdir / "spa-0.2"))
with tempfile.TemporaryDirectory(prefix="beat-live-") as directory:
    work = Path(directory)
    try:
        with pipewire_dummy(daemon, work, env, rate=48000, period=512, libdir=libdir) as client:
            with owned([source, "--beat", "48000", "512"], work, client, "source") as pulse:
                until(lambda: "replay_pcm:pulse" in (work / "source.log").read_text(), pulse)
                subprocess.run([driver], cwd=work, env=client, check=True, timeout=20)
                if pulse.poll() is not None:
                    raise RuntimeError(f"source exited during capture: {pulse.returncode}")
    except Exception:
        for log in work.glob("*.log"):
            print(log.name, log.read_text(errors="replace")[-2000:], file=sys.stderr)
        raise
    finally:
        for docket in sorted(work.glob("*.json")):
            result = json.loads(docket.read_text())
            print(docket.stem, {k: result[k] for k in ("command", "startedAt", "observedAt", "exit")})
