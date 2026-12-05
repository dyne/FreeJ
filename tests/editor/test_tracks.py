#!/usr/bin/env python3
"""Independent RGB, sample and geometry oracles for the installed sequence CLI."""
import copy
from fractions import Fraction as F
import json
import os
from pathlib import Path
import shutil
import struct
import subprocess
import sys

sys.dont_write_bytecode = True
from test_probe import run
from test_resolve import workspace, document_time as q


def main():
    build = Path(sys.argv[1]).resolve()
    ffmpeg = shutil.which("ffmpeg")
    assert ffmpeg and shutil.which("ffprobe")
    count = 0
    def passed(name):
        nonlocal count
        count += 1
        print("PASS", name)

    with workspace(build) as root:
        package = root / "package"
        run(["cmake", "--install", build, "--prefix", package])
        cli = package / "bin/freej"
        env = os.environ.copy()
        env.update(PATH="/no-runtime-tools", HOME=str(root), SDL_VIDEODRIVER="freej-invalid-driver")
        for key in ["DISPLAY", "WAYLAND_DISPLAY", "PIPEWIRE_REMOTE", "PULSE_SERVER"]:
            env.pop(key, None)
        def fixture(name, incoming=False, width=16, height=16, pattern=None):
            rgb = root / (name + ".rgb")
            pictures = [pattern(n) if pattern else bytes([0, 0, 40+n] if incoming else [20+n, 0, 0]) * (width*height)
                        for n in range(50)]
            rgb.write_bytes(b"".join(pictures))
            pcm = root / (name + ".pcm")
            samples = [(1000 + n % 97, -2000 - n % 89) for n in range(96000)]
            if incoming:
                samples = [(-3000 - n % 83, 4000 + n % 79) for n in range(96000)]
            pcm.write_bytes(struct.pack("<192000h", *(v for frame in samples for v in frame)))
            movie = root / (name + ".mov")
            run([ffmpeg, "-v", "error", "-f", "rawvideo", "-pixel_format", "rgb24", "-video_size", f"{width}x{height}",
                 "-framerate", "25", "-i", rgb, "-f", "s16le", "-ar", "48000", "-ac", "2", "-i", pcm,
                 "-map", "0:v", "-map", "1:a", "-c:v", "rawvideo", "-c:a", "pcm_s16le", "-threads", "1", movie])
            return movie, pictures, samples

        a, pa, sa = fixture("a")
        b, pb, sb = fixture("b", True)
        transform = {"fit": "fit", "rotation": 0, "crop": None}
        def clip(name, asset, track, start, end, at=F(0), fade_in=F(0), fade_out=F(0), audio=False):
            return {"id": name, "asset": asset, "track": track, "stream": 1 if audio else 0,
                    "at": q(at), "range": {"unit": "time" if audio else "frames",
                    "start": q(start) if audio else start, "end": q(end) if audio else end},
                    "fade_in": q(fade_in), "fade_out": q(fade_out), "transform": None if audio else copy.deepcopy(transform)}
        doc = {"format": "freej-edit", "version": 2, "id": "sequence", "revision": 1,
               "assets": [{"id": "a", "path": a.name}, {"id": "b", "path": b.name}],
               "tracks": [{"id": "picture", "kind": "video"}, {"id": "dialogue", "kind": "audio"}],
               "clips": [clip("outgoing", "a", "picture", 5, 30),
                         clip("incoming", "b", "picture", 10, 35, F(4,5), F(1,5)),
                         clip("after-gap", "a", "picture", 40, 45, F(2)),
                         clip("out-audio", "a", "dialogue", F(1,5), F(28,25), audio=True),
                         clip("lead-audio", "b", "dialogue", F(2,5), F(7,5), F(17,25), F(1,50), F(1,50), audio=True)],
               "canvas": {"width": 16, "height": 16}, "cadence": q(F(25)),
               "audio": {"sample_rate": 48000, "channels": 2}}
        project = root / "project.json"
        output = root / "sequence.mkv"
        def call(command, *args, error=None):
            project.write_text(json.dumps(doc))
            result = subprocess.run([str(cli), "edit", command, str(project), *map(str,args), "--json"],
                                    capture_output=True, env=env, timeout=30)
            assert result.stdout, (result.returncode, result.stderr)
            answer = json.loads(result.stdout)
            if error is None:
                assert result.returncode == 0 and answer["ok"], (answer, result.stderr)
            else:
                assert result.returncode != 0 and answer["error"]["code"] == error, answer
            return answer
        def render():
            return call("render", "-o", output)
        def pixels():
            return run([ffmpeg, "-v", "error", "-i", output, "-map", "0:v", "-pix_fmt", "rgb24",
                        "-fps_mode", "passthrough", "-f", "rawvideo", "-"]).stdout
        def pcm():
            return run([ffmpeg, "-v", "error", "-i", output, "-map", "0:a", "-f", "f32le", "-"]).stdout

        info = call("validate")
        assert info["project"] == doc and info["resolved"]["output_frame_count"] == 55
        assert info["resolved"]["sources"][0]["handles"]["before"] == q(F(1,5))
        passed("J-cut-save-reload-and-source-handles")
        answer = render()
        assert answer["frames"] == 55 and answer["samples"] == 105600
        actual = pixels()
        frames = json.loads(run([shutil.which("ffprobe"),"-v","error","-select_streams","v:0",
                                 "-show_frames","-show_entries","frame=best_effort_timestamp_time", "-of","json",output]).stdout)["frames"]
        assert [F(f["best_effort_timestamp_time"]) for f in frames] == [F(n,25) for n in range(55)]
        expected = []
        for n in range(55):
            if n < 20:
                color = (25+n, 0, 0)
            elif n < 25:
                alpha = F(n-20,5)
                color = (int(F(25+n)*(1-alpha)+F(1,2)), 0, int(F(50+n-20)*alpha+F(1,2)))
            elif n < 45:
                color = (0, 0, 50+n-20)
            elif n < 50:
                color = (0,0,0)
            else:
                color = (60+n-50, 0, 0)
            expected.append(bytes(color)*256)
        assert actual == b"".join(expected), "numbered frames, dissolve weights, gap or exact length differs"
        passed("decoded-all-55-frames-dissolve-gap-and-trims")
        values = struct.unpack("<211200f", pcm())
        for n in range(105600):
            for channel in range(2):
                want = sa[n+9600][channel]/32768 if n < 44160 else 0.0
                if 32640 <= n < 80640:
                    position = n - 32640
                    gain = min(F(1), F(position,960), F(48000-position,960))
                    # Individual float contributions, then float summation.
                    value = struct.unpack("f",struct.pack("f",sb[position+19200][channel]/32768*float(gain)))[0]
                    want = struct.unpack("f",struct.pack("f",want+value))[0]
                assert abs(values[n*2+channel]-want) < 2e-8, (n,channel,values[n*2+channel],want)
        passed("decoded-105600-stereo-samples-120ms-lead-and-fades")
        trace = call("explain", "--frame", 22)
        assert [x["source"]["clip"] for x in trace["video"]] == ["outgoing", "incoming"]
        assert trace["video"][1]["alpha"] == q(F(2,5))
        assert [x["source"]["clip"] for x in trace["audio"]] == ["out-audio", "lead-audio"]
        assert call("explain", "--frame", 46)["video"] == []
        passed("explain-overlapping-identities-weights-sample-spans-and-gap")
        original = copy.deepcopy(doc)
        doc["clips"][1]["fade_in"] = q(F(2))
        call("validate", error="invalid_request")
        doc = copy.deepcopy(original)
        doc["clips"][3]["range"]["end"] = q(F(3))
        call("validate", error="invalid_request")
        passed("reject-picture-and-audio-handles-before-render")
        doc = copy.deepcopy(original)
        for source in (a,b):
            source_bytes = source.read_bytes()
            call("render", "-o", source, error="invalid_request")
            assert source.read_bytes() == source_bytes
        passed("every-sequence-source-protected-from-output")

        # A nonuniform portrait raster; MOV display matrix rotates it CCW.
        pattern = lambda n: b"".join(bytes([x*30, y*20, n]) for y in range(8) for x in range(4))
        portrait, _, _ = fixture("portrait", width=4, height=8, pattern=pattern)
        rotated = root / "rotated.mov"
        run([ffmpeg,"-v","error","-display_rotation:v:0","90","-i",portrait,"-c","copy",rotated])
        doc = copy.deepcopy(original)
        doc["assets"] = [{"id":"a","path":rotated.name}]
        doc["tracks"] = [{"id":"picture","kind":"video"}]
        doc["clips"] = [clip("portrait-clip","a","picture",0,1)]
        doc["canvas"] = {"width":8,"height":8}
        render()
        expected = b"".join(bytes([0,0,0]) if y<2 or y>=6 else bytes([(5-y)*30,x*20,0])
                            for y in range(8) for x in range(8))
        assert pixels() == expected
        passed("rotated-portrait-fit-letterbox-independent-raster")
        doc["clips"][0]["transform"]["fit"] = "fill"
        render()
        expected = b"".join(bytes([(3-y//2)*30,(2+x//2)*20,0]) for y in range(8) for x in range(8))
        assert pixels() == expected
        passed("rotated-portrait-fill-center-crop")
        doc["assets"][0]["path"] = portrait.name
        doc["clips"][0]["transform"] = {"fit":"fit","rotation":180,"crop":{"x":1,"y":2,"width":2,"height":4}}
        doc["canvas"] = {"width":2,"height":4}
        render()
        assert pixels() == b"".join(bytes([(2-x)*30,(5-y)*20,0]) for y in range(4) for x in range(2))
        passed("crop-then-explicit-rotation-nearest-pixel-centers")
        # Two tracks with reversed document order prove track ordering dominates.
        doc = copy.deepcopy(original)
        doc["tracks"] = [{"id":"bottom","kind":"video"},{"id":"top","kind":"video"}]
        doc["clips"] = [clip("top-clip","a","top",0,1),clip("bottom-clip","b","bottom",0,1)]
        render()
        assert pixels() == pa[0]
        passed("ordered-video-layers-independent-of-clip-array-order")
        # Half a source sample phase still holds the preceding source sample.
        doc = copy.deepcopy(original)
        doc["clips"] = [clip("short-picture","a","picture",0,1),
                        clip("fractional-audio","a","dialogue",F(1,5)+F(1,96000),F(6,25)+F(1,96000),audio=True)]
        render()
        values = struct.unpack("<3840f",pcm())
        assert values == tuple(v/32768 for frame in sa[9600:11520] for v in frame)
        passed("fractional-source-trim-zero-order-PCM-hold")
        # A non-square source pixel doubles the portrait's display width.
        aspect = root / "aspect.mov"
        run([ffmpeg,"-v","error","-i",portrait,"-map","0:v","-c","copy","-aspect","1:1",aspect])
        probe = json.loads(run([shutil.which("ffprobe"),"-v","error","-show_streams","-of","json",aspect]).stdout)
        assert probe["streams"][0]["sample_aspect_ratio"] == "2:1"
        doc = copy.deepcopy(original)
        doc["assets"] = [{"id":"a","path":aspect.name}]
        doc["tracks"] = [{"id":"picture","kind":"video"}]
        doc["clips"] = [clip("aspect-clip","a","picture",0,1)]
        doc["canvas"] = {"width":8,"height":8}
        render()
        assert pixels() == b"".join(bytes([(x//2)*30,y*20,0]) for y in range(8) for x in range(8))
        passed("pixel-aspect-correction-before-fit")
    print(f"PASS edit-tracks: {count} cases")


if __name__ == "__main__":
    main()
