#!/usr/bin/env python3
"""Installed startup policy, exact output and same-input rollback rehearsal."""
import hashlib
import json
import os
from pathlib import Path
import shlex
import shutil
import struct
import subprocess
import sys

sys.dont_write_bytecode = True
from test_probe import run
from test_resolve import workspace

def main():
    build, driver = Path(sys.argv[1]).resolve(), Path(sys.argv[2]).resolve()
    print(run([driver]).stdout.decode(), end="")
    ffmpeg = shutil.which("ffmpeg")
    assert ffmpeg
    with workspace(build) as root:
        package = root / "package"
        run(["cmake", "--install", build, "--prefix", package])
        cli = package / "bin/freej"
        pixels = [bytes([n + 10, 70, 200 - n]) * 256 for n in range(12)]
        sound = [v for n in range(12 * 1920) for v in (n % 1000 - 500, 500 - n % 1000)]
        (root / "video.rgb").write_bytes(b"".join(pixels))
        (root / "audio.s16").write_bytes(struct.pack(f"<{len(sound)}h", *sound))
        movie = root / "source.mov"
        run([ffmpeg, "-v", "error", "-f", "rawvideo", "-pixel_format", "rgb24", "-video_size", "16x16", "-framerate", "25",
             "-i", root / "video.rgb", "-f", "s16le", "-ar", "48000", "-ac", "2", "-i", root / "audio.s16",
             "-frames:v", "12", "-c:v", "rawvideo", "-c:a", "pcm_s16le", "-threads", "1", movie])
        document = json.loads((package / "share/doc/freej/editor/editor-example.json").read_text())
        document["assets"][0]["path"] = movie.name
        document["canvas"] = {"width": 16, "height": 16}
        document["clips"][0]["range"] = {"unit": "frames", "start": 0, "end": 12}
        project = root / "project.json"
        project.write_text(json.dumps(document))
        before = {p: hashlib.sha256(p.read_bytes()).hexdigest() for p in (movie, project)}
        print(run([driver, project]).stdout.decode(), end="")
        stop = root / "stop.js"
        stop.write_text('''var count=0; var stop=new TriggerController();
stop.frame=function() { echo("scheduler-test:"+(++count)); if(count===4) quit(); return true; };
register_controller(stop);
''')
        env = dict(os.environ, HOME=str(root / "home"), SDL_VIDEODRIVER="dummy")
        Path(env["HOME"]).mkdir()
        def installed(args):
            result = subprocess.run([str(x) for x in args], cwd=root, env=env, capture_output=True, timeout=40)
            assert result.returncode == 0, (args, result.returncode, result.stdout, result.stderr)
            return result
        markers = None
        for selection, expected, mode in [([], 1, "live"), (["--scheduler", "live"], 1, "live"),
                                          (["--scheduler", "timeline"], 0, "timeline"),
                                          (["--scheduler=live"], 1, "live")]:
            result = subprocess.run([cli, *selection, "-c", "-D", "1", "-S", "soft", "-j", stop, movie],
                                    cwd=root, env=env, capture_output=True, text=True, timeout=8)
            assert result.returncode == expected, (selection, result.returncode, result.stdout, result.stderr)
            assert f"Scheduler: {mode}" in result.stderr, result.stderr
            observed = [line for line in result.stdout.splitlines() if line.startswith("scheduler-test:")]
            assert observed == [f"scheduler-test:{n}" for n in range(1, 5)], observed
            if markers is None: markers = observed
            assert observed == markers
        print("PASS installed same-movie implicit live / explicit live / timeline / live rollback retains JS controller delivery")

        for command in [["--scheduler"], ["--scheduler", "unknown"], ["--scheduler", "live", "--scheduler", "timeline", movie],
                        ["--scheduler", "timeline", "/dev/null"], ["--scheduler", "timeline", movie, movie]]:
            result = subprocess.run([cli, *command], cwd=root, env=env, capture_output=True, text=True, timeout=5)
            assert result.returncode == 2 and "Scheduler startup:" in result.stderr, result
        print("PASS invalid/duplicate startup policies and unsupported timeline device/multiple inputs fail clearly")
        delivery = root / "reference.mkv"
        for command, selection in [("render", []), ("render", ["--scheduler", "timeline"]),
                                   ("preview", []), ("preview", ["--scheduler", "timeline"])]:
            answer = json.loads(installed([cli, "edit", command, project, "-o", delivery, *selection, "--json"]).stdout)
            assert answer["scheduler"] == "timeline" and answer["command"] == command
            assert answer["frames"] == 12 and answer["samples"] == 23040
        raw = run([ffmpeg, "-v", "error", "-i", delivery, "-map", "0:v", "-pix_fmt", "rgb24", "-fps_mode", "passthrough", "-f", "rawvideo", "-"]).stdout
        pcm = run([ffmpeg, "-v", "error", "-i", delivery, "-map", "0:a", "-f", "f32le", "-"]).stdout
        assert raw == b"".join(pixels)
        assert pcm == struct.pack(f"<{len(sound)}f", *(v / 32768 for v in sound))
        print("PASS installed default/explicit timeline preview/render report policy and preserve independently decoded RGB/PCM")
        prior = delivery.read_bytes()
        for command in ("preview", "render"):
            for selection, code in [("live", "unavailable_capability"), ("unknown", "invalid_request")]:
                result = subprocess.run([cli, "edit", command, project, "-o", delivery, "--scheduler", selection, "--json"],
                                        cwd=root, env=env, capture_output=True, timeout=5)
                assert result.returncode == 2 and json.loads(result.stdout)["error"]["code"] == code
                assert delivery.read_bytes() == prior and not list(root.glob(".reference.mkv.freej-*"))
        assert before == {p: hashlib.sha256(p.read_bytes()).hexdigest() for p in before}
        print("PASS explicit live exact output fails before output admission; prior delivery, source and project remain unchanged")
        # Reuse the pre-existing live CLI/JS/OSC fixtures against this installation.
        fixture = Path(__file__).resolve().parents[1] / "show-replay/test-script-entrypoints.py"
        explicit = root / "explicit-live"
        explicit.write_text("#!/bin/sh\nexec " + shlex.quote(str(cli)) + ' --scheduler live "$@"\n')
        explicit.chmod(0o700)
        for executable in (cli, explicit):
            result = installed([sys.executable, fixture, executable])
            print(result.stdout.decode(), end="")
        print("PASS installed implicit/explicit live both retain the existing JS callback and OSC/controller fixtures")

if __name__ == "__main__":
    main()
