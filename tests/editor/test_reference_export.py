#!/usr/bin/env python3
"""Installed reference exports, decoded by independent system tools."""
import copy
from fractions import Fraction
import hashlib
import json
import os
from pathlib import Path
import select
import shutil
import signal
import struct
import subprocess
import sys
import time

sys.dont_write_bytecode = True
from test_probe import run
from test_resolve import workspace, document_time, ceil


def main():
    build = Path(sys.argv[1]).resolve()
    publication_barrier = Path(sys.argv[2]).resolve()
    assert publication_barrier.is_file(), "built publication-window test shim is required"
    publication_mode = sys.argv[3]
    assert publication_mode in ["preload", "inprocess"]
    ffmpeg, ffprobe = shutil.which("ffmpeg"), shutil.which("ffprobe")
    assert ffmpeg and ffprobe, "independent test-only ffmpeg/ffprobe are required"
    print(run([ffmpeg, "-version"]).stdout.decode().splitlines()[0])
    with workspace(build) as root:
        package = root / "package"
        run(["cmake", "--install", build, "--prefix", package])
        cli = package / "bin/freej"
        env = os.environ.copy()
        env.update(PATH="/no-runtime-tools", HOME=str(root), SDL_VIDEODRIVER="freej-invalid-driver")
        for key in ["DISPLAY", "WAYLAND_DISPLAY", "PIPEWIRE_REMOTE", "PULSE_SERVER"]:
            env.pop(key, None)
        sample_count = 160 * 1920
        stereo = [(n % 2000 - 1000, 1000 - n % 2000) for n in range(sample_count)]
        stereo[120 * 1920 - 1920] = (16384, -8192)
        pcm = root / "source.s16"
        pcm.write_bytes(struct.pack(f"<{sample_count * 2}h", *(v for frame in stereo for v in frame)))
        pictures = [bytes([n, n % 100, 255 - n]) * 256 for n in range(160)]
        rgb = root / "source.rgb"
        rgb.write_bytes(b"".join(pictures))

        def fixture(name, frames=160, rate=Fraction(25)):
            movie = root / name
            run([ffmpeg, "-v", "error", "-f", "rawvideo", "-pixel_format", "rgb24", "-video_size", "16x16",
                 "-framerate", str(rate), "-i", rgb, "-itsoffset", "0.04", "-f", "s16le", "-ar", "48000",
                 "-ac", "2", "-i", pcm, "-map", "0:v", "-map", "1:a", "-frames:v", frames,
                 "-c:v", "rawvideo", "-c:a", "pcm_s16le", "-threads", "1", movie])
            return movie

        movie = fixture("source.mov")
        example = json.loads((package / "share/doc/freej/editor/editor-example.json").read_text())
        project_path = root / "project.json"
        output = root / "delivery.mkv"
        count = 0

        def passed(name):
            nonlocal count
            count += 1
            print(f"PASS {name}")

        def project(start, end, asset=movie, rate=Fraction(25), audio=True):
            doc = copy.deepcopy(example)
            doc["assets"][0]["path"] = asset.name
            doc["canvas"] = {"width": 16, "height": 16}
            doc["cadence"] = document_time(rate)
            doc["clips"][0].update(audio_stream=1 if audio else None,
                                   range={"unit": "frames", "start": start, "end": end})
            project_path.write_text(json.dumps(doc))
            return doc

        def render(destination=output, error=None):
            result = subprocess.run([str(cli), "edit", "render", str(project_path), "-o", str(destination), "--json"],
                                    capture_output=True, env=env, cwd=root, timeout=30)
            answer = json.loads(result.stdout)
            if error is None:
                assert result.returncode == 0 and answer["ok"], (result.returncode, answer, result.stderr)
            else:
                assert result.returncode != 0 and answer["error"]["code"] == error, answer
            return answer

        def decode(destination):
            pixels = run([ffmpeg, "-v", "error", "-cpuflags", "0", "-i", destination, "-map", "0:v:0", "-an",
                          "-pix_fmt", "rgb24", "-fps_mode", "passthrough", "-f", "rawvideo", "-"]).stdout
            sound = run([ffmpeg, "-v", "error", "-cpuflags", "0", "-i", destination, "-map", "0:a:0", "-vn",
                         "-c:a", "pcm_f32le", "-f", "f32le", "-"]).stdout
            return pixels, sound

        def expected_pcm(first, end):
            values = [v / 32768 for frame in stereo[first:end] for v in frame]
            return struct.pack(f"<{len(values)}f", *values)

        project(100, 150)
        answer = render()
        assert answer["frames"] == 50 and answer["samples"] == 96000
        decoded, sound = decode(output)
        assert decoded == b"".join(pictures[100:150])
        assert sound == expected_pcm(190080, 286080)
        assert struct.unpack_from("<2f", sound, 38400 * 8) == (0.5, -0.25)
        passed("installed FFV1/PCM export preserves every picture and channel sample including A/V impulse")
        streams = json.loads(run([ffprobe, "-v", "error", "-show_streams", "-show_format", "-of", "json", output]).stdout)
        assert [s["codec_name"] for s in streams["streams"]] == ["ffv1", "pcm_f32le"]
        assert streams["streams"][1]["sample_rate"] == "48000" and streams["streams"][1]["channels"] == 2
        assert abs(Fraction(streams["format"]["duration"]) - 2) <= Fraction(1, 1000)
        frames = json.loads(run([ffprobe, "-v", "error", "-select_streams", "v:0", "-show_frames", "-of", "json", output]).stdout)["frames"]
        base = Fraction(streams["streams"][0]["time_base"])
        assert [Fraction(f["pts"]) * base for f in frames] == [Fraction(n, 25) for n in range(50)]
        passed("independent stream properties, duration and monotonic presentation timestamps")
        good = output.read_bytes()
        render()
        assert output.read_bytes() == good
        passed("reference extraction is reproducible without a runtime ffmpeg or realtime clock")

        ntsc = fixture("ntsc.mov", frames=30, rate=Fraction(30000, 1001))
        parts = []
        for start, end in [(0, 13), (13, 30), (0, 30)]:
            project(start, end, asset=ntsc, rate=Fraction(30000, 1001))
            destination = root / f"ntsc-{start}-{end}.mkv"
            result = render(destination)
            _, samples = decode(destination)
            assert len(samples) == result["samples"] * 8
            probe = json.loads(run([ffprobe, "-v", "error", "-show_format", "-of", "json", destination]).stdout)
            expected_duration = Fraction(end - start, 1) / Fraction(30000, 1001)
            assert abs(Fraction(probe["format"]["duration"]) - expected_duration) <= Fraction(1, 1000)
            parts.append(samples)
        assert parts[0] + parts[1] == parts[2]
        assert len(parts[2]) == 48048 * 8
        assert parts[2][:1920 * 8] == bytes(1920 * 8)
        passed("independent 30000/1001 exports retain sample phase across a join and delayed-stream silence")

        project(159, 160, audio=False)
        silent = root / "silent.mkv"
        render(silent)
        info = json.loads(run([ffprobe, "-v", "error", "-show_streams", "-of", "json", silent]).stdout)
        assert len(info["streams"]) == 1
        pixels = run([ffmpeg, "-v", "error", "-i", silent, "-pix_fmt", "rgb24", "-f", "rawvideo", "-"]).stdout
        assert pixels == pictures[159]
        passed("one-frame EOS extraction and explicit audio omission")

        doc = project(0, 1)
        doc["clips"][0]["range"] = {"unit": "time", "start": document_time(Fraction(1, 100)),
                                      "end": document_time(Fraction(1, 50))}
        project_path.write_text(json.dumps(doc))
        partial = root / "partial.mkv"
        result = render(partial)
        pixels, samples = decode(partial)
        assert result["frames"] == 1 and result["samples"] == 480
        assert pixels == pictures[0] and samples == bytes(480 * 8)
        probe = json.loads(run([ffprobe, "-v", "error", "-show_format", "-of", "json", partial]).stdout)
        assert Fraction(probe["format"]["duration"]) == Fraction(1, 100)
        passed("a sub-frame time cut writes its exact clipped final duration and PCM span")

        project(100, 150)
        for change in ["canvas", "rate", "precision"]:
            invalid = project(100, 150)
            if change == "canvas":
                invalid["canvas"]["width"] = 32
            elif change == "rate":
                invalid["audio"]["sample_rate"] = 44100
            else:
                invalid["clips"][0]["range"] = {"unit": "time", "start": document_time(Fraction(0)),
                                                  "end": document_time(Fraction(1, 10000))}
            project_path.write_text(json.dumps(invalid))
            render(error="unavailable_capability")
            assert output.read_bytes() == good
        project(100, 150)
        render(output / "invalid-child", error="output_error")
        assert output.read_bytes() == good
        project_digest, source_digest = hashlib.sha256(project_path.read_bytes()).digest(), hashlib.sha256(movie.read_bytes()).digest()
        render(project_path, error="invalid_request")
        render(movie, error="invalid_request")
        assert hashlib.sha256(project_path.read_bytes()).digest() == project_digest
        assert hashlib.sha256(movie.read_bytes()).digest() == source_digest
        passed("bad destinations and input aliases preserve the prior delivery and inputs")
        if os.geteuid() != 0:
            root.chmod(0o500)
            try:
                render(error="output_error")
            finally:
                root.chmod(0o700)
            assert output.read_bytes() == good
        else:
            # A directory is an invalid destination independently of root privileges.
            render(package, error="invalid_request")
            assert output.read_bytes() == good
        passed("failed sibling temporary-file creation leaves the previous delivery intact")

        # Stop exactly inside each slow pre-publication operation. Deliver the
        # signal before releasing it, and require explicit child settlement.
        for operation in ["fsync", "close"]:
            project(101, 150)  # A published candidate must differ from good.
            notify_read, notify_write = os.pipe()
            release_read, release_write = os.pipe()
            barrier_env = env.copy()
            barrier_env.update(FREEJ_TEST_PUBLICATION_OPERATION=operation,
                               FREEJ_TEST_PUBLICATION_NOTIFY=str(notify_write),
                               FREEJ_TEST_PUBLICATION_RELEASE=str(release_read))
            if publication_mode == "preload":
                barrier_env["LD_PRELOAD"] = str(publication_barrier)
                command = [str(cli), "edit", "render", str(project_path), "-o", str(output), "--json"]
            else:
                command = [str(publication_barrier), str(project_path), str(output)]
            child = subprocess.Popen(command,
                                     stdout=subprocess.PIPE, stderr=subprocess.PIPE, env=barrier_env, cwd=root,
                                     pass_fds=(notify_write, release_read))
            os.close(notify_write)
            os.close(release_read)
            try:
                assert select.select([notify_read], [], [], 10)[0], f"{operation} barrier not reached"
                assert os.read(notify_read, 1) == b"R" and child.poll() is None
                assert output.read_bytes() == good
                assert list(root.glob(".delivery.mkv.freej-*")), "completed sibling must await publication"
                child.send_signal(signal.SIGTERM)
                os.write(release_write, b"G")
                stdout, stderr = child.communicate(timeout=10)
                assert child.returncode != 0 and json.loads(stdout)["error"]["code"] == "interrupted", (stdout, stderr)
            finally:
                os.close(notify_read)
                os.close(release_write)
                if child.poll() is None:
                    child.terminate()
                    try:
                        child.communicate(timeout=3)
                    except subprocess.TimeoutExpired:
                        child.kill()
                        child.communicate(timeout=3)
            assert output.read_bytes() == good
            assert not list(root.glob(".delivery.mkv.freej-*"))
            passed(f"cancellation during final {operation} releases and settles without publishing or leaking a sibling")

        # A long source gives the harness an observable temporary-file event.
        # The renderer has no test hook, sleep or realtime pacing.
        long_movie = root / "long.mov"
        run([ffmpeg, "-v", "error", "-stream_loop", "49", "-i", movie,
             "-map", "0:v:0", "-c", "copy", long_movie])
        project(0, 8000, asset=long_movie, audio=False)
        command = [str(cli), "edit", "render", str(project_path), "-o", str(output), "--json"]
        child = subprocess.Popen(command, stdout=subprocess.PIPE, stderr=subprocess.PIPE, env=env, cwd=root)
        try:
            deadline = time.monotonic() + 10
            partial_bytes = 0
            while child.poll() is None and time.monotonic() < deadline:
                files = list(root.glob(".delivery.mkv.freej-*"))
                partial_bytes = files[0].stat().st_size if files else 0
                if partial_bytes:
                    break
                time.sleep(0.005)
            assert child.poll() is None and partial_bytes > 0, "export must have written bytes before interruption"
            print(f"Observed active temporary export: {partial_bytes} bytes")
            child.send_signal(signal.SIGTERM)
            stdout, stderr = child.communicate(timeout=10)
            assert child.returncode != 0 and json.loads(stdout)["error"]["code"] == "interrupted", (stdout, stderr)
        finally:
            if child.poll() is None:
                child.terminate()
                try:
                    child.communicate(timeout=3)
                except subprocess.TimeoutExpired:
                    child.kill()
                    child.communicate(timeout=3)
        assert output.read_bytes() == good
        assert not list(root.glob(".delivery.mkv.freej-*"))
        passed("interrupted active export settles its process, removes its temporary file and preserves last good delivery")
        print(f"{count} executed, 0 failed, 0 skipped")
        from test_geometry_cues import check_reference_cues
        evidence=os.environ.get("FREEJ_CUE_EVIDENCE_DIR")
        cue_root=Path(evidence)/"reference" if evidence else root
        cue_root.mkdir(parents=True,exist_ok=True)
        check_reference_cues(cli,cue_root,Path(sys.argv[4]).resolve(),Path(sys.argv[5]).resolve())
        from layout_selection import check_layout_selection
        driver=Path(sys.argv[4]).resolve()
        check_layout_selection(cli,cue_root/'layout-selection',driver,driver.parent/'editor-text-oracle')


if __name__ == "__main__":
    main()
