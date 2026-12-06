"""Create short review sequences using the repository's synthetic speech."""
import argparse
import copy
import hashlib
import json
import shutil
import tempfile
from pathlib import Path
from test_probe import run

REPO = Path(__file__).resolve().parents[2]


def create(directory, portrait=False, long_form=False):
    directory.mkdir(parents=True, exist_ok=False)
    movie = directory / "keynote.mkv"
    # Preserve the encoded pictures and speech. Shift their real container PTS
    # so the editor must resolve an offset source rather than a zero-based mock.
    run(["ffmpeg", "-v", "error", "-i", REPO / "doc/editor-demo/interview.mov",
         "-map", "0:v", "-map", "0:a", "-c", "copy", "-output_ts_offset", "5762", movie])
    font = directory / "DejaVuSans.ttf"
    shutil.copyfile(REPO / "tests/editor/fonts" / font.name, font)

    def q(n):
        return {"num": n, "den": 1}

    def clip(name, stream, track):
        return {"id": name, "asset": "recording", "stream": stream, "track": track,
                "at": q(5), "range": {"unit": "time", "start": q(5762), "end": q(5774)},
                "fade_in": q(0), "fade_out": q(0),
                "transform": None if stream else {"fit": "fit", "rotation": 0, "crop": None}}

    title = {"id": "opening", "text": "Keynote", "begin": q(0), "end": q(5),
             "font": {"path": font.name, "sha256": hashlib.sha256(font.read_bytes()).hexdigest()},
             "size": 42, "wrap_width": 310, "align": "left", "padding": 0,
             "foreground": "#ffffffff", "background": "#00000000",
             "outline": {"width": 0, "color": "#00000000"},
             "safe": dict.fromkeys(("left", "right", "top", "bottom"), 0),
             "transform": {"x": 20, "y": 45, "scale": q(1), "rotation": 0}}
    doc = {"format": "freej-edit", "version": 2, "revision": 1, "id": "Portrait",
           "assets": [{"id": "recording", "path": movie.name}],
           "tracks": [{"id": "picture", "kind": "video"}, {"id": "sound", "kind": "audio"}],
           "clips": [clip("Keynote", 0, "picture"), clip("Speech", 1, "sound")],
           "canvas": {"width": 360, "height": 640}, "cadence": q(25),
           "audio": {"sample_rate": 48000, "channels": 1}, "titles": [title]}
    (directory / "opening.json").write_text(json.dumps(doc, indent=2) + "\n")
    if portrait or long_form:
        create_portrait(directory, copy.deepcopy(doc))
    if long_form:
        create_long(directory)
    title["transform"]["y"] = 510
    doc["revision"] += 1
    (directory / "revised.json").write_text(json.dumps(doc, indent=2) + "\n")


def create_long(directory):
    """Keep the original two layouts, captions and cut on a 1797.6 s recording."""
    project = json.loads((directory / "subtitle-layouts.json").read_text())
    with tempfile.TemporaryDirectory(dir=directory) as work:
        # A twelve-second loop has real speech and a one-sample marker at
        # its start. Lossless FLAC preserves the marker after muxing.
        loop = Path(work) / "speech.flac"
        run(["ffmpeg", "-v", "error", "-i", REPO / "doc/editor-demo/interview.mov",
             "-map", "0:a", "-af", "aresample=8000,aeval=if(eq(n\\,0)\\,0.75\\,val(0))",
             "-ac", "1", "-t", "12", "-sample_fmt", "s16", loop])
        run(["ffmpeg", "-v", "error", "-f", "lavfi", "-i", "testsrc2=size=96x54:rate=5",
             "-stream_loop", "-1", "-i", loop, "-t", "1797.6", "-map", "0:v", "-map", "1:a",
             "-c:v", "libx264", "-threads:v", "1", "-g", "10", "-keyint_min", "10",
             "-sc_threshold", "0", "-bf", "2", "-c:a", "flac", "-output_ts_offset", "5762",
             directory / "long.mkv"])
    project["assets"] = [{"id": "recording", "path": "long.mkv"}]
    project["subtitle_attachments"][0]["asset"] = "recording"
    for clip in project["clips"]:
        clip.update(asset="recording")
        clip["range"]["end"] = {"num": 37798, "den": 5}
    (directory / "long.json").write_text(json.dumps(project, indent=2) + "\n")
    finish_keynote(directory, project)


def finish_keynote(directory, original):
    project = copy.deepcopy(original)
    project["picture_fade_out"] = {"num": 1, "den": 2}
    for track in project["tracks"]:
        if track["kind"] == "audio":
            track["mix"] = {"gain_db": 11, "limiter": True}
    for clip in project["clips"]:
        if clip["transform"] is None:
            clip.update(fade_in={"num": 2, "den": 25}, fade_out={"num": 1, "den": 2})
    attachment, = project["subtitle_attachments"]
    subtitle = directory / "finished.srt"
    existing = (directory / attachment["path"]).read_text()
    subtitle.write_text(existing.rstrip()+"\n\n3\n02:05:58,900 --> 02:05:59,600\nThe closing slide.\n")
    attachment.update(path=subtitle.name, sha256=hashlib.sha256(subtitle.read_bytes()).hexdigest())
    (directory / "finished.json").write_text(json.dumps(project, indent=2) + "\n")
    return project


