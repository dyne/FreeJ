#!/usr/bin/env python3
"""Independent RGB, sample and geometry oracles for the installed sequence CLI."""
import copy
from fractions import Fraction as F
import hashlib
import json
import os
from pathlib import Path
import shutil
import struct
import subprocess
import sys

sys.dont_write_bytecode = True
from keynote_fixture import create
from test_probe import run
from test_resolve import workspace, document_time as q


def check_source_subtitles(cli, env, root, passed):
    keynote = root / "subtitle-keynote"
    create(keynote)
    project = keynote / "opening.json"
    doc = json.loads(project.read_text())
    source = keynote / "captions.srt"
    blocks = [
        ("1", "01:36:01,960", "01:36:02,000", "Ends at the trim"),
        ("2", "01:36:01,980", "01:36:02,040", "Crosses the in point"),
        ("7", "01:36:10,000", "01:36:10,080", "Été à Zürich\nÀ bientôt, garçon!"),
        ("8", "01:36:10,039", "01:36:10,121", "Overlaps and crosses the split"),
        ("9", "01:36:10,080", "01:36:10,160", "Starts at the split"),
        ("10", "01:36:13,960", "01:36:14,080", "Crosses the out point"),
        ("11", "01:36:14,000", "01:36:14,080", "Starts at the out point"),
    ]
    data = "\n\n".join(f"{n}\n{begin} --> {end}\n{text}" for n, begin, end, text in blocks)
    data = (data + "\n").replace("\n", "\r\n").encode()
    source.write_bytes(data)
    attachment = {"id": "captions", "asset": "recording", "stream": 0, "path": source.name,
                  "sha256": hashlib.sha256(data).hexdigest(), "source_time_base": q(F(1,1000))}
    doc["subtitle_attachments"] = [attachment]
    original, speech = doc["clips"]
    repeated = copy.deepcopy(original)
    repeated.update(id="repeated", at=q(F(18)))
    repeated["range"].update(start=q(F("5769.96")), end=q(F("5770.16")))
    unrelated = dict(copy.deepcopy(repeated), id="unrelated", asset="different-asset", at=q(F(20)))
    doc["assets"].append(dict(doc["assets"][0], id="different-asset"))
    doc["clips"] += [repeated, unrelated]

    def call(command, *args, error=None):
        project.write_text(json.dumps(doc))
        result = subprocess.run([str(cli), "edit", command, str(project), *map(str,args), "--json"],
                                capture_output=True, env=env, cwd=root, timeout=30)
        answer = json.loads(result.stdout)
        if error is None:
            assert result.returncode == 0 and answer["ok"], (answer, result.stderr)
        else:
            assert result.returncode != 0 and (answer["error"]["code"], answer["error"]["field"]) == error, answer
        return answer

    def explain(n):
        return call("explain", "--frame", n)

    def expect(n, *ids):
        active = explain(n)["subtitles"]
        assert [entry["cue"]["id"] for entry in active] == [f"srt-{i}" for i in ids], active
        return active

    resolved = call("validate")["resolved"]["subtitle_attachments"][0]
    original_cue = {"id": "srt-7", "text": blocks[2][3], "begin": q(F(5770)), "end": q(F("5770.08"))}
    assert resolved["id"] == "captions" and resolved["sha256"] == attachment["sha256"]
    assert resolved["source_time_base"] == q(F(1,1000)) and resolved["cues"][2] == original_cue
    assert resolved["source"] == {"asset": "recording", "stream": 0,
                                  "sha256": hashlib.sha256((keynote / "keynote.mkv").read_bytes()).hexdigest()}
    title = explain(124)
    assert not title["subtitles"] and [entry["id"] for entry in title["titles"]] == ["opening"]
    opening, = expect(125, 2)
    assert (opening["begin"], opening["end"]) == (q(F(5)), q(F("5.04")))
    expect(126)
    expect(324)
    first, = expect(325, 7)
    assert first == {"attachment": "captions", "clip": "Keynote", "cue": original_cue, "source": resolved["source"],
                     "begin": q(F(13)), "end": q(F("13.08")),
                     "visible": False, "box": None, "painted_bounds": None}
    _, off_grid = expect(326, 7, 8)
    assert (off_grid["begin"], off_grid["end"]) == (q(F("13.039")), q(F("13.121")))
    expect(327, 8, 9)
    expect(328, 8, 9)
    expect(329)
    last, = expect(424, 10)
    assert (last["begin"], last["end"]) == (q(F("16.96")), q(F(17)))
    expect(425)
    next_use, = expect(451, 7)
    assert next_use == dict(first, clip="repeated", begin=q(F("18.04")), end=q(F("18.12")))
    expect(501)
    passed("source-subtitle-intersections-overlaps-exact-ticks-and-repeated-asset")

    tail = copy.deepcopy(original)
    tail.update(id="tail", at=q(F("13.08")))
    tail["range"]["start"] = original["range"]["end"] = q(F("5770.08"))
    doc["clips"].insert(1, tail)
    assert all(cue["clip"] == "Keynote" for cue in expect(326, 7, 8))
    after_split = expect(327, 8, 9)
    assert all(cue["clip"] == "tail" and cue["begin"] == q(F("13.08")) for cue in after_split)
    assert after_split[0]["cue"] == off_grid["cue"]
    passed("source-subtitle-cue-identity-and-adjacency-survive-split")

    for edited in (original, tail, speech):
        at = edited["at"]
        edited["at"] = q(F(at["num"], at["den"]) + 2)
    doc["titles"][0]["end"] = q(F(7))
    expect(374)
    delayed, = expect(375, 7)
    assert delayed == dict(first, begin=q(F(15)), end=q(F("15.08")))
    original["range"]["start"] = q(F("5762.12"))
    expect(371)
    retrimmed, = expect(372, 7)
    assert retrimmed == dict(first, begin=q(F("14.88")), end=q(F("14.96")))
    passed("source-subtitle-seven-second-opening-and-retrim-remap-source-clock")

    invalid = "invalid_request"
    prefix = "/subtitle_attachments/0/"
    for key, value, code in [
        ("id", doc["id"], invalid),
        ("asset", "missing", invalid),
        ("stream", 1, invalid),
        ("stream", 99, invalid),
        ("source_time_base", q(F(1,25)), invalid),
        ("sha256", "0"*64, "subtitle_digest_mismatch"),
        ("sha256", "bad", invalid),
        ("path", str(source), invalid),
        ("path", "missing.srt", invalid),
    ]:
        doc["subtitle_attachments"][0] = dict(attachment, **{key: value})
        call("validate", error=(code, prefix + key))
    doc["subtitle_attachments"] = [attachment, dict(attachment, id="duplicate-binding")]
    call("validate", error=(invalid, "/subtitle_attachments/1/stream"))
    doc["subtitle_attachments"] = [attachment]
    malformed = b"1\n00:00:00,000 --> 00:00:00,100\n\xff"
    doc["subtitle_attachments"][0] = dict(attachment, sha256=hashlib.sha256(malformed).hexdigest())
    source.write_bytes(malformed)
    call("validate", error=("invalid_json", prefix + "path"))
    source.write_bytes(data)
    doc["subtitle_attachments"][0] = attachment
    call("render", "-o", source, error=(invalid, "/output"))
    assert source.read_bytes() == data
    passed("source-subtitle-attachment-validation-and-input-protection")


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
        def call(command, *args, error=None, cwd=None):
            project.write_text(json.dumps(doc))
            result = subprocess.run([str(cli), "edit", command, str(project), *map(str,args), "--json"],
                                    capture_output=True, env=env, cwd=cwd, timeout=30)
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
        assert all(x["destination"] == {"box": None, "x": 0, "y": 0, "width": 16, "height": 16}
                   for x in trace["video"])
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

        layouts = root / "layouts"
        layouts.mkdir()
        artwork_doc = layouts / "artwork.json"
        artwork_doc.write_text(json.dumps({"width": 2, "height": 2,
                                           "root": {"id": "art", "background": "#053256ff"}}))
        subprocess.run([cli, "edit", "layout", artwork_doc, "--json", "-o", layouts / "artwork.png"],
                       env=env, check=True, capture_output=True, timeout=30)
        scene_path = layouts / "portrait.json"
        scene = {"width": 1080, "height": 1920, "root": {"id": "portrait", "children": [
            {"id": "top", "height": 620, "image": "artwork.png"},
            {"id": "stage", "width": 1080, "height": 608},
            {"id": "bottom", "height": 692, "background": "#053256ff"},
        ]}}
        scene_path.write_text(json.dumps(scene))
        doc = copy.deepcopy(original)
        doc["canvas"] = {"width": 1080, "height": 1920}
        doc["layout_scene"] = "layouts/portrait.json"
        doc["clips"][0]["transform"]["box"] = "stage"
        compare = subprocess.run([cli, "edit", "layout", scene_path, "--json"], cwd=package,
                                 env=env, check=True, capture_output=True, timeout=30)
        box = json.loads(compare.stdout)["boxes"]["stage"]
        geometry = {key: box[key] for key in ("x", "y", "width", "height")}
        assert geometry == {"x": 0, "y": 620, "width": 1080, "height": 608}
        trace = call("explain", "--frame", 22, cwd=package)
        assert trace["video"][0]["destination"] == {"box": "stage", **geometry}
        assert trace["video"][1]["destination"] == {"box": None, "x": 0, "y": 0,
                                                     "width": 1080, "height": 1920}
        passed("portrait-box-matches-clay-from-another-directory")

        bound_doc = copy.deepcopy(doc)
        missing_art = copy.deepcopy(scene)
        missing_art["root"]["children"][0]["image"] = "missing.png"
        scene_path.write_text(json.dumps(missing_art))
        answer = call("validate", error="invalid_request", cwd=package)
        assert answer["error"]["field"] == "/layout_scene" and "/top/image" in answer["error"]["message"], answer
        scene_path.write_text(json.dumps(scene))
        passed("reject-missing-scene-relative-artwork")

        box_field = "/clips/0/transform/box"
        for name, changes, field in [
                ("without-scene", {"layout_scene": None}, box_field),
                ("missing-scene-file", {"layout_scene": "layouts/missing.json"}, "/layout_scene"),
                ("absolute-scene-path", {"layout_scene": str(scene_path)}, "/layout_scene"),
                ("canvas-mismatch", {"canvas": {"width": 1080, "height": 1919}}, "/layout_scene")]:
            doc = copy.deepcopy(bound_doc)
            for key, value in changes.items():
                if value is None:
                    del doc[key]
                else:
                    doc[key] = value
            answer = call("validate", error="invalid_request")
            assert answer["error"]["field"] == field, answer
            passed("reject-box-" + name)

        doc = copy.deepcopy(bound_doc)
        doc["clips"][0]["transform"]["box"] = "missing"
        answer = call("validate", error="invalid_request")
        assert answer["error"]["field"] == box_field, answer
        passed("reject-unknown-named-box")

        doc = copy.deepcopy(bound_doc)
        doc["clips"][3]["transform"] = {"box": "stage"}
        answer = call("validate", error="invalid_request")
        assert answer["error"]["field"] == "/clips/3/transform/box", answer
        passed("reject-named-box-on-audio")

        doc = copy.deepcopy(bound_doc)
        for name, changes in [("empty", {"width": 0}), ("out-of-canvas", {"overlay": {"x": 1}})]:
            invalid_scene = copy.deepcopy(scene)
            invalid_scene["root"]["children"][1].update(changes)
            scene_path.write_text(json.dumps(invalid_scene))
            answer = call("validate", error="invalid_request")
            assert answer["error"]["field"] == box_field, answer
            passed("reject-" + name + "-named-box")

        def slide_file(name, width, height, rgb, repeats=1):
            raw, movie = root / (name + ".rgb"), root / (name + ".mov")
            raw.write_bytes(rgb * repeats)
            run([ffmpeg, "-v", "error", "-f", "rawvideo", "-pixel_format", "rgb24",
                 "-video_size", f"{width}x{height}", "-framerate", "25", "-i", raw,
                 "-c:v", "rawvideo", "-threads", "1", movie])
            return raw, movie

        width, height = 1152, 648
        slide = bytearray(bytes((18, 30, 48)) * (width * height))
        markers = (bytes((241, 20, 32)), bytes((16, 222, 44)), bytes((36, 70, 233)), bytes((242, 210, 14)))
        for (x0, y0), color in zip(((0, 0), (width-40, 0), (0, height-40), (width-40, height-40)), markers):
            for y in range(y0, y0+40):
                offset = (y*width+x0)*3
                slide[offset:offset+40*3] = color*40
        circle = bytes((20, 214, 233))
        for y in range(270, 379):
            for x in range(520, 633):
                if (x-576)**2+(y-324)**2 <= 48**2:
                    offset = (y*width+x)*3
                    slide[offset:offset+3] = circle
        for y in range(80, 175, 3):
            offset = (y*width+65)*3
            slide[offset:offset+300*3] = bytes((230, 235, 250))*300
        raw_slide, slide_movie = slide_file("marked-slide", width, height, slide)

        scene["root"]["children"][0].pop("image")
        scene["root"]["children"][0]["background"] = "#05325680"
        scene["root"]["children"][2]["background"] = "#502c16ff"
        scene_path.write_text(json.dumps(scene))
        font = root / "DejaVuSans.ttf"
        shutil.copyfile(Path(__file__).parent / "fonts" / font.name, font)
        title = {"id": "opening", "text": "Keynote", "begin": q(F(0)), "end": q(F(2,25)),
                 "font": {"path": font.name, "sha256": hashlib.sha256(font.read_bytes()).hexdigest()},
                 "size": 28, "wrap_width": 200, "align": "left", "padding": 0,
                 "foreground": "#ffffffff", "background": "#00000000",
                 "outline": {"width": 0, "color": "#00000000"},
                 "safe": dict.fromkeys(("left", "right", "top", "bottom"), 0),
                 "transform": {"x": 20, "y": 45, "scale": q(F(1)), "rotation": 0}}
        doc = copy.deepcopy(bound_doc)
        doc["assets"] = [{"id": "slide", "path": slide_movie.name}, {"id": "a", "path": a.name}]
        doc["clips"] = [clip("slide-clip", "slide", "picture", 0, 1, F(1,25)),
                        clip("speech", "a", "dialogue", F(1,5), F(7,25), F(1,25), audio=True)]
        doc["titles"] = [title]
        doc.pop("layout_scene")
        render()
        baseline_rgb, baseline_pcm = pixels(), pcm()
        baseline_mapping = call("explain", "--frame", 1)

        def pixel(rgb, width, x, y):
            offset = (y*width+x)*3
            return rgb[offset:offset+3]

        doc["layout_scene"] = "layouts/portrait.json"
        doc["clips"][0]["transform"]["box"] = "stage"
        render()
        framed, framed_pcm = pixels(), pcm()
        picture_bytes = 1080*1920*3
        assert len(framed) == 3*picture_bytes
        opening, footage, after = (framed[n:n+picture_bytes] for n in range(0,len(framed),picture_bytes))
        assert opening == baseline_rgb[:picture_bytes] and b"\xff\xff\xff" in opening
        assert after == bytes(picture_bytes)
        assert footage != baseline_rgb[picture_bytes:2*picture_bytes]
        assert b"\xff\xff\xff" in footage[:110*1080*3], "title overlay must paint above the scene"
        assert pixel(footage,1080,500,619) == bytes((3,25,43))
        assert pixel(footage,1080,500,1227) == bytes(3)
        assert pixel(footage,1080,500,1228) == bytes((80,44,22))
        assert [pixel(footage,1080,x,y) for x,y in ((0,620),(1079,620),(0,1226),(1079,1226))] == list(markers)
        circle_pixels = [(x,y) for y in range(860,990) for x in range(460,620) if pixel(footage,1080,x,y)==circle]
        assert circle_pixels
        xx, yy = zip(*circle_pixels)
        diameter_x, diameter_y = max(xx)-min(xx)+1, max(yy)-min(yy)+1
        assert 88 <= diameter_x <= 92 and abs(diameter_x-diameter_y) <= 1
        passed("portrait-full-slide-corners-circular-mark-alpha-art-and-title")
        mapping = call("explain", "--frame", 1)
        for key in ("source", "source_time", "frame"):
            assert mapping["video"][0][key] == baseline_mapping["video"][0][key]
        expected_pcm = struct.pack("<11520f", *([0]*3840 + [v/32768 for pair in sa[9600:13440] for v in pair]))
        assert framed_pcm == baseline_pcm == expected_pcm and mapping["audio"] == baseline_mapping["audio"]
        passed("bound-cut-keeps-source-times-and-exact-original-pcm")

        doc["clips"][0]["transform"]["sampling"] = "lanczos"
        render()
        lanczos = pixels()[picture_bytes:2*picture_bytes]
        reference = run([ffmpeg, "-v", "error", "-f", "rawvideo", "-pixel_format", "rgb24",
                         "-video_size", f"{width}x{height}", "-i", raw_slide, "-frames:v", "1",
                         "-vf", "scale=1080:607:flags=lanczos+bitexact", "-threads", "1",
                         "-pix_fmt", "rgb24", "-f", "rawvideo", "-"]).stdout
        inside = lanczos[620*1080*3:1227*1080*3]
        assert inside == reference and inside != footage[620*1080*3:1227*1080*3]
        assert lanczos[:620*1080*3] == footage[:620*1080*3] and lanczos[1227*1080*3:] == footage[1227*1080*3:]
        assert call("explain", "--frame", 1)["video"][0]["sampling"] == "lanczos"
        passed("lanczos-portrait-slide-matches-ffmpeg-rgb-reference")

        doc["clips"][0]["transform"]["sampling"] = "unknown"
        answer = call("validate", error="invalid_request")
        assert answer["error"]["field"] == "/clips/0/transform/sampling", answer
        doc["clips"][0]["transform"]["sampling"] = "nearest"
        scene["root"]["children"][0]["image"] = "artwork.png"
        scene_path.write_text(json.dumps(scene))
        for source in (scene_path, layouts / "artwork.png"):
            before = source.read_bytes()
            answer = call("render", "-o", source, error="invalid_request")
            assert answer["error"]["field"] == "/output" and source.read_bytes() == before, answer
        passed("sampling-validation-and-layout-input-output-protection")

        _, shared_slide = slide_file("shared-slide", width, height, slide, repeats=3)
        legacy = copy.deepcopy(doc)
        doc["assets"][0]["path"] = shared_slide.name
        doc["clips"][0]["range"]["end"] = 2
        for key in ("canvas", "layout_scene"):
            del doc[key]
        del doc["clips"][0]["transform"]["box"]
        doc["layouts"] = [
            {"id": "Landscape", "canvas": {"width": 1920, "height": 1080}},
            {"id": "Portrait", "canvas": {"width": 1080, "height": 1920},
             "layout_scene": "layouts/portrait.json",
             "clip_placements": [{"clip": "slide-clip", "box": "stage", "sampling": "lanczos"}],
             "title_placements": [{"title": "opening", "x": 120, "y": 147}]},
        ]
        doc["default_layout"] = "Landscape"
        resolved = call("validate", cwd=package)["resolved"]
        landscape, portrait_layout = resolved["layouts"]
        assert resolved["default_layout"] == "Landscape"
        assert landscape["canvas"] == {"width": 1920, "height": 1080}
        assert portrait_layout["canvas"] == {"width": 1080, "height": 1920}
        full = {"box": None, "x": 0, "y": 0, "width": 1920, "height": 1080}
        stage = {"box": "stage", **geometry}
        assert landscape["video"] == [{"clip": "slide-clip", "destination": full, "sampling": "nearest"}]
        assert portrait_layout["video"] == [{"clip": "slide-clip", "destination": stage, "sampling": "lanczos"}]
        l_title, p_title = landscape["titles"][0], portrait_layout["titles"][0]
        assert (l_title["id"], l_title["begin"], l_title["end"]) == (p_title["id"], p_title["begin"], p_title["end"])
        l_box, p_box = (t["painted_bounds"] for t in (l_title, p_title))
        assert p_box == {**l_box, "x": l_box["x"]+100, "y": l_box["y"]+102}
        before = call("explain", "--frame", 1)
        assert before["video"][0]["source_time"] == q(F(0)) and before["audio"][0]["source_begin"] == q(F(1,5))
        assert before["output"]["first_sample"] == 1920
        passed("one-saved-sequence-measures-two-layouts-and-shared-title-cue")

        patch_path = root / "shared-patch.json"
        patch_path.write_text(json.dumps({
            "format": "freej-edit-patch", "version": 1, "expected_revision": doc["revision"],
            "operations": [
                {"op": "move", "clip": name, "at": q(F(2,25))} for name in ("slide-clip", "speech")
            ] + [
                {"op": "trim", "clip": "slide-clip", "range": {"unit": "frames", "start": 1, "end": 3}},
                {"op": "trim", "clip": "speech", "range": {"unit": "time", "start": q(F(6,25)), "end": q(F(8,25))}},
            ],
        }))
        doc = call("patch", "--patch", patch_path)["project"]
        assert doc["revision"] == 2
        traces, taps, sound = [], [], []
        for layout_id, canvas_width, destination in (("Landscape", 1920, full), ("Portrait", 1080, stage)):
            doc["default_layout"] = layout_id
            gap = call("explain", "--frame", 1)
            assert gap["video"] == gap["audio"] == []
            trace = call("explain", "--frame", 2)
            assert trace.pop("layout") == layout_id
            assert trace.pop("view") == {"id":layout_id,"width":canvas_width,
                                         "height":1080 if layout_id=="Landscape" else 1920}
            assert trace["video"][0].pop("destination") == destination
            assert trace["video"][0].pop("sampling") == ("nearest" if layout_id == "Landscape" else "lanczos")
            traces.append(trace)
            taps.append(call("audio-tap", "--frame", 2, "--tap", "master"))
            render()
            rgb = pixels()
            assert len(rgb) == 4*picture_bytes
            opening, cut = rgb[:picture_bytes], rgb[2*picture_bytes:3*picture_bytes]
            bounds = l_box if layout_id == "Landscape" else p_box
            white = bytes([255])*3
            assert any(pixel(opening, canvas_width, x, y) == white
                       for x in range(bounds["x"], bounds["x"]+bounds["width"])
                       for y in range(bounds["y"], bounds["y"]+bounds["height"]))
            if layout_id == "Landscape":
                assert [pixel(cut, 1920, x, y) for x,y in ((0,0),(1919,0),(0,1079),(1919,1079))] == list(markers)
            else:
                assert cut[620*1080*3:1227*1080*3] == reference
                assert pixel(cut,1080,500,619) == bytes((5,50,86))
                assert pixel(cut,1080,500,1228) == bytes((80,44,22))
            sound.append(pcm())
        assert traces[0] == traces[1]
        trace = traces[0]
        assert trace["video"][0]["source"]["clip"] == "slide-clip"
        assert trace["video"][0]["source_time"] == q(F(1,25))
        assert trace["audio"][0]["source"]["clip"] == "speech"
        assert trace["audio"][0]["source_begin"] == q(F(6,25))
        for span in (trace["output"], {"first_sample": trace["audio"][0]["output_first_sample"],
                                       "end_sample": trace["audio"][0]["output_end_sample"]}):
            assert (span["first_sample"], span["end_sample"]) == (3840, 5760)
        samples = struct.pack("<7680f", *(v/32768 for pair in sa[11520:15360] for v in pair))
        assert sound[0] == sound[1] == bytes(3840*2*4) + samples
        assert taps[0] == taps[1] and taps[0]["pcm_f32le_sha256"] == hashlib.sha256(samples[:1920*2*4]).hexdigest()
        passed("one-move-and-trim-patch-updates-both-layouts-with-exact-shared-PCM")

        named = copy.deepcopy(doc)
        patch_path.write_text(json.dumps({"format": "freej-edit-patch", "version": 1, "expected_revision": 2,
                                         "operations": [{"op": "split", "clip": "slide-clip",
                                                         "time": q(F(3,25)), "new_clip": "slide-tail"}]}))
        split = call("patch", "--patch", patch_path)
        doc = split["project"]
        assert doc["layouts"][1]["clip_placements"][-1] == {"clip": "slide-tail", "box": "stage", "sampling": "lanczos"}
        tail = call("explain", "--frame", 3)["video"][0]
        assert tail["destination"] == stage and tail["source"]["clip"] == "slide-tail"
        patch_path.write_text(json.dumps(split["inverse"]))
        restored = call("patch", "--patch", patch_path)["project"]
        assert restored == {**named, "revision": 4}
        passed("split-and-inverse-preserve-named-clip-placement")

        for field, corrupt in [
                ("/default_layout", lambda d: d.pop("default_layout")),
                ("/default_layout", lambda d: d.update(default_layout="Missing")),
                ("/canvas", lambda d: d.update(canvas=legacy["canvas"])),
                ("/layout_scene", lambda d: d.update(layout_scene=legacy["layout_scene"])),
                ("/clips/0/transform/box", lambda d: d["clips"][0]["transform"].update(box="stage")),
                ("/layouts/1/id", lambda d: d["layouts"][1].update(id="Landscape")),
                ("/layouts/1/layout_scene", lambda d: d["layouts"][1]["canvas"].update(height=1080)),
                ("/layouts/1/clip_placements/0/clip", lambda d: d["layouts"][1]["clip_placements"][0].update(clip="missing")),
                ("/layouts/1/clip_placements/0/clip", lambda d: d["layouts"][1]["clip_placements"][0].update(clip="speech")),
                ("/layouts/1/clip_placements/1/clip", lambda d: d["layouts"][1]["clip_placements"].append(
                    {"clip": "slide-clip", "box": "stage"})),
                ("/layouts/1/clip_placements/0/box", lambda d: d["layouts"][1]["clip_placements"][0].update(box="unknown")),
                ("/layouts/1/title_placements/0/title", lambda d: d["layouts"][1]["title_placements"][0].update(title="missing")),
                ("/layouts/1/title_placements/1/title", lambda d: d["layouts"][1]["title_placements"].append(
                    {"title": "opening", "x": 0, "y": 0})),
        ]:
            doc = copy.deepcopy(named)
            corrupt(doc)
            # Validate every layout even when the malformed layout is secondary.
            if doc.get("default_layout") == "Portrait":
                doc["default_layout"] = "Landscape"
            answer = call("validate", error="invalid_request")
            assert answer["error"]["field"] == field, answer
        passed("reject-duplicate-dangling-and-mixed-layout-references")

        doc = legacy
        backdrop, slide_color = bytes((18,40,64)), bytes((220,80,40))
        _, four_three = slide_file("four-three",4,3,slide_color*12,2)
        scene_path.write_text(json.dumps({"width": 13, "height": 15, "root": {
            "id": "canvas", "background": "#122840ff", "children": [
                {"id": "stage", "width": 9, "height": 5, "overlay": {"x": 2, "y": 3}}]}}))
        doc.pop("titles")
        doc["canvas"] = {"width": 13, "height": 15}
        doc["assets"] = [{"id": "slide", "path": four_three.name}]
        doc["tracks"] = [{"id": "picture", "kind": "video"}]
        doc["clips"] = [clip("slide-clip", "slide", "picture", 0, 1)]
        doc["clips"][0]["transform"]["box"] = "stage"
        render()
        expected = b"".join(slide_color if 3<=x<9 and 3<=y<8 else backdrop
                            for y in range(15) for x in range(13))
        assert pixels() == expected
        passed("four-three-pillarboxes-asymmetrically-in-odd-stage")

        doc["clips"][0]["transform"]["fit"] = "fill"
        render()
        assert pixels() == b"".join(slide_color if 2<=x<11 and 3<=y<8 else backdrop
                                     for y in range(15) for x in range(13))
        passed("fill-covers-the-named-stage-without-painting-outside")

        doc["assets"][0]["path"] = aspect.name
        doc["clips"][0]["transform"].update(fit="fit", rotation=90, crop={"x":1,"y":1,"width":2,"height":3})
        render()
        expected = b"".join(bytes(((2-(2*(2*(y-3)+1))//10)*30, (1+x-5)*20, 0)) if 5<=x<8 and 3<=y<8
                            else backdrop for y in range(15) for x in range(13))
        assert pixels() == expected
        passed("bound-picture-crops-turns-and-fits-non-square-pixels")

        doc["assets"] = [{"id": "slide", "path": four_three.name}, {"id": "a", "path": a.name}]
        doc["tracks"] = [{"id": "lower", "kind": "video"}, {"id": "upper", "kind": "video"}]
        doc["clips"] = [clip("slide-clip", "slide", "upper", 0, 2, fade_in=F(2,25)),
                        clip("lower-clip", "a", "lower", 0, 2)]
        controls = {name: {"value": value, "interpolation": "hold", "keys": []}
                    for name, value in (("x", 1), ("scale", 2), ("opacity", 0.5))}
        doc["clips"][0]["transform"].update(box="stage", controls=controls)
        doc["clips"][1]["transform"]["fit"] = "fill"
        render()
        lower0, lower1 = bytes((20,0,0)), bytes((21,0,0))
        blended = bytes((upper+3*lower+2)//4 for upper,lower in zip(slide_color,lower1))
        expected = lower0*195+b"".join(blended if 2<=x<11 and 3<=y<8 else lower1
                                      for y in range(15) for x in range(13))
        assert pixels() == expected
        passed("bound-paint-clips-animated-geometry-and-preserves-fade-opacity-order")
        check_source_subtitles(cli, env, root, passed)
        from native_create_fixture import exercise
        exercise(cli, package, root, env, passed, build)
    print(f"PASS edit-tracks: {count} cases")


if __name__ == "__main__":
    main()
