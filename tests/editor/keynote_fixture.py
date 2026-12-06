"""Create a short review sequence using the repository's illustrated speech asset."""
import argparse
import hashlib
import json
import shutil
from pathlib import Path
from test_probe import run

REPO = Path(__file__).resolve().parents[2]


def create(directory):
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
    title["transform"]["y"] = 510
    doc["revision"] += 1
    (directory / "revised.json").write_text(json.dumps(doc, indent=2) + "\n")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("new_directory", type=Path)
    create(parser.parse_args().new_directory)