class Raster:
    def __init__(self, width, height, color):
        self.width, self.height = width, height
        self.rgb = bytearray(bytes.fromhex(color) * width * height)

    def rectangle(self, x, y, width, height, color):
        row = bytes.fromhex(color) * width
        for line in range(y, y + height):
            position = (line * self.width + x) * 3
            self.rgb[position:position + len(row)] = row

    def save(self, path):
        path.write_bytes(f"P6\n{self.width} {self.height}\n255\n".encode() + self.rgb)


def create_portrait(directory, doc):
    art = directory / "portrait-layout"
    art.mkdir()
    with tempfile.TemporaryDirectory(dir=directory) as work:
        work = Path(work)
        upper = Raster(1080, 620, "172532")
        upper.rectangle(64, 546, 112, 6, "8cbbaa")
        upper.rectangle(64, 576, 952, 2, "405962")
        lower = Raster(1080, 692, "172532")
        lower.rectangle(64, 518, 952, 2, "405962")
        lower.rectangle(64, 546, 112, 6, "8cbbaa")
        for name, plate in (("upper", upper), ("lower", lower)):
            ppm = work / (name + ".ppm")
            plate.save(ppm)
            run(["ffmpeg", "-v", "error", "-i", ppm, "-frames:v", "1",
                 "-threads", "1", art / (name + ".png")])

        # A readable signal diagram plus high-frequency strokes and four raster
        # markers make the resized slide easy to inspect at both scales.
        slide = Raster(1152, 648, "efece3")
        slide.rectangle(72, 143, 1008, 2, "879489")
        for y in range(220, 550, 57):
            slide.rectangle(72, y, 1008, 1, "a9b5a9")
        slide.rectangle(72, 371, 171, 7, "183447")
        slide.rectangle(238, 256, 7, 122, "183447")
        slide.rectangle(238, 256, 548, 7, "183447")
        slide.rectangle(779, 256, 7, 122, "183447")
        slide.rectangle(779, 371, 301, 7, "183447")
        for x in range(411, 670, 4):
            slide.rectangle(x, 435, 1, 75, "447364")
        for x, y, color in [(0, 0, "a63732"), (1104, 0, "34785b"),
                            (0, 600, "2c638b"), (1104, 600, "bc7d21")]:
            slide.rectangle(x, y, 48, 48, color)
        ppm = work / "slide.ppm"
        slide.save(ppm)
        png = work / "slide.png"
        labels = ("drawtext=fontfile=DejaVuSans.ttf:text='Signal and timing':"
                  "x=72:y=64:fontsize=52:fontcolor=0x183447,"
                  "drawtext=fontfile=DejaVuSans.ttf:text='Sampling interval':"
                  "x=411:y=527:fontsize=24:fontcolor=0x31564a")
        run(["ffmpeg", "-v", "error", "-i", ppm, "-vf", labels, "-frames:v", "1",
             "-threads", "1", png], cwd=directory)
        run(["ffmpeg", "-v", "error", "-framerate", "1/12", "-i", png,
             "-frames:v", "1", "-c:v", "ffv1", "-pix_fmt", "bgr0", "-g", "1",
             "-threads", "2", "-output_ts_offset", "5762", directory / "slide.mkv"])

    scene = {"width": 1080, "height": 1920, "root": {"id": "frame", "children": [
        {"id": "upper", "height": 620, "image": "upper.png", "imageFit": "contain"},
        {"id": "stage", "width": 1080, "height": 608},
        {"id": "lower", "height": 692, "image": "lower.png", "imageFit": "contain"},
        {"id": "caption-region", "width": 1080, "height": 520,
         "overlay": {"anchor": "top-left", "x": 0, "y": 1400, "z": 1}},
    ]}}
    (art / "scene.json").write_text(json.dumps(scene, indent=2) + "\n")
    doc["canvas"] = {"width": 1080, "height": 1920}
    doc["layout_scene"] = "portrait-layout/scene.json"
    doc["assets"].append({"id": "slide", "path": "slide.mkv"})
    pic = doc["clips"][0]
    pic.update(asset="slide", id="Slide")
    pic["transform"].update(box="stage", sampling="lanczos")
    title = doc["titles"][0]
    title["size"] *= 3
    title["wrap_width"] *= 3
    title["transform"].update(x=60, y=135)
    (directory / "portrait.json").write_text(json.dumps(doc, indent=2) + "\n")
    shared = copy.deepcopy(doc)
    shared["id"] = "Keynote"
    landscape = {"id": "Landscape", "canvas": {"width": 1920, "height": 1080}}
    transform = shared["clips"][0]["transform"]
    portrait = {"id": "Portrait", "canvas": shared.pop("canvas"),
                "layout_scene": shared.pop("layout_scene"),
                "clip_placements": [{"clip": pic["id"], "box": transform.pop("box"),
                                     "sampling": transform.pop("sampling")}],
                "title_placements": [{"title": title["id"], "x": 60, "y": 1530}]}
    shared.update(default_layout="Landscape", layouts=[landscape, portrait])
    (directory / "layouts.json").write_text(json.dumps(shared, indent=2) + "\n")
    add_subtitles(directory, shared)
    title["transform"]["y"] = 1530
    doc["revision"] += 1
    (directory / "portrait-revised.json").write_text(json.dumps(doc, indent=2) + "\n")


