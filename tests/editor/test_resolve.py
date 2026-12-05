#!/usr/bin/env python3
"""Independent frame/sample oracles for the installed exact evaluator."""
import copy
from contextlib import contextmanager
from fractions import Fraction
import hashlib
import json
import os
from pathlib import Path
import shutil
import struct
import subprocess
import sys
import tempfile

sys.dont_write_bytecode = True
from test_probe import run


def q(value):
    return Fraction(value["num"], value["den"])


def document_time(value):
    return {"num": value.numerator, "den": value.denominator}


def ceil(value):
    return -(-value.numerator // value.denominator)


@contextmanager
def workspace(build):
    path = Path(tempfile.mkdtemp(prefix="edit-resolve-", dir=build / "tests"))
    try:
        yield path
    except Exception:
        print(f"Retained failing fixture workspace: {path}")
        raise
    else:
        shutil.rmtree(path)


def main():
    build = Path(sys.argv[1]).resolve()
    driver = Path(sys.argv[2]).resolve()
    ffmpeg, ffprobe = shutil.which("ffmpeg"), shutil.which("ffprobe")
    assert ffmpeg and ffprobe, "independent test-only ffmpeg/ffprobe are required"
    print(run([ffmpeg, "-version"]).stdout.decode().splitlines()[0])
    with workspace(build) as scratch:
        root = Path(scratch)
        package = root / "package"
        run(["cmake", "--install", build, "--prefix", package])
        cli = package / "bin/freej"
        env = os.environ.copy()
        env.update(PATH="/no-runtime-tools", HOME=str(root), SDL_VIDEODRIVER="freej-invalid-driver")
        for name in ["DISPLAY", "WAYLAND_DISPLAY", "PIPEWIRE_REMOTE", "PULSE_SERVER"]:
            env.pop(name, None)
        example = json.loads((package / "share/doc/freej/editor/editor-example.json").read_text())
        count = 0

        def passed(name):
            nonlocal count
            count += 1
            print(f"PASS {name}")

        def call(command, path, *args, error=None, field=None):
            result = subprocess.run([str(cli), "edit", command, str(path), *map(str, args), "--json"],
                                    cwd=root, env=env, capture_output=True, timeout=20)
            answer = json.loads(result.stdout)
            if error is None:
                assert result.returncode == 0 and answer["ok"], (result.returncode, answer, result.stderr)
            else:
                assert result.returncode != 0 and answer["error"]["code"] == error, answer
                if field is not None:
                    assert answer["error"]["field"] == field, answer
            return answer

        def project(movie, start, end, rate=Fraction(25), time=False, audio=True):
            doc = copy.deepcopy(example)
            doc["assets"][0]["path"] = movie.name
            doc["canvas"] = {"width": 16, "height": 16}
            doc["cadence"] = document_time(rate)
            doc["clips"][0].update(audio_stream=1 if audio else None,
                                   range={"unit": "time" if time else "frames", "start": start, "end": end})
            path = root / "project.json"
            path.write_text(json.dumps(doc))
            return path

        def picture(n):
            # Frame identity is encoded in every RGB tile, independently of FreeJ.
            return b"".join(bytes([(n + x) % 256, (n * 3 + y) % 256, (n * 7) % 256])
                            for y in range(16) for x in range(16))

        def fixture(name, frames, rate=Fraction(25), bframes=False, offset=Fraction(0), impulse=None, aac=False):
            rgb = root / (name + ".rgb")
            rgb.write_bytes(b"".join(picture(n) for n in range(frames)))
            pcm = root / (name + ".s16")
            samples = [0] * ceil(Fraction(frames, 1) / rate * 48000)
            if impulse is not None:
                samples[impulse] = 16384
            pcm.write_bytes(struct.pack(f"<{len(samples)}h", *samples))
            movie = root / (name + ".mov")
            codec = ["-c:v", "mpeg4", "-pix_fmt", "yuv420p", "-bf", "2", "-g", "12", "-q:v", "2"] if bframes else ["-c:v", "rawvideo"]
            run([ffmpeg, "-v", "error", "-f", "rawvideo", "-pixel_format", "rgb24", "-video_size", "16x16",
                 "-framerate", str(rate), "-i", rgb, "-itsoffset", str(float(offset)), "-f", "s16le",
                 "-ar", "48000", "-ac", "1", "-i", pcm, "-map", "0:v", "-map", "1:a", *codec,
                 "-threads", "1", "-c:a", "aac" if aac else "pcm_s16le", movie])
            return movie

        def oracle(movie):
            decoded = run([ffmpeg, "-v", "error", "-cpuflags", "0", "-noautorotate", "-i", movie, "-map", "0:v:0", "-an",
                           "-sws_flags", "bicubic+bitexact", "-pix_fmt", "rgb24", "-fps_mode", "passthrough",
                           "-f", "rawvideo", "-"]).stdout
            assert len(decoded) % (16 * 16 * 3) == 0
            pixels = [decoded[i:i + 768] for i in range(0, len(decoded), 768)]
            info = json.loads(run([ffprobe, "-v", "error", "-select_streams", "v:0", "-show_frames", "-show_streams",
                                   "-of", "json", movie]).stdout)
            time_base = Fraction(info["streams"][0]["time_base"])
            frames = info["frames"]
            assert len(frames) == len(pixels)
            return pixels, frames, time_base

        def compare_linear(movie, indices, pixels):
            result = subprocess.run([str(driver), str(movie), *map(str, indices)], capture_output=True,
                                    timeout=20, env=os.environ.copy())
            assert result.returncode == 0, result.stderr
            reports = json.loads(result.stdout)
            for entry in reports:
                assert entry["seek"] == entry["linear"] == hashlib.sha256(pixels[entry["index"]]).hexdigest(), entry

        cfr = fixture("cfr", 160)
        pixels, frame_info, time_base = oracle(cfr)
        assert pixels == [picture(n) for n in range(160)]
        path = project(cfr, 100, 150)
        validation = call("validate", path)["resolved"]
        assert validation["picture_count"] == validation["output_frame_count"] == 50
        assert validation["output_sample_count"] == 96000
        for n in [0, 49, 7, 42, 1, 23]:
            answer = call("explain", path, "--frame", n)
            assert answer["video"]["frame"]["index"] == n + 100
            assert answer["video"]["pixel_sha256"] == hashlib.sha256(picture(n + 100)).hexdigest()
            assert q(answer["source_time"]) == Fraction(n + 100, 25)
            assert answer["audio"]["output_first_sample"] == n * 1920
            assert answer["audio"]["output_end_sample"] == (n + 1) * 1920
        passed("CFR [100,150) gives exactly 50 pictures and 96000 samples")

        bmovie = fixture("bframes", 40, bframes=True)
        bpixels, binfo, bbase = oracle(bmovie)
        (root / "bframes-linear.rgb").write_bytes(b"".join(bpixels))
        assert any(frame["pict_type"] == "B" for frame in binfo), "fixture must contain reorder"
        compare_linear(bmovie, [27, 4, 38, 13, 0, 39, 1, 25], bpixels)
        path = project(bmovie, 0, 40)
        for n in [27, 4, 38, 13, 0, 39, 1, 25]:
            answer = call("explain", path, "--frame", n)
            assert answer["video"]["frame"]["pts"] == binfo[n]["pts"]
            assert q(answer["video"]["frame"]["time_base"]) == bbase
            assert answer["video"]["pixel_sha256"] == hashlib.sha256(bpixels[n]).hexdigest(), (n, answer)
            assert answer["video"]["seek"]["requested_pts"] <= binfo[n]["pts"]
            assert answer["video"]["seek"]["decoded_count"] >= 1
        passed("non-keyframe forward/backward B-frame queries match independent linear decode including EOS")

        # The independent concat clock has starts 0,1,4,6,11,12 in units of 1/25.
        concat = root / "vfr.ffconcat"
        durations = [1, 3, 2, 5, 1, 1]
        lines = ["ffconcat version 1.0"]
        for n, duration in enumerate(durations):
            image = root / f"vfr-{n}.ppm"
            image.write_bytes(b"P6\n16 16\n255\n" + picture(n))
            lines.extend([f"file '{image.name}'", f"duration {duration / 25:.2f}"])
        concat.write_text("\n".join(lines) + "\n")
        vfr = root / "vfr.mov"
        run([ffmpeg, "-v", "error", "-safe", "0", "-f", "concat", "-i", concat,
             "-fps_mode", "vfr", "-c:v", "rawvideo", "-pix_fmt", "rgb24", "-threads", "1", vfr])
        vpixels, vinfo, vbase = oracle(vfr)
        starts = [Fraction(n, 25) for n in [0, 1, 4, 6, 11, 12]]
        assert [Fraction(frame["pts"]) * vbase for frame in vinfo] == starts
        assert vpixels == [picture(n) for n in range(6)]
        compare_linear(vfr, [5, 1, 4, 0, 3], vpixels)
        path = project(vfr, 0, 6, audio=False)
        for n in [12, 2, 7, 0, 11, 4]:
            expected = max(i for i, start in enumerate(starts) if start <= Fraction(n, 25))
            answer = call("explain", path, "--frame", n)
            assert answer["video"]["frame"]["index"] == expected
            assert answer["video"]["frame"]["pts"] == vinfo[expected]["pts"]
            assert answer["video"]["pixel_sha256"] == hashlib.sha256(vpixels[expected]).hexdigest()
        passed("irregular VFR holds identify oracle PTS in both query directions")

        path = project(vfr, document_time(Fraction(3, 50)), document_time(Fraction(23, 50)), time=True, audio=False)
        resolved = call("validate", path)["resolved"]
        assert q(resolved["begin"]) == Fraction(3, 50) and q(resolved["end"]) == Fraction(23, 50)
        assert resolved["boundary_holds"][0]["source_frame"] == 1
        assert q(resolved["boundary_holds"][0]["begin"]) == Fraction(3, 50)
        assert q(resolved["boundary_holds"][-1]["end"]) == Fraction(23, 50)
        answer = call("explain", path, "--frame", 9)
        assert answer["video"]["frame"]["index"] == 3
        assert q(answer["video"]["selected_end"]) == Fraction(11, 25)
        passed("time entry clips first/last displayed holds to the requested intersection")

        for start, end, selected in [(0, 1, 0), (159, 160, 159), (101, 102, 101)]:
            path = project(cfr, start, end)
            result = call("explain", path, "--frame", 0)
            assert result["video"]["frame"]["index"] == selected
            assert result["video"]["pixel_sha256"] == hashlib.sha256(picture(selected)).hexdigest()
            call("explain", path, "--frame", 1, error="invalid_request", field="/frame")
        passed("first, last and one-frame cuts preserve their edge pictures")
        for start, end in [(0, 0), (8, 7), (159, 161)]:
            call("validate", project(cfr, start, end), error="invalid_request")
        for start, end in [(Fraction(1, 25), Fraction(1, 25)), (Fraction(-1, 25), Fraction(1, 25)),
                           (Fraction(159, 25), Fraction(161, 25))]:
            call("validate", project(cfr, document_time(start), document_time(end), time=True), error="invalid_request")
        path = project(cfr, 0, 1)
        call("explain", path, "--frame", -1, error="invalid_request", field="/frame")
        passed("empty, inverted, out-of-bounds intervals and output queries fail structurally")

        path = project(cfr, document_time(Fraction(1, 100)), document_time(Fraction(1, 50)), time=True)
        answer = call("explain", path, "--frame", 0)
        assert answer["output"]["frame_count"] == 1 and q(answer["output"]["end"]) == Fraction(1, 100)
        assert q(answer["video"]["selected_begin"]) == Fraction(1, 100)
        assert q(answer["video"]["selected_end"]) == Fraction(1, 50)
        assert answer["audio"]["source_sample_count"] == answer["audio"]["output_end_sample"] == 480
        passed("a sub-frame time cut clips both picture hold and sample interval")

        rate = Fraction(30000, 1001)
        ntsc = fixture("ntsc", 30, rate=rate)
        path = project(ntsc, 0, 30, rate=rate)
        sample_end = 0
        for n in range(30):
            answer = call("explain", path, "--frame", n)
            audio = answer["audio"]
            assert audio["output_first_sample"] == sample_end == ceil(Fraction(n, 1) / rate * 48000)
            sample_end = audio["output_end_sample"]
            assert sample_end == ceil(Fraction(n + 1, 1) / rate * 48000)
            assert audio["source_sample_count"] == sample_end - audio["output_first_sample"]
        assert sample_end == 48048
        whole = call("validate", path)["resolved"]["output_sample_count"]
        left = call("validate", project(ntsc, 0, 13, rate=rate))["resolved"]["output_sample_count"]
        right = call("validate", project(ntsc, 13, 30, rate=rate))["resolved"]["output_sample_count"]
        assert left + right == whole == 48048
        answer = call("explain", root / "project.json", "--frame", 0)
        assert q(answer["audio"]["first_sample_phase"]) == Fraction(1, 240000)
        assert answer["audio"]["spans"][0]["first_sample"] == left
        passed("30000/1001 cadence partitions exact samples and retains phase across a join")

        impulse = fixture("impulse", 10, offset=Fraction(1, 25), impulse=3840)
        path = project(impulse, 0, 10)
        assert call("explain", path, "--frame", 0)["audio"]["source_sample_count"] == 0
        answer = call("explain", path, "--frame", 3)
        audio = answer["audio"]
        assert q(audio["source_origin"]) == Fraction(1, 25)
        assert audio["output_first_sample"] == 5760
        assert audio["spans"][0]["first_sample"] == 3840
        assert audio["spans"][0]["first_values"] == [0.5]
        assert answer["video"]["pixel_sha256"] == hashlib.sha256(picture(3)).hexdigest()
        for span in audio["spans"]:
            first, end = span["first_sample"], span["end_sample"]
            expected = struct.pack(f"<{end - first}f", *[0.5 if i == 3840 else 0 for i in range(first, end)])
            assert span["pcm_f32le_sha256"] == hashlib.sha256(expected).hexdigest()
        passed("delayed PCM origin and A/V impulse map to the same exact tick")

        primed = fixture("primed", 10, impulse=3000, aac=True)
        decoded_pcm = run([ffmpeg, "-v", "error", "-cpuflags", "0", "-i", primed, "-map", "0:a:0", "-c:a", "pcm_f32le", "-f", "f32le", "-"]).stdout
        independent = struct.unpack(f"<{len(decoded_pcm) // 4}f", decoded_pcm)
        path = project(primed, 0, 10)
        for n in [0, 1, 9]:
            answer = call("explain", path, "--frame", n)
            audio = answer["audio"]
            assert audio["leading_discard"] > 0
            assert q(audio["source_origin"]) == 0
            assert audio["source_sample_count"] == 1920
            for span in audio["spans"]:
                assert abs(span["first_values"][0] - independent[span["first_sample"]]) < 1e-6
                assert abs(span["last_values"][0] - independent[span["end_sample"] - 1]) < 1e-6
        passed("AAC codec priming is discarded once and agrees with independent audible PCM")
        print(f"{count} executed, 0 failed, 0 skipped")


if __name__ == "__main__":
    main()
