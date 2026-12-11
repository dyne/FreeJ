#!/usr/bin/env python3
"""Verify an explicit native JS file transport against the sequence PCM index."""
import argparse
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile

sys.dont_write_bytecode = True
from test_beat_index import RATE, clip, q, soundtrack
from test_probe import run as fixture_command


def exercise(cli, driver, root):
    root.mkdir(exist_ok=True, parents=True)
    home = root / "home"
    home.mkdir(mode=0o700, exist_ok=True)
    env = dict(os.environ, HOME=str(home), PATH="/no-runtime-tools", SDL_VIDEODRIVER="dummy",
               XDG_RUNTIME_DIR=str(home), PIPEWIRE_RUNTIME_DIR=str(home), PIPEWIRE_REMOTE="no-file-beat-server")
    song, quiet = root/"song.wav", root/"quiet.wav"
    soundtrack(song, 30, [(0,13,120), (16,30,150)])
    soundtrack(quiet, 30, [])
    fixture_command(["ffmpeg","-v","error","-y","-i",quiet,"-itsoffset","2","-i",song,
                     "-map","0:a","-map","1:a","-c","copy",root/"streams.mov"])
    project = {"format":"freej-edit","version":2,"id":"beat-transport","revision":1,
               "assets":[{"id":"sound","path":"song.wav"}], "tracks":[{"id":"music","kind":"audio"}],
               "clips":[clip("selected","sound","music",0,30,0)],
               "canvas":{"width":16,"height":16},"cadence":q(24),"audio":{"sample_rate":RATE,"channels":1}}
    (root/"project.json").write_text(json.dumps(project))
    (root/"analysis.json").write_text('{"detector":"btrack-v1"}')
    analyzer = subprocess.run([cli,"edit","analyze","project.json","--tap","pre:music",
                               "--settings","analysis.json","--json"], cwd=root, env=env,
                              capture_output=True, check=True, timeout=30)
    (root/"analysis-output.json").write_bytes(analyzer.stdout)
    events = json.loads(analyzer.stdout)["beat"]["events"]
    (root/"oracle.json").write_text(json.dumps(events))
    show = Path(__file__).resolve().parents[1]/"audio/beat-transport.js"
    def run(command, status):
        result = subprocess.run(command, cwd=root, env=env, text=True, capture_output=True, timeout=20)
        name = "cli" if command[0] == cli else "sample"
        (root/(name+".log")).write_text(result.stdout+result.stderr)
        rows = [s for s in result.stdout.splitlines() if s.startswith("transport ")]
        assert result.returncode == status and len(rows) == 1, (result.returncode, result.stdout, result.stderr)
        return json.loads(rows[0].removeprefix("transport "))
    observed = run([cli,"-c","-D","1","-s","320x180","-j",show], 1)
    assert observed["beats"] == len(events) and observed["mediaOrigin"] == 2
    print("PASS file transport CLI", json.dumps(observed), flush=True)
    if driver:
        screen = root/"screen.bgra"
        assert run([driver,"sample-frame",show,screen], 0) == observed
        data = screen.read_bytes()
        assert len(data) == 320*180*4
        color = observed["color"]
        bgr = bytes([(color >> 8) & 255,(color >> 16) & 255,color >> 24])
        hits = sum(data[i:i+3] == bgr for i in range(0,len(data),4))
        assert hits == 64, (bgr.hex(),hits)
        print("PASS callback-driven geometry", hits, "colored pixels", flush=True)


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument("cli", type=Path)
    parser.add_argument("--driver", type=Path)
    parser.add_argument("--output", type=Path)
    args = parser.parse_args()
    if args.output:
        exercise(args.cli.resolve(), args.driver.resolve() if args.driver else None, args.output.resolve())
    else:
        with tempfile.TemporaryDirectory() as temporary:
            exercise(args.cli.resolve(), args.driver.resolve() if args.driver else None, Path(temporary))
