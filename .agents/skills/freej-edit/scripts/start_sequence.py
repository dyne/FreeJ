"""Create a validated FreeJ sequence from a selected picture and/or sound stream."""
import argparse
from fractions import Fraction
import json
import os
from pathlib import Path
import tempfile

from freej_edit import edit


def rational(value):
    return {"num": value.numerator, "den": value.denominator}


def create(args):
    project = args.project.absolute()
    zero = rational(0)
    assets = {}
    tracks = []
    clips = []
    for kind, path, index in (("video", args.video, args.video_stream),
                              ("audio", args.audio, args.audio_stream)):
        if path is None:
            if index is not None:
                raise ValueError(f"--{kind}-stream requires --{kind}")
            continue
        path = path.resolve(strict=True)
        if path not in assets:
            assets[path] = (f"asset-{len(assets)+1}", edit("probe", path)["streams"])
        asset, streams = assets[path]
        matches = [s for s in streams if s["type"] == kind and s["decodable"]
                   and (index is None or s["index"] == index)]
        if len(matches) != 1:
            raise ValueError(f"{path}: choose one decodable {kind} stream by absolute index; "
                             f"available: {[s['index'] for s in streams if s['type'] == kind and s['decodable']]}")
        stream = matches[0]
        # Some containers (including WAV) omit stream start metadata.
        # Let native validation check zero against the decoded source handles.
        start = stream["start"]
        begin = Fraction(start["num"], start["den"]) if start is not None else Fraction(0)
        tracks.append({"id": kind, "kind": kind})
        clips.append({"id": f"{kind}-1", "asset": asset, "track": kind, "stream": stream["index"],
                      "at": zero, "range": {"unit": "time", "start": rational(begin),
                                            "end": rational(begin + args.duration)},
                      "fade_in": zero, "fade_out": zero,
                      "transform": {"fit": "fit", "crop": None, "rotation": 0} if kind == "video" else None})
    if not clips:
        raise ValueError("supply --video, --audio, or both")
    document = {"format": "freej-edit", "version": 2, "revision": 1, "id": "sequence",
                "assets": [{"id": asset, "path": os.path.relpath(path, project.parent)}
                           for path, (asset, _) in assets.items()],
                "tracks": tracks, "clips": clips, "canvas": dict(zip(("width", "height"), args.size)),
                "cadence": rational(args.fps), "audio": {"sample_rate": 48000, "channels": 2}}
    with tempfile.NamedTemporaryFile(mode="w", dir=project.parent, suffix=".json") as candidate:
        json.dump(document, candidate, indent=2)
        candidate.write("\n")
        candidate.flush()
        edit("validate", candidate.name)
        os.link(candidate.name, project)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("project", type=Path, help="new JSON file in an existing directory")
    for kind in ("video", "audio"):
        parser.add_argument("--" + kind, type=Path)
        parser.add_argument("--" + kind + "-stream", type=int)
    parser.add_argument("--duration", required=True, type=Fraction, help="source excerpt in seconds, e.g. 3/2")
    parser.add_argument("--fps", type=Fraction, default=Fraction(25))
    parser.add_argument("--size", type=int, nargs=2, default=(640, 360), metavar=("WIDTH", "HEIGHT"))
    args = parser.parse_args()
    try:
        create(args)
    except (ValueError, OSError, RuntimeError) as exc:
        parser.exit(1, f"{exc}\n")
    print(args.project)
