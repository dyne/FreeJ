"""Render one quote treatment at 16:9 and 9:16. Requires FreeJ and Python 3.11+."""
import argparse
import json
import struct
from fractions import Fraction
from pathlib import Path
import shutil
import tempfile

from interview import Editor, END, FPS, LINES, clip, digest, q, write


def make_project(font):
    quote = {
        "font": {"path": font.name, "sha256": digest(font)}, "size": 28, "wrap_width": 484,
        "align": "left", "padding": 8, "foreground": "$ink", "background": "$backdrop",
        "outline": {"width": 0, "color": "#00000000"}, "anchor": "bottom-left",
        "safe": {"left": 24, "top": 24, "right": 24, "bottom": 24},
        "transform": {"x": 0, "y": -36, "scale": q(1), "rotation": 0},
    }
    speaker = {**quote, "size": 15, "wrap_width": 210, "padding": 4, "foreground": "$accent",
               "transform": {**quote["transform"], "y": 0}}
    picture = clip("picture", "interview", "video", 0, 0, 0, END, True)
    picture["transform"]["fit"] = "fill"
    return {
        "format": "freej-edit", "version": 2, "id": "river-quotes", "revision": 1,
        "design": {"colors": {"ink": "#fff5dbff", "backdrop": "#102126ed", "accent": "#b2ddd2ff"},
                   "roles": {"quote": quote, "speaker-name": speaker},
                   "formats": {"portrait": {"quote": {"size": 26, "wrap_width": 286}}}},
        "assets": [{"id": "interview", "path": "interview.mov"}, {"id": "bed", "path": "river-bed.wav"}],
        "tracks": [{"id": "video", "kind": "video"}, {"id": "dialogue", "kind": "audio"},
                   {"id": "music", "kind": "audio", "mix": {"gain": 0.18}}],
        "clips": [picture, clip("voice", "interview", "dialogue", 1, 0, 0, END),
                  clip("music-bed", "bed", "music", 0, 0, 0, END)],
        "cadence": q(FPS), "audio": {"sample_rate": 48000, "channels": 2, "master_gain": 0.8},
        "titles": [{"id": "speaker", "role": "speaker-name", "text": "Field recordist",
                    "begin": q(0), "end": q(END)}] + [
            {"id": f"quote-{i}", "role": "quote", "text": line, "begin": q(start), "end": q(end)}
            for i, (start, end, line) in enumerate(LINES, 1)],
        "audio_reactions": [{"id": "bass-pulse", "target": {"kind": "clip", "id": "picture", "parameter": "scale"},
                             "tap": "pre:music", "feature": "band:bass", "analysis": {"window": 1024, "hop": 256},
                             "gain": 0.4, "bias": 1, "min": 1, "max": 1.035,
                             "attack": q(Fraction(1, 25)), "release": q(Fraction(1, 6))}],
    }


def background_detail(bitmap, canvas, box):
    """Mean horizontal luma change under the quote in FreeJ's 24-bit BMP swatch."""
    pixels = bitmap.read_bytes()
    offset, = struct.unpack_from("<I", pixels, 10)
    width, height = struct.unpack_from("<ii", pixels, 18)
    stride = (width * 3 + 3) & ~3
    x0 = box["x"] * width // canvas["width"]
    x1 = (box["x"] + box["width"]) * width // canvas["width"]
    y0 = box["y"] * height // canvas["height"]
    y1 = (box["y"] + box["height"]) * height // canvas["height"]
    total = 0
    for y in range(y0, y1):
        previous = None
        for x in range(x0, x1):
            index = offset + (height - 1 - y) * stride + x * 3
            b, g, r = pixels[index:index+3]
            luma = (29*b + 150*g + 77*r) / 256
            if previous is not None:
                total += abs(luma - previous)
            previous = luma
    return total / max(1, (x1 - x0 - 1) * (y1 - y0))


def sample_backgrounds(editor, project, output, moments, titles):
    detail = {}
    boxes = {t["id"]: t["painted_bounds"] for t in titles}
    with tempfile.NamedTemporaryFile("w", dir=output, suffix=".json") as clean, tempfile.TemporaryDirectory() as work:
        json.dump({**project, "titles": []}, clean)
        clean.flush()
        for label, frame in moments.items():
            swatch = Path(work) / label
            editor.call("swatch", clean.name, "--frame", frame, "-o", swatch)
            detail[label] = background_detail(swatch / "after.bmp", project["canvas"], boxes[label])
    return detail


def render_formats(editor, output, project):
    for name, width, height in (("landscape", 640, 360), ("portrait", 360, 640)):
        project["canvas"] = {"width": width, "height": height}
        # The speaker is right of center in the original 640x360 composition.
        project["clips"][0]["transform"]["crop"] = (
            {"x": 286, "y": 0, "width": 204, "height": 360} if name == "portrait" else None)
        path = output / f"{name}.json"
        write(path, project)
        resolved = editor.call("validate", path)["resolved"]
        for title in resolved["titles"]:
            if title["safe_overflow_edges"] or title["clipped_edges"]:
                raise ValueError(f"{name}: {title['id']} outside safe area")
        curve = resolved["audio_reactions"][0]["curve"]
        accent = max(curve, key=lambda point: point["raw"])
        if max(p["value"] for p in curve) == min(p["value"] for p in curve):
            raise ValueError("Soundtrack did not move the picture")
        # Sample each spoken line so the reviewer can compare the backgrounds
        # and line breaks. The fourth sample comes from the actual soundtrack.
        moments = {f"quote-{i}": int((a + b) * FPS / 2) for i, (a, b, _) in enumerate(LINES, 1)}
        detail = sample_backgrounds(editor, project, output, moments, resolved["titles"])
        longest = max((cue for cue in project["titles"] if cue["role"] == "quote"), key=lambda cue: len(cue["text"]))
        moments["bass-accent"] = accent["frame"]
        for label, frame in moments.items():
            editor.call("swatch", path, "--frame", frame, "-o", output / f"{name}-{label}")
        delivery = output / f"{name}.mkv"
        editor.call("render", path, "--preset", "reference", "-o", delivery)
        verification = editor.call("verify", path, delivery, "--target", "technical")
        if verification["issue_count"]:
            raise ValueError(f"{name}: {verification['issues']}")
        write(output / f"{name}-review.json", {"moments": moments, "longest_quote": longest["id"],
                                              "busiest_sample": max(detail, key=detail.get),
                                              "background_detail": detail, "verification": verification,
                                              "title_bounds": resolved["titles"]})


def main():
    here = Path(__file__).resolve().parent
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--output", type=Path, required=True, help="new directory")
    parser.add_argument("--freej", default="freej", help="FreeJ binary on PATH or explicit path")
    parser.add_argument("--font", type=Path, default=here / "DejaVuSans.ttf")
    args = parser.parse_args()
    binary = shutil.which(args.freej)
    if not binary:
        parser.error("FreeJ executable not found")
    output = args.output.resolve()
    # Read all inputs before claiming the destination. Preserve existing edits.
    sources = [args.font.resolve(strict=True), here / "interview.mov", here / "river-bed.wav"]
    output.mkdir()
    for source in sources:
        shutil.copyfile(source, output / source.name)
    project = make_project(output / sources[0].name)
    with tempfile.TemporaryDirectory() as home:
        editor = Editor(Path(binary).resolve(), here, output, Path(home))
        render_formats(editor, output, project)


if __name__ == "__main__":
    main()
