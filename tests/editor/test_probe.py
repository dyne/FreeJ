#!/usr/bin/env python3
"""Installed public contract; independent generated MOV/PCM fixture oracle."""
import copy
import hashlib
import json
import os
from pathlib import Path
import shutil
import struct
import subprocess
import sys
import tempfile


def run(args, **kwargs):
    # The independent fixture tool must use its own system libraries, rather
    # than the intentionally reduced pinned SDK on the editor's loader path.
    tool_env = os.environ.copy()
    tool_env.pop("LD_LIBRARY_PATH", None)
    result = subprocess.run([str(x) for x in args], capture_output=True, timeout=40, env=tool_env, **kwargs)
    if result.returncode:
        raise AssertionError(f"{args}: exit {result.returncode}\n{result.stderr.decode(errors='replace')}")
    return result


def main():
    build = Path(sys.argv[1]).resolve()
    encoder = shutil.which("ffmpeg")
    assert encoder, "test-only ffmpeg is required; see doc/editor.md"
    independent_probe = shutil.which("ffprobe")
    assert independent_probe, "test-only ffprobe is required; see doc/editor.md"
    print(run([encoder, "-version"]).stdout.decode().splitlines()[0])
    with tempfile.TemporaryDirectory(prefix="edit-probe-", dir=build / "tests") as scratch:
        root = Path(scratch)
        package = root / "package"
        run(["cmake", "--install", build, "--prefix", package])
        cli = package / "bin/freej"
        media = root / "media"
        media.mkdir()
        foreign = root / "foreign"
        foreign.mkdir()
        (media / "pictures.rgb").write_bytes(b"".join(bytes([n * 25, 50, 100]) * 64 for n in range(8)))
        for i in range(2):
            samples = [0] * 15360
            samples[100 + i] = 10000 + i
            (media / f"audio{i}.s16").write_bytes(struct.pack("<15360h", *samples))
        movie = media / "two.mov"
        run([encoder, "-v", "error", "-f", "rawvideo", "-pixel_format", "rgb24", "-video_size", "8x8",
             "-framerate", "25", "-i", media / "pictures.rgb", "-f", "s16le", "-ar", "48000", "-ac", "1",
             "-i", media / "audio0.s16", "-itsoffset", "0.04", "-f", "s16le", "-ar", "48000", "-ac", "1",
             "-i", media / "audio1.s16", "-map", "0:v", "-map", "1:a", "-map", "2:a", "-c:v", "rawvideo",
             "-threads", "1", "-c:a", "pcm_s16le", "-aspect", "4:3", "-color_range", "pc",
             "-vf", "setparams=range=full:color_primaries=bt709:color_trc=bt709:colorspace=bt709",
             "-colorspace", "bt709", "-color_primaries", "bt709", "-color_trc", "bt709",
             "-movflags", "+write_colr", movie])
        oracle = json.loads(run([independent_probe, "-v", "error", "-show_streams", "-of", "json", movie]).stdout)
        assert oracle["streams"][0]["color_primaries"] == "bt709", "fixture must carry its declared color metadata"
        silent = media / "silent.mov"
        run([encoder, "-v", "error", "-i", movie, "-map", "0:v", "-c", "copy", silent])
        rotated = media / "rotated.mov"
        run([encoder, "-v", "error", "-display_rotation:v:0", "90", "-i", movie, "-map", "0", "-c", "copy", rotated])
        rotation_oracle = json.loads(run([independent_probe, "-v", "error", "-show_entries",
                                         "stream_side_data=rotation", "-of", "json", rotated]).stdout)
        assert rotation_oracle["streams"][0]["side_data_list"][0]["rotation"] == 90
        env = os.environ.copy()
        for key in ["DISPLAY", "WAYLAND_DISPLAY", "PIPEWIRE_REMOTE", "PULSE_SERVER"]:
            env.pop(key, None)
        env.update(PATH="/no-runtime-tools", SDL_VIDEODRIVER="freej-invalid-driver", HOME=str(root))
        count = 0

        def call(*args, code=None, field=None):
            result = subprocess.run([str(cli), "edit", *map(str, args)], cwd=foreign, env=env,
                                    capture_output=True, timeout=15)
            try:
                value = json.loads(result.stdout)
            except Exception as failure:
                raise AssertionError(f"stdout is not JSON: {result.stdout!r}; stderr {result.stderr!r}") from failure
            if code is None:
                assert result.returncode == 0 and value["ok"], (result.returncode, value, result.stderr)
            else:
                assert result.returncode != 0 and not value["ok"], value
                assert value["error"]["code"] == code, value
                if field is not None:
                    assert value["error"]["field"] == field, value
            return value

        def passed(name):
            nonlocal count
            count += 1
            print(f"PASS {name}")

        report = call("probe", movie, "--json")
        assert report["asset"]["sha256"] == hashlib.sha256(movie.read_bytes()).hexdigest()
        assert [s["type"] for s in report["streams"]] == ["video", "audio", "audio"]
        assert report["streams"][1]["sample_rate"] == 48000
        assert report["streams"][2]["start"] == {"num": 1, "den": 25}
        assert report["streams"][0]["sample_aspect"] == {"num": 4, "den": 3}
        assert report["streams"][0]["color"]["primaries"] == "bt709"
        passed("two audio streams, offset clocks, aspect, color and content identity")
        assert [s["type"] for s in call("probe", silent, "--json")["streams"]] == ["video"]
        passed("absent audio is a successful video probe")
        assert abs(call("probe", rotated, "--json")["streams"][0]["rotation_degrees"]) == 90
        passed("rotation display matrix")
        frames = call("probe", movie, "--frames", "2:5", "--json")["frame_range"]["frames"]
        assert [f["index"] for f in frames] == [2, 3, 4]
        assert [f["begin"] for f in frames] == [{"num": 2, "den": 25}, {"num": 3, "den": 25}, {"num": 4, "den": 25}]
        assert frames[-1]["end"] == {"num": 1, "den": 5}
        passed("requested actual frame intervals")
        # Native creation uses the same absolute indices and decoded clocks.
        created = root / "native.json"
        choices = ("--video", movie, "--audio", movie, "--duration", "8/25", "--size", "8", "8")
        call("create", created, *choices, "--json", code="invalid_request", field="/audio_stream")
        assert not created.exists()
        answer = call("create", created, *choices, "--audio-stream", "2", "--json")
        native = answer["project"]
        assert native == json.loads(created.read_text()) and native["version"] == 2
        assert native["assets"] == [{"id": "asset-1", "path": "media/two.mov"}]
        assert [c["stream"] for c in native["clips"]] == [0, 2]
        assert native["clips"][1]["at"] == {"num": 1, "den": 25}
        assert native["clips"][1]["range"] == {"unit": "time", "start": {"num": 1, "den": 25},
                                               "end": {"num": 8, "den": 25}}
        assert call("validate", created, "--json")["project"] == native
        original = created.read_bytes()
        call("create", created, *choices, "--audio-stream", "2", "--json", code="output_error", field="/project")
        assert created.read_bytes() == original
        passed("native create preserves absolute selection, shared clock offset, portable assets and no-overwrite retry")
        link = root / "existing-link.json"
        link.symlink_to(created.name)
        call("create", link, *choices, "--audio-stream", "2", "--json", code="output_error", field="/project")
        assert link.is_symlink() and created.read_bytes() == original
        link.unlink()
        link.symlink_to("missing.json")
        call("create", link, *choices, "--audio-stream", "2", "--json", code="output_error", field="/project")
        passed("native create never replaces regular or dangling symlinks")
        for options, field in [
                (("--video", silent, "--video-stream", "1", "--duration", "1/25"), "/video_stream"),
                (("--audio", movie, "--audio-stream", "0", "--duration", "1/25"), "/audio_stream"),
                (("--video", silent, "--duration", "1/0"), "/duration"),
                (("--video", silent, "--duration", "1"), "/range"),
                (("--video", silent, "--duration", "0"), "/duration"),
                (("--video", silent, "--duration", "1/25", "--fps", "241"), "/cadence"),
                (("--video", silent, "--frames", "0:9"), "/frames"),
                (("--video", silent, "--frames", "0:1", "--duration", "1/25"), "/frames"),
                (("--audio-stream", "0", "--video", silent, "--duration", "1/25"), "/audio_stream")]:
            path = root / "invalid-create.json"
            call("create", path, *options, "--json", code="invalid_request", field=field)
            assert not path.exists()
        assert not list(root.glob(".freej-create-*"))
        passed("native create rejects invalid clocks, streams, ranges and options without publication")
        dual_video = media / "dual.mov"
        run([encoder, "-v", "error", "-i", silent, "-map", "0:v", "-map", "0:v", "-c", "copy", dual_video])
        call("create", root / "dual.json", "--video", dual_video, "--duration", "1/25", "--json",
             code="invalid_request", field="/video_stream")
        dual = call("create", root / "dual.json", "--video", dual_video, "--video-stream", "1",
                    "--duration", "1/25", "--json")
        assert dual["project"]["clips"][0]["stream"] == 1
        passed("ambiguous picture streams require explicit absolute selection")
        project = json.loads((package / "share/doc/freej/editor/editor-example.json").read_text())
        project["assets"][0]["path"] = "media/two.mov"
        project["canvas"] = {"width": 8, "height": 8}
        project["clips"][0].update(audio_stream=2, range={"unit": "frames", "start": 2, "end": 5})
        path = root / "project.json"

        def validate(doc, **kwargs):
            path.write_text(json.dumps(doc))
            return call("validate", path, "--json", **kwargs)

        answer = validate(project)
        assert answer["project"] == project
        assert answer["resolved"]["picture_count"] == 3
        assert answer["resolved"]["audio_stream"] == 2
        assert answer["resolved"]["begin"] == {"num": 2, "den": 25}
        # A second directory must resolve the same project-relative asset path.
        assert call("validate", path, "--json") == answer
        passed("installed example, project round-trip and explicit audio selection")
        wrong = copy.deepcopy(project)
        wrong["cadence"]["den"] = 0
        validate(wrong, code="invalid_request", field="/cadence/den")
        wrong = copy.deepcopy(project)
        wrong["clips"][0]["range"] = {"unit": "time", "start": {"num": 2, "den": 0}, "end": {"num": 1, "den": 5}}
        validate(wrong, code="invalid_request", field="/clips/0/range/start/den")
        wrong["clips"][0]["range"]["start"]["den"] = 25
        assert validate(wrong)["resolved"]["picture_count"] == 3
        passed("invalid rational denominator has a field path")
        wrong = copy.deepcopy(project)
        wrong["version"] = 999
        validate(wrong, code="unsupported_version", field="/version")
        passed("unsupported project version")
        for key, value in [("video_stream", 42), ("audio_stream", 0), ("audio_stream", 42)]:
            wrong = copy.deepcopy(project)
            wrong["clips"][0][key] = value
            validate(wrong, code="invalid_request", field=f"/clips/0/{key}")
        passed("out-of-range and wrong-type stream selection")
        wrong = copy.deepcopy(project)
        wrong["clips"][0]["audio_stream"] = None
        assert validate(wrong)["resolved"]["audio_status"] == "omitted"
        wrong["assets"][0]["path"] = "media/silent.mov"
        wrong["clips"][0]["audio_stream"] = None
        assert validate(wrong)["resolved"]["audio_status"] == "absent"
        wrong["clips"][0]["audio_stream"] = 1
        validate(wrong, code="invalid_request", field="/clips/0/audio_stream")
        passed("explicit silent project and invalid audio request are distinct")
        wrong = copy.deepcopy(project)
        wrong["clips"][0]["asset"] = "missing"
        validate(wrong, code="invalid_request", field="/clips/0/asset")
        wrong = copy.deepcopy(project)
        wrong["clips"][0]["range"]["end"] = 9
        validate(wrong, code="invalid_request", field="/clips/0/range/end")
        passed("ID references and decoded source bounds")
        path.write_text('{"format":"freej-edit","format":"freej-edit"}')
        call("validate", path, "--json", code="invalid_json")
        passed("duplicate object keys are rejected")
        for malformed in [b'{"id":"\xff"}', b'{"id":"\\ud800"}', b'{"version":01}']:
            path.write_bytes(malformed)
            call("validate", path, "--json", code="invalid_json")
        passed("malformed UTF-8, surrogate and numeric JSON are rejected")
        unicode_project = copy.deepcopy(project)
        unicode_project["id"] = "intervista-città-\U0001f3a5"
        assert validate(unicode_project)["project"] == unicode_project
        path.write_text(json.dumps(unicode_project, ensure_ascii=False))
        assert call("validate", path, "--json")["project"] == unicode_project
        passed("Unicode IDs round-trip through escaped and UTF-8 JSON")
        unknown = media / "unknown.mov"
        raw = movie.read_bytes()
        assert b"raw " in raw
        unknown.write_bytes(raw.replace(b"raw ", b"zzzz", 1))
        wrong = copy.deepcopy(project)
        wrong["assets"][0]["path"] = "media/unknown.mov"
        validate(wrong, code="unavailable_capability", field="/clips/0/video_stream")
        passed("unavailable decoder is a capability error")
        assert not list(root.glob("*.mkv"))
        print(f"{count} executed, 0 failed, 0 skipped")


if __name__ == "__main__":
    main()
