"""Independent source-clock and playback checks for native sequence creation."""
from array import array
from fractions import Fraction as F
import json
import os
from pathlib import Path
import shutil
import struct
import subprocess

from test_probe import run
from test_resolve import document_time as q


def exercise(cli, package, root, env, passed, build):
    media = package / "share/doc/freej/editor/demo"

    def call(command, project, *args):
        result = subprocess.run([str(cli), "edit", command, str(project), *map(str, args), "--json"],
                                cwd=root, env=env, capture_output=True, timeout=30)
        answer = json.loads(result.stdout)
        assert result.returncode == 0 and answer["ok"], (answer, result.stderr)
        return answer

    def create(name, *args):
        project = root / (name + ".json")
        answer = call("create", project, *args, "--size", "16", "16")
        assert json.loads(project.read_text()) == answer["project"]
        assert call("validate", project)["project"] == answer["project"]
        assert all(not Path(a["path"]).is_absolute() for a in answer["project"]["assets"])
        return project, answer

    interview = media / "interview.mov"
    wav = media / "river-bed.wav"
    av, av_report = create("created-av", "--video", interview, "--audio", interview, "--duration", "2")
    picture, _ = create("created-picture", "--video", interview, "--duration", "2")
    audio, audio_report = create("created-audio", "--audio", wav, "--duration", "2")
    separate, _ = create("created-separate", "--video", interview, "--audio", wav, "--duration", "2")
    assert [c["stream"] for c in av_report["project"]["clips"]] == [0, 1]
    assert audio_report["project"]["clips"][0]["range"]["start"] == q(F(0))
    assert len(av_report["project"]["assets"]) == 1
    passed("native-create-bundled-interview-WAV-picture-sound-and-separate-sound")

    # MOV carries independent irregular displayed-picture intervals and a
    # delayed sound origin; ffprobe supplies the timestamp oracle.
    concat = root / "create-vfr.ffconcat"
    entries = ["ffconcat version 1.0"]
    colors = [(20, 40, 60), (60, 80, 100), (100, 120, 140), (140, 160, 180)]
    for n, duration in enumerate(("0.04", "0.08", "0.12", "0.08")):
        image = root / f"create-vfr-{n}.ppm"
        image.write_bytes(b"P6\n16 16\n255\n" + bytes(colors[n])*256)
        entries += [f"file '{image}'", f"duration {duration}"]
    concat.write_text("\n".join(entries) + "\n")
    silent = root / "create-vfr.mov"
    ffmpeg = shutil.which("ffmpeg")
    run([ffmpeg, "-v", "error", "-f", "concat", "-safe", "0", "-i", concat,
         "-fps_mode", "vfr", "-c:v", "rawvideo", "-pix_fmt", "rgb24", "-threads", "1", silent])
    pcm = root / "create-source.s16"
    samples = [1000 + n % 127 for n in range(24000)]
    pcm.write_bytes(struct.pack("<24000h", *samples))
    muxed = root / "create-offset.mov"
    run([ffmpeg, "-v", "error", "-i", silent, "-itsoffset", "0.04", "-f", "s16le", "-ar", "48000",
         "-ac", "1", "-i", pcm, "-map", "0:v", "-map", "1:a", "-c", "copy", "-output_ts_offset", "5", muxed])
    oracle = json.loads(run([shutil.which("ffprobe"), "-v", "error", "-select_streams", "v:0",
                            "-show_frames", "-show_streams", "-of", "json", muxed]).stdout)
    tb = F(oracle["streams"][0]["time_base"])
    frames = oracle["frames"]
    begins = [int(f["best_effort_timestamp"])*tb for f in frames]
    assert begins[:3] == [F(5), F(126,25), F(128,25)], begins
    end = int(frames[2]["best_effort_timestamp"])*tb + int(frames[2]["duration"])*tb
    exact, answer = create("created-exact", "--video", muxed, "--audio", muxed,
                           "--frames", "1:3", "--fps", "30000/1001")
    selected = answer["project"]["clips"]
    assert selected[0]["range"] == {"unit": "time", "start": q(begins[1]), "end": q(end)}
    assert selected[1]["range"] == selected[0]["range"]
    assert answer["project"]["cadence"] == q(F(30000,1001))
    handles = answer["resolved"]["sources"][0]["handles"]
    assert handles["before"] == q(F(1,25)) and handles["selected_end"] == q(end)
    output = root / "created-exact.mkv"
    rendered = call("render", exact, "-o", output)
    decoded = run([ffmpeg, "-v", "error", "-i", output, "-map", "0:v", "-pix_fmt", "rgb24",
                   "-fps_mode", "passthrough", "-f", "rawvideo", "-"]).stdout
    count = rendered["frames"]
    expected = b"".join(bytes(colors[1 if begins[1]+F(n*1001,30000)<begins[2] else 2])*256
                        for n in range(count))
    assert decoded == expected
    sound = array("f", run([ffmpeg, "-v", "error", "-i", output, "-map", "0:a", "-f", "f32le", "-"]).stdout)
    expected_sound = array("f", (s/32768 for s in samples[:rendered["samples"]]))
    assert sound[::2] == sound[1::2] == expected_sound
    offset, offset_report = create("created-offset", "--video", muxed, "--audio", muxed, "--duration", "7/25")
    assert offset_report["project"]["clips"][0]["range"]["start"] == q(F(5))
    assert offset_report["project"]["clips"][1]["at"] == q(F(1,25))
    copied = root / "create-separate-offset.mov"
    shutil.copyfile(muxed, copied)
    _, separate_report = create("created-offset-separate", "--video", muxed, "--audio", copied, "--duration", "7/25")
    assert all(c["at"] == q(F(0)) for c in separate_report["project"]["clips"])
    assert separate_report["project"]["clips"][1]["range"]["start"] == q(F(126,25))
    _, rational = create("created-rational", "--video", muxed, "--start", "1/100", "--duration", "7/100", "--fps", "24000/1001")
    assert rational["project"]["clips"][0]["range"] == {"unit":"time", "start":q(F(501,100)), "end":q(F(127,25))}
    passed("native-create-VFR-exact-handles-rational-cadence-nonzero-origins-RGB-and-PCM")

    # Open the public create outputs in the normal production window. Each
    # process advances on its normal clock, pauses, and exits through Q.
    from test_play import (await_title, capture_window, key, owned, playback_environment, x11, xlib)
    evidence = build / "tests/native-create-evidence"
    evidence.mkdir(exist_ok=True)
    with x11(root, os.environ.copy()) as name:
        display = xlib["Display"](name)
        try:
            for label, project in (("av", av), ("picture", picture), ("audio", audio), ("separate", separate)):
                pcm_path = evidence / (label+".raw")
                play_env = playback_environment(name, pcm_path)
                play_env["HOME"] = str(root)
                command = [cli, "edit", "play", project, "--pause-at", "00:00:01", "--timings"]
                with owned(command, evidence, play_env, label) as process:
                    window = await_title(display, process, "Sequence 00:00:01.000", "Paused")
                    rgb, w, h = capture_window(display, window, evidence/(label+".png"))
                    center = ((h-40)//2*w+w//2)*3
                    assert (max(rgb[center:center+3]) == 0) == (label=="audio")
                    key(display, window, ord("q"))
                    assert process.wait(timeout=5) == 0
                assert "encoder" not in (evidence/(label+".log")).read_text().lower()
                if label != "picture":
                    assert any(array("f", pcm_path.read_bytes())), label
        finally:
            display.x.XCloseDisplay(display.ptr)
    passed("native-create-normal-playback-picture-sound-AV-and-separate-device-PCM")
