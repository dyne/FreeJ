#!/usr/bin/env python3
"""Sequence-clock and cache oracles using audio-only media and headless FreeJ."""
import json
import os
from fractions import Fraction
from pathlib import Path
import struct
import subprocess
import sys
import tempfile
import wave

RATE = 22050
PULSE = struct.pack("<hhhh", 30000, -22500, 15000, -7500)


def q(value):
    t = Fraction(value)
    return {"num": t.numerator, "den": t.denominator}


def soundtrack(path, seconds, sections):
    samples = bytearray(seconds * RATE * 2)
    for begin, end, bpm in sections:
        for i in range((end-begin)*bpm//60):
            frame = round((begin + 137/44100 + 60*i/bpm)*RATE)
            samples[2*frame:2*frame+len(PULSE)] = PULSE
    with wave.open(str(path), "wb") as target:
        target.setparams((1, 2, RATE, 0, "NONE", "not compressed"))
        target.writeframes(samples)


def clip(name, asset, track, start, end, at):
    return {"id":name, "asset":asset, "track":track, "stream":0, "at":q(at),
            "range":{"unit":"time", "start":q(start), "end":q(end)},
            "fade_in":q(0), "fade_out":q(0), "transform":None}


def fixture(seconds):
    return {"format":"freej-edit", "version":2, "id":"index-project", "revision":1,
            "assets":[{"id":"song", "path":"music.wav"}, {"id":"voice", "path":"voice.wav"}],
            "tracks":[{"id":"music", "kind":"audio", "mix":{"mute":True}},
                      {"id":"dialogue", "kind":"audio"}],
            "clips":[clip("selected","song","music",2,seconds, Fraction(13,4)),
                     clip("speech","voice","dialogue",0,seconds,0)],
            "canvas":{"width":16, "height":16}, "cadence":q(24),
            "audio":{"sample_rate":RATE, "channels":2}}


def main(cli, driver):
    env = dict(os.environ, PATH="/no-runtime-tools", SDL_VIDEODRIVER="freej-invalid-driver",
               PIPEWIRE_REMOTE="absent-beat-index")
    with tempfile.TemporaryDirectory() as work:
        root = Path(work)
        path, config, cache = root/"project.json", root/"settings.json", root/"cache"
        config.write_text(json.dumps({"detector":"btrack-v1"}))
        seconds = 44
        doc = fixture(seconds)
        sections = [(0,18,120), (24,44,150)]
        soundtrack(root/"music.wav", seconds, sections)
        soundtrack(root/"voice.wav", seconds, [(6,40,120)])

        def analyze(tap="pre:music"):
            path.write_text(json.dumps(doc))
            output = subprocess.run([cli, "edit", "analyze", path, "--tap", tap, "--settings",
                                     config, "--cache", cache, "--json"], env=env, capture_output=True)
            assert output.returncode == 0, (output.stdout, output.stderr)
            return json.loads(output.stdout)

        cold = analyze()
        warm = analyze()
        key = cold["cache"]["key"]
        assert not cold["cache"]["hit"] and warm["cache"]["hit"] and key==warm["cache"]["key"]
        assert cold["algorithm"]=="btrack-v1" and "points" not in cold and warm["beat"]==cold["beat"]
        events = cold["beat"]["events"]
        assert events and not cold["beat"]["abstained"]
        for e in events:
            assert e["time"] == q(Fraction(e["sample"],RATE))
        times = [e["sample"]/RATE for e in events]
        assert times==sorted(set(times))
        # Sequence time = source time - 2 s + 3.25 s. Check every steady beat.
        offset = 1.25
        for start, end, bpm in sections:
            expected = [offset+start+137/44100+60*n/bpm for n in range((end-start)*bpm//60)]
            expected = [t for t in expected if t>=offset+start+10 and t<offset+end-.1]
            for t in expected:
                nearest = min(events, key=lambda e:abs(e["sample"]/RATE-t))
                assert abs(nearest["sample"]/RATE-t)<.060 and abs(nearest["bpm"]-bpm)<3, (nearest,t)
        assert not any(t<3.25 or offset+18.1<t<offset+24 for t in times)
        subprocess.run([driver,path,cache],check=True,env=env)
        print("PASS exact sequence time, both local tempos, silence, cold/warm, reverse and repeated lookups")

        dialogue = analyze("pre:dialogue")
        master = analyze("master")
        assert dialogue["beat"] == master["beat"] and master["beat"] != cold["beat"]
        assert len({key,dialogue["cache"]["key"],master["cache"]["key"]})==3
        doc["cadence"] = q(60)
        doc["revision"] += 1
        soundtrack(root/"voice.wav", seconds, [])
        assert analyze()["cache"]["hit"]
        muted = analyze("master")
        assert muted["beat"]=={"abstained":True,"events":[]} and not muted["cache"]["hit"]
        print("PASS isolated pre-music and master taps, muted route, cache reuse after unrelated edits")

        doc["clips"][0]["at"] = q(3)
        shift = analyze()
        assert not shift["cache"]["hit"] and shift["cache"]["key"] != key
        doc["clips"][0]["at"] = q(Fraction(13,4))
        doc["clips"][0]["range"]["start"] = q(3)
        assert not analyze()["cache"]["hit"]
        doc["clips"][0]["range"]["start"] = q(2)
        soundtrack(root/"music.wav", seconds, [])
        replaced = analyze()
        assert not replaced["cache"]["hit"] and replaced["beat"]["events"]==[]
        assert replaced["cache"]["key"] != key
        # Invalid disk data must leave the computed report intact. A cache entry
        # can also have a valid internal checksum but describe different PCM.
        cache_file = Path(cold["cache"]["path"])
        soundtrack(root/"music.wav", seconds, sections)
        cache_file.write_bytes(Path(master["cache"]["path"]).read_bytes())
        recovered = analyze()
        assert recovered["beat"]==cold["beat"] and recovered["cache"]["key"]==key
        assert not recovered["cache"]["hit"]
        cache_file.write_text("{partial")
        assert analyze()["beat"]==cold["beat"] and cache_file.read_text()=="{partial"
        config.write_text('{"detector":"btrack-v1","window":1024}')
        result = subprocess.run([cli,"edit","analyze",path,"--tap","master","--settings",config,"--json"],
                                env=env,capture_output=True)
        assert result.returncode==2 and json.loads(result.stdout)["error"]["field"]=="/analysis/window"
        print("PASS same-path audio, trim and placement invalidate the cache")


if __name__ == "__main__":
    main(*sys.argv[1:])
