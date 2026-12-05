#!/usr/bin/env python3
"""Exercise bounded workers and independent random-access file RGB/PCM oracles."""
import hashlib
import json
from pathlib import Path
import shutil
import struct
import subprocess
import sys

sys.dont_write_bytecode = True
from test_probe import run
from test_resolve import workspace

def main():
    build, driver = Path(sys.argv[1]).resolve(), Path(sys.argv[2]).resolve()
    result = run([driver])
    print(result.stdout.decode(), end="")
    assert result.stdout.count(b"PASS ") == 8
    ffmpeg = shutil.which("ffmpeg")
    assert ffmpeg, "independent fixture encoder is required"
    with workspace(build) as root:
        frames = [bytes([n + 10, 70, 200 - n]) * 256 for n in range(12)]
        samples = [(n % 1000 - 500, 500 - n % 1000) for n in range(12 * 1920)]
        (root / "video.rgb").write_bytes(b"".join(frames))
        (root / "audio.s16").write_bytes(struct.pack(f"<{len(samples)*2}h", *(v for frame in samples for v in frame)))
        movie = root / "source.mov"
        run([ffmpeg, "-v", "error", "-f", "rawvideo", "-pixel_format", "rgb24", "-video_size", "16x16",
             "-framerate", "25", "-i", root / "video.rgb", "-f", "s16le", "-ar", "48000", "-ac", "2",
             "-i", root / "audio.s16", "-frames:v", "12", "-c:v", "rawvideo", "-c:a", "pcm_s16le",
             "-threads", "1", movie])
        document = json.loads((Path(__file__).resolve().parents[2] / "doc/editor-example.json").read_text())
        document["assets"][0]["path"] = movie.name
        document["canvas"] = {"width": 16, "height": 16}
        document["clips"][0].update(audio_stream=1, range={"unit": "frames", "start": 0, "end": 12})
        project = root / "project.json"
        project.write_text(json.dumps(document))
        before = {p: hashlib.sha256(p.read_bytes()).hexdigest() for p in (project, movie)}
        records = json.loads(run([driver, project]).stdout)
        assert [r["frame"] for r in records] == [0, 5, 11, 2, 7, 0]
        for record in records:
            n = record["frame"]
            pixel = struct.pack("<I", 0xff000000 | (n + 10) << 16 | 70 << 8 | (200 - n)) * 256
            audio = [v / 32768 for frame in samples[n * 1920:(n + 1) * 1920] for v in frame]
            pcm = struct.pack(f"<{len(audio)}f", *audio)
            assert record["source_frame"] == n
            assert (record["first_sample"], record["end_sample"]) == (n * 1920, (n + 1) * 1920)
            assert record["picture"] == hashlib.sha256(pixel).hexdigest(), record
            assert record["pcm"] == hashlib.sha256(pcm).hexdigest(), record
        assert before == {p: hashlib.sha256(p.read_bytes()).hexdigest() for p in before}
        print("PASS file-project serial/parallel/backward seeks reproduce independent RGB/PCM samples and leave inputs unchanged")
        print("PASS real file decoder observes cooperative cancellation before work")

if __name__ == "__main__":
    main()