def add_subtitles(directory, project):
    source = directory / "keynote.srt"
    data = ("1\r\n01:36:10,000 --> 01:36:11,200\r\n"
            "The slide stays whole.\r\nRead the signal where the timing changes.\r\n\r\n"
            "2\r\n01:36:10,400 --> 01:36:11,600\r\n"
            "The interval is marked below.\r\n").encode()
    source.write_bytes(data)
    project["subtitle_attachments"] = [{"id": "keynote-captions", "asset": "slide", "stream": 0,
                                        "path": source.name, "sha256": hashlib.sha256(data).hexdigest(),
                                        "source_time_base": {"num": 1, "den": 1000}}]
    landscape, portrait = project["layouts"]
    landscape["subtitle_style"] = {"visible": False}
    portrait["subtitle_style"] = {"visible": True, "role": "caption", "box": "caption-region"}
    project["design"] = {
        "colors": {"caption-ink": "#ffffffff", "clear": "#00000000"},
        "roles": {"caption": {
            "font": project["titles"][0]["font"], "size": 54, "wrap_width": 912, "align": "center",
            "padding": 8, "foreground": "$caption-ink", "background": "$clear",
            "outline": {"width": 0, "color": "$clear"}, "anchor": "top-center",
            "safe": {"left": 64, "right": 64, "top": 50, "bottom": 96},
            "transform": {"x": 0, "y": 0, "scale": {"num": 1, "den": 1}, "rotation": 0},
        }},
    }
    (directory / "subtitle-layouts.json").write_text(json.dumps(project, indent=2) + "\n")
    add_caption_glossary(directory, project)


def add_caption_glossary(directory, project):
    examples = [
        "Bib shrink and bib-shrinks.",
        "Lip shrinks and lip-shrink.",
        "kip-shrink and Kip shrinks.",
        "NIP SHRINKS and NiP - shrink.",
        "shrink, Shrinks, ECBSA and ecbsa.",
        "shard 56, ShArD-56 and Bloxham Research.",
        "bloxham-research, slh dsa, SLHDSA and slh-dsa.",
        "BIP SHRINCS, SHRINCS, ECDSA, SHA-256, Blockstream Research and SLH-DSA.",
        "preshrink, shrinkwrap, Éshrink, ECBSAx, shard 560 and Bloxham Researcher.",
        "Shrink the diagram.",
        "À Zürich, use (ECBSA).",
    ]
    source = directory / "glossary.srt"
    # Each example occupies 320 ms across the last four source seconds.
    def clock(offset):
        return f"01:36:{10 + offset//1000:02},{offset%1000:03}"
    srt = "\n\n".join(f"{i+1}\n{clock(i*320)} --> {clock((i+1)*320)}\n{text}"
                        for i, text in enumerate(examples)).encode()
    source.write_bytes(srt + b"\n")
    project = copy.deepcopy(project)
    attachment = project["subtitle_attachments"][0]
    attachment.pop("caption_overrides", None)
    attachment.update(path=source.name, sha256=hashlib.sha256(source.read_bytes()).hexdigest())
    project["caption_glossary"] = [
        {"replacement": "BIP SHRINCS", "variants": [f"{prefix} {word}"
         for prefix in ("bib", "lip", "kip", "nip") for word in ("shrink", "shrinks")]},
        {"replacement": "SHRINCS", "variants": ["shrink", "shrinks"]},
        {"replacement": "ECDSA", "variants": ["ECBSA"]},
        {"replacement": "SHA-256", "variants": ["shard 56"]},
        {"replacement": "Blockstream Research", "variants": ["Bloxham Research"]},
        {"replacement": "SLH-DSA", "variants": ["SLH DSA", "SLHDSA"]},
    ]
    (directory / "glossary-layouts.json").write_text(json.dumps(project, indent=2) + "\n")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("new_directory", type=Path)
    parser.add_argument("--portrait", action="store_true", help="also generate the framed portrait and shared-layout subtitle examples")
    parser.add_argument("--long", action="store_true", help="also generate the 30-minute shared-layout profiling fixture")
    args = parser.parse_args()
    create(args.new_directory.resolve(), portrait=args.portrait, long_form=args.long)
