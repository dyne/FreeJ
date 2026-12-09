#!/usr/bin/env python3
"""Independent byte-layout oracle plus scanner/linear-picture equivalence."""
import hashlib
import json
import os
from pathlib import Path
import shutil
import struct
import subprocess
import sys
import tempfile


def main():
    build, driver = map(Path, sys.argv[1:])
    encoder = shutil.which("ffmpeg")
    probe = shutil.which("ffprobe")
    assert encoder, "test-only ffmpeg is required"
    assert probe, "test-only ffprobe is required"
    count = 0

    def passed(name):
        nonlocal count
        count += 1
        print(f"PASS {name}", flush=True)

    with tempfile.TemporaryDirectory(prefix="edit-video-index-", dir=build / "tests") as scratch:
        root = Path(scratch)
        env = os.environ.copy()
        env.update(XDG_CACHE_HOME=str(root / "cache"), HOME=str(root / "home"))

        def call(*args, call_env=None):
            result = subprocess.run([str(driver), *map(str, args)], env=call_env or env,
                                    capture_output=True, timeout=30)
            assert result.returncode == 0, (args, result.returncode, result.stderr.decode(errors="replace"))
            return json.loads(result.stdout)

        def encode(*args):
            tool_env = env.copy()
            tool_env.pop("LD_LIBRARY_PATH", None)
            result = subprocess.run([encoder, "-v", "error", "-nostdin", *map(str, args)], env=tool_env,
                                    capture_output=True, timeout=30)
            assert result.returncode == 0, result.stderr.decode(errors="replace")

        location = call("root")
        assert Path(location["root"]) == root / "cache/freej/video-index/v1"
        assert Path(location["entry"]).parent == Path(location["root"])
        assert not (root / "cache").exists(), "location lookup must not write"
        for value in (None, "relative-cache"):
            fallback_env = env.copy()
            if value is None:
                fallback_env.pop("XDG_CACHE_HOME")
            else:
                fallback_env["XDG_CACHE_HOME"] = value
            assert Path(call("root", call_env=fallback_env)["root"]) == root / "home/.cache/freej/video-index/v1"
        passed("isolated XDG cache location, user fallback, invalid keys, no location side effects")

        cfr, vfr, bframes, offset, dual = (root / f"{name}.mov" for name in ("cfr", "vfr", "bframes", "offset", "dual"))
        source = ["-f", "lavfi", "-i", "testsrc2=size=32x24:rate=25:duration=1.2"]
        encode(*source, "-pix_fmt", "rgb24", "-c:v", "rawvideo", "-threads", "1", cfr)
        encode(*source, "-vf", "select='not(mod(n,3))+not(mod(n,5))'", "-fps_mode", "vfr",
               "-pix_fmt", "rgb24", "-c:v", "rawvideo", "-threads", "1", vfr)
        encode(*source, "-c:v", "libx264", "-threads", "1", "-bf", "3", "-g", "8", "-x264-params", "scenecut=0", bframes)
        probe_env = env.copy()
        probe_env.pop("LD_LIBRARY_PATH", None)
        types = subprocess.run([probe, "-v", "error", "-show_entries", "frame=pict_type", "-of", "json", str(bframes)],
                               env=probe_env, capture_output=True, timeout=30, check=True)
        assert any(frame["pict_type"] == "B" for frame in json.loads(types.stdout)["frames"]), "fixture must contain B-frames"
        encode("-i", bframes, "-map", "0:v", "-c", "copy", "-output_ts_offset", "3.25", offset)
        # Absolute stream 1 is different content, cadence and GOPs in the same file.
        encode("-i", bframes, "-f", "lavfi", "-i", "testsrc=size=32x24:rate=15:duration=1.2",
               "-map", "0:v", "-map", "1:v", "-c:v:0", "copy", "-c:v:1", "libx264",
               "-threads:v:1", "1", "-pix_fmt:v:1", "yuv420p", "-bf:v:1", "2", "-g:v:1", "6", dual)

        records = []
        for media, stream in ((cfr, 0), (vfr, 0), (bframes, 0), (offset, 0), (dual, 0), (dual, 1)):
            entry = root / f"{media.stem}-{stream}.fjvi"
            report = call("scan", media, stream, entry)
            frames, data = report["frames"], entry.read_bytes()
            assert report["digest"] == hashlib.sha256(media.read_bytes()).hexdigest()
            assert data[:8] == b"FJVIDX\r\n" and struct.unpack_from("<Q", data, 8) == (1,)
            assert data[16:80].decode() == report["compatibility"]
            assert data[80:144].decode() == report["digest"]
            assert struct.unpack_from("<QQ", data, 144) == (stream, len(frames))
            assert len(data) == 160 + 88 * len(frames) + 64
            assert data[-64:].decode() == hashlib.sha256(data[:-64]).hexdigest()
            for n, frame in enumerate(frames):
                expected = [frame["index"], frame["pts"], frame["duration"],
                            *[frame[field][part] for field in ("time_base", "begin", "end") for part in ("num", "den")],
                            int(frame["key_frame"]), frame["seek_pts"]]
                assert struct.unpack_from("<11q", data, 160 + 88 * n) == tuple(expected), (media, stream, n)
            assert call("load", report["digest"], stream, entry)["frames"] == frames
            records.append((media, stream, entry, report))
            passed(f"{media.stem} stream {stream}: {len(frames)} complete frame fields, final duration, anchors, linear seek pictures")

        assert len({f["duration"] for f in records[1][3]["frames"]}) > 1, "VFR fixture must vary frame duration"
        assert records[3][3]["frames"][0]["pts"] > 0, "offset fixture must have a nonzero timestamp"
        assert records[4][3]["frames"] != records[5][3]["frames"], "two streams must differ"
        frames = records[2][3]["frames"]
        assert sum(f["key_frame"] for f in frames) >= 3, "multiple GOPs must exercise preceding-GOP anchors"
        assert any(f["seek_pts"] != f["pts"] for f in frames if f["key_frame"]), "key-frame seek must use preceding GOP"

        _, stream, entry, report = records[2]
        original = entry.read_bytes()
        bad = root / "bad.fjvi"

        def miss(name, data, checksum=False, digest=None, selected=None):
            if checksum:
                data = data[:-64] + hashlib.sha256(data[:-64]).hexdigest().encode()
            bad.write_bytes(data)
            assert call("load", digest or report["digest"], stream if selected is None else selected, bad)["hit"] is False, name
            passed(name)

        def changed(offset, value):
            data = bytearray(original)
            struct.pack_into("<q", data, offset, value)
            return data

        flipped = bytearray(original)
        flipped[200] ^= 0x80
        miss("flipped payload bit", flipped)
        miss("count exceeds allocation bound", changed(152, 2**63 - 1), checksum=True)
        miss("empty frame count", changed(152, 0), checksum=True)
        miss("count disagrees with complete payload", changed(152, len(frames) + 1), checksum=True)
        miss("stale format version", changed(8, 2), checksum=True)
        incompatible = bytearray(original)
        incompatible[16] = ord("0") if original[16] != ord("0") else ord("1")
        miss("incompatible decoder identity", incompatible, checksum=True)
        for length in (0, 7, 159, 223, len(original) - 1, len(original) - 65):
            miss(f"truncated entry at {length}", original[:length])
        miss("trailing bytes", original + b"x")
        miss("wrong source digest", original, digest="f" * 64)
        miss("wrong absolute stream", original, selected=1)
        # Recomputed checksums ensure these reach the semantic validators.
        for name, position, value in (
                ("nonsequential frame index", 160, 1),
                ("NOPTS integer sentinel", 168, -(2**63)),
                ("zero rational denominator", 192, 0),
                ("unrepresentable rational numerator", 200, -(2**63)),
                ("inconsistent presentation begin", 200, 1),
                ("noncanonical rational", 208, 2),
                ("negative rational denominator", 192, -1),
                ("time base exceeds FFmpeg integer range", 192, 2**31),
                ("invalid key flag", 232, 2),
                ("wrong seek anchor", 240, frames[0]["seek_pts"] + 1),
                ("nonincreasing timestamps", 160 + 88 + 8, frames[0]["pts"]),
                ("noncontiguous frame end", 160 + 56, frames[0]["end"]["num"] + 1),
                ("incorrect final duration", 160 + (len(frames) - 1) * 88 + 16, frames[-1]["duration"] + 1)):
            miss(name, changed(position, value), checksum=True)
        oversized = root / "oversized.fjvi"
        with oversized.open("wb") as out:
            out.truncate(160 + 2_000_001 * 88 + 64)
        assert not call("load", report["digest"], stream, oversized)["hit"]
        assert not call("load", report["digest"], stream, root / "absent.fjvi")["hit"]
        passed("oversized and missing on-disk entries are bounded ordinary misses")
    print(f"{count} video index format cases passed")


if __name__ == "__main__":
    main()
