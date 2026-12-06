"""Compare the installed dialogue mix and independent FFmpeg/analytic sample oracles."""
from array import array
from fractions import Fraction as F
import hashlib
import json
import math
import os
from pathlib import Path
import struct
import subprocess
import sys
import wave

sys.dont_write_bytecode = True
from test_probe import run
from test_resolve import workspace, document_time as q

FILTER = "volume=11dB:precision=double,alimiter=limit=0.79:level=false:latency=true:attack=5:release=50:asc=false"
RATE = 48000


def f32(n):
    return struct.unpack("<f", struct.pack("<f", n))[0]


def dialogue_settings(doc):
    for track in doc["tracks"]:
        if track["kind"] == "audio":
            track["mix"] = {"gain_db": 11, "limiter": True}
    for clip in doc["clips"]:
        if clip["transform"] is None:
            clip.update(fade_in=q(F(2, 25)), fade_out=q(F(1, 2)))


def main(build, driver):
    with workspace(build) as root:
        package = root / "install"
        run(["cmake", "--install", build, "--prefix", package])
        cli = package / "bin/freej"
        env = dict(os.environ, PATH="/no-runtime-tools", HOME=str(root))
        length = 72000
        start = 5 * RATE
        spike = 67 * 4096 - start - 5
        raw = array("h")
        for i in range(length):
            low = 800 + round(300 * math.sin(i * 2 * math.pi * 1000 / RATE))
            left = 30000 if i in (0, spike, length - 1) else low
            raw.extend((left, -left // 2))
        speech = root / "speech.wav"
        with wave.open(str(speech), "wb") as w:
            w.setparams((2, 2, RATE, length, "NONE", ""))
            w.writeframes(raw.tobytes())
        project = root / "dialogue.json"
        doc = {"format":"freej-edit","version":2,"revision":1,"id":"keynote",
               "assets":[{"id":"speech","path":speech.name}],"tracks":[{"kind":"audio","id":"dialogue"}],
               "clips":[{"id":"clip","asset":"speech","stream":0,"track":"dialogue","at":q(F(5)),
                         "range":{"unit":"time","start":q(F(0)),"end":q(F(length, RATE))},"transform":None}],
               "cadence":q(F(25)),"canvas":{"width":16,"height":16},"audio":{"sample_rate":RATE,"channels":2}}
        dialogue_settings(doc)
        def edit(command, *args, error=False):
            project.write_text(json.dumps(doc))
            p = subprocess.run([cli, "edit", command, project, *map(str,args), "--json"],
                               env=env, capture_output=True, timeout=60)
            assert p.returncode == (2 if error else 0), (p.stdout, p.stderr)
            return json.loads(p.stdout)

        mix = edit("validate")["resolved"]["mix"]["dialogue"]["dialogue"]
        assert mix["amplitude"] == 10**(11/20) and mix["compensated_lookahead_samples"] == 239
        reference = array("f", run(["ffmpeg","-v","error","-i",speech,"-af",FILTER,"-f","f32le","-"]).stdout)
        assert len(reference) == 2*length
        for i in (0, spike, length - 1):
            assert abs(reference[2*i]-.79) < 1e-6 and abs(reference[2*i+1]+.395) < 1e-6
        assert abs(reference[20000]-raw[20000]/32768*10**(11/20)) < 1e-7
        expected = array("f", [0]) * (start * 2)
        for i in range(length):
            fade = f32(min(1, i / 3840, (length-i) / 24000))
            expected.extend((reference[2*i]*fade, reference[2*i+1]*fade))
        target = root / "finished.mkv"
        edit("render", "-o", target)
        actual = array("f", run(["ffmpeg","-v","error","-i",target,"-map","0:a","-f","f32le","-"]).stdout)
        assert len(actual) == len(expected)
        worst = max(abs(a-b) for a,b in zip(actual,expected))
        assert worst < 2e-7 and not any(actual[:start*2]), worst
        assert 0 < actual[-2] < .79 / 23999
        for frame in (124,125,126,137,(start+spike)//1920,(start+length-1)//1920):
            tap = edit("audio-tap","--tap","master","--frame",frame)
            a,b = tap["first_sample"]*2,tap["end_sample"]*2
            assert tap["pcm_f32le_sha256"] == hashlib.sha256(actual[a:b].tobytes()).hexdigest(), frame
        # The driver compares continuous slices, forward/backward seeks and an
        # interrupted read/retry against the complete mix including this spike.
        subprocess.run([driver, project], env=env, check=True, timeout=60)
        # A partial EOF drain crosses the last mixer block. Both the preceding
        # and final window must see their part of the tail exactly once.
        doc["clips"][0]["range"]["end"] = q(F(4096*76-start+113, RATE))
        project.write_text(json.dumps(doc))
        subprocess.run([driver, project], env=env, check=True, timeout=60)
        doc["clips"][0]["range"]["end"] = q(F(length, RATE))
        doc["tracks"][0]["mix"]["gain"] = 1
        assert edit("validate",error=True)["error"]["field"].endswith("/gain_db")
        doc["tracks"][0]["mix"] = {"gain_db":0,"limiter":False}
        bypass = edit("audio-tap","--tap","master","--frame",140)
        doc["tracks"][0].pop("mix")
        assert edit("audio-tap","--tap","master","--frame",140)["pcm_f32le_sha256"] == bypass["pcm_f32le_sha256"]
        print(f"PASS {length} stereo dialogue frames after {start} silent frames, max oracle error {worst:.9g}")
        print("PASS 3840/24000-sample fades, no makeup, linked EOF impulse, seeks, gain-unit conflict and bypass")


if __name__ == "__main__":
    main(Path(sys.argv[1]).resolve(), Path(sys.argv[2]).resolve())
