"""Profile real long-form opens and five-second Left seeks in the review window."""
import argparse
from array import array
import copy
import hashlib
import json
import os
import re
import shutil
import statistics
import subprocess
import sys
import tempfile
import time
from pathlib import Path

sys.dont_write_bytecode = True
from keynote_fixture import create
from test_play import await_title, capture_window, key, playback_environment, run, x11, xlib
from native_profile_services import utc


def source_oracle(movie):
    streams = json.loads(run(["ffprobe", "-v", "error", "-show_streams", "-of", "json", movie]).stdout)["streams"]
    assert [s["codec_name"] for s in streams] == ["h264", "flac"]
    assert streams[0]["has_b_frames"] and all(s["start_time"] == "5762.000000" for s in streams)
    # The last displayed source picture begins at 7559.4. The last 12-second
    # speech cycle starts at 7550; its very first signed 16-bit sample is 0.75.
    rgb = run(["ffmpeg", "-v", "error", "-ss", "1797.4", "-i", movie, "-map", "0:v",
               "-frames:v", "1", "-threads", "1", "-f", "rawvideo", "-pix_fmt", "rgb24", "-"]).stdout
    assert len(rgb) == 96 * 54 * 3 and len(set(rgb)) > 32
    pcm = run(["ffmpeg", "-v", "error", "-ss", "1788", "-i", movie, "-map", "0:a",
               "-t", "9.6", "-f", "s16le", "-"]).stdout
    assert len(pcm) == 9600 * 8 * 2 and int.from_bytes(pcm[:2], "little", signed=True) == 24576
    return {"bytes": movie.stat().st_size, "video": "H.264, 5 fps, GOP 10, B pictures",
            "audio": "8 kHz mono FLAC, 12 s speech loop", "last_source_picture_s": 7559.4,
            "source_marker_s": 7550, "source_audio_end_s": 7559.6}


def prepare_cache(movie, cold):
    with movie.open("rb") as f:
        if cold:
            os.fsync(f.fileno())
            os.posix_fadvise(f.fileno(), 0, 0, os.POSIX_FADV_DONTNEED)
        else:
            while f.read(1024 * 1024):
                pass
    if shutil.which("fincore"):
        return int(subprocess.check_output(["fincore", "-bnro", "RES", movie], text=True))


def clock(seconds):
    return f"{seconds//3600:02}:{seconds//60%60:02}:{seconds%60:02}"


def capture_origin_hint(title, frames, start, rate=48000):
    # Disk output records physical-device silence during early negotiation and
    # loading, even while the app stream is paused. Locate the capture origin
    # from an observed picture, then independently verify the PCM marker.
    text = title.split("Sequence ")[1].split(" |")[0]
    hh, mm, ss = text.split(":")
    timeline = int(hh)*3600 + int(mm)*60 + float(ss)
    return round(frames-(timeline-start)*rate)


def label(seconds):
    source = "No video clip" if seconds < 5 else f"Slide source {clock(5762 + seconds - 5)}.000"
    return f"Portrait | Sequence {clock(seconds)}.000 | {source} | Paused"


def observe(cli, fixture, work, display, env, start, paused, repetition, baseline, project=None):
    project = project or fixture / "long.json"
    command = [str(cli), "edit", "play", str(project), "--layout", "Portrait",
               "--start", clock(start), "--timings"]
    if paused:
        command.extend(["--pause-at", clock(start)])
    filename = f"{project.stem}-{start}-{'paused' if paused else 'playing'}-{repetition}"
    # This original scan/PCM oracle deliberately measures a cold FreeJ store;
    # dedicated video-index tests assert the warm path separately.
    env = dict(env, XDG_CACHE_HOME=str(work / f"{filename}-cache"))
    log = work / (filename + ".log")
    cold = repetition == 0
    row = {"command": command, "cwd": str(work), "start_sequence_s": start,
           "cache": "media DONTNEED" if cold else "media preread", "repetition": repetition + 1,
           "media_resident_bytes_before": prepare_cache(fixture / "long.mkv", cold),
           "opened_label": None, "target_label": None, "keypress_to_display_ms": None,
           "launch_to_display_ms": None, "started_utc": utc()}
    launch = time.monotonic()
    with log.open("wb") as stream, subprocess.Popen(command, cwd=work, env=env,
                                                    stdout=stream, stderr=subprocess.STDOUT) as p:
        try:
            if paused:
                win = await_title(display, p, label(start), timeout=30)
                row.update(opened_label=display.window_title(win),
                           launch_to_display_ms=(time.monotonic()-launch)*1000)
                if start >= 5:
                    began = time.monotonic()
                    key(display, win, 0xff51)
                    await_title(display, p, label(start-5))
                    row.update(keypress_to_display_ms=(time.monotonic()-began)*1000,
                               target_label=display.window_title(win))
                key(display, win, ord("q"))
            elif not baseline:
                win = await_title(display, p, f"Portrait | Sequence {clock(start)}.", timeout=30)
                row.update(opened_label=display.window_title(win),
                           launch_to_display_ms=(time.monotonic()-launch)*1000)
                if start == 1802:
                    await_title(display, p, "00:30:02.560 | Slide source 02:05:59.560 | End")
                    began = time.monotonic()
                    key(display, win, 0xff51)
                    await_title(display, p, "00:29:57.560 | Slide source 02:05:54.560 | Paused")
                    row.update(keypress_to_display_ms=(time.monotonic()-began)*1000,
                               target_label=display.window_title(win))
                key(display, win, ord("q"))
            # Keep the child waitable to obtain *this process's* peak RSS.
            while not os.waitid(os.P_PID, p.pid, os.WEXITED | os.WNOHANG | os.WNOWAIT):
                assert time.monotonic()-launch < 45, command
                time.sleep(0.005)
            _, status, usage = os.wait4(p.pid, 0)
            p.returncode = os.waitstatus_to_exitcode(status)
            row.update(exit=p.returncode, peak_rss_kib=usage.ru_maxrss,
                       elapsed_ms=(time.monotonic()-launch)*1000, finished_utc=utc())
        finally:
            if p.returncode is None and p.poll() is None:
                p.kill()
    output = log.read_text()
    row["instrumentation"] = {name: float(value) for name, value in
                              re.findall(r"(\w+)=([\d.]+)(?=\s|$)", output)}
    if not paused and baseline:
        assert row["exit"] and "offline tap cache exceeds 256 MiB" in output, output
        row["error"] = "offline tap cache exceeds 256 MiB"
    else:
        assert row["exit"] == 0, output
    if not baseline:
        counters = row["instrumentation"]
        assert counters["index_frames"] == 8988 and counters["audio_samples"] >= 14380800, counters
        assert counters["mix_peak_bytes"] <= 4 * 4096 * 4
        assert counters["source_window_peak_bytes"] <= (4096 // 6 + 4) * 4
        assert counters["reader_cache_peak_bytes"] <= 3 * 576 * 4
        assert counters["decode_block_peak_bytes"] <= 65536
        assert counters["hash_bytes"] >= (fixture / "long.mkv").stat().st_size
        if not paused:
            assert counters["first_mix_attempted"] == counters["first_mix_ready"] == 1
            assert counters["tap_request_bytes"] <= 48000
        else:
            assert counters["pcm_materialized_bytes"] == 0
    return row


def check_duration_scaling(cli, fixture, work, display, env):
    rows = []
    for duration in (18, 180):
        project = json.loads((fixture / "long.json").read_text())
        for clip in project["clips"]:
            clip["range"]["end"] = {"num": 5762 + duration - 5, "den": 1}
        # Keep assets beside this project, including when a retained fixture
        # is shared between separate baseline and candidate runs.
        assets = work / f"duration-{duration}"
        assets.mkdir()
        for name in ("long.mkv", "keynote.srt", "DejaVuSans.ttf", "portrait-layout"):
            (assets / name).symlink_to(fixture / name)
        path = assets / f"duration-{duration}.json"
        path.write_text(json.dumps(project))
        rows.append(observe(cli, fixture, work, display, env, 13, False, 0, False, path))
    return rows


def sustained(cli, fixture, work, display, name):
    start = 1792
    pcm = work / "last-speech.raw"
    command = [str(cli), "edit", "play", str(fixture / "long.json"), "--layout", "Portrait",
               "--start", clock(start), "--timings"]
    env = playback_environment(name, pcm)
    observed = []
    with (work / "last-speech.log").open("wb") as stream, subprocess.Popen(
            command, cwd=work, env=env, stdout=stream, stderr=subprocess.STDOUT) as p:
        try:
            for second in (1793, 1797, 1801):
                win = await_title(display, p, f"Sequence {clock(second)}.", timeout=20)
                title = display.window_title(win)
                observed.append((title, pcm.stat().st_size // 8))
            await_title(display, p, "00:30:02.560 | Slide source 02:05:59.560 | End")
            key(display, win, ord("q"))
            assert p.wait(timeout=5) == 0
        finally:
            if p.poll() is None:
                p.kill()
    # Decode the same source span with the fixture tool. The mix contract
    # linearly interpolates 8 kHz source samples on the 48 kHz global grid.
    src = array("f", run(["ffmpeg", "-v", "error", "-ss", "1787", "-i", fixture / "long.mkv",
                          "-map", "0:a", "-t", "10.6", "-f", "f32le", "-"]).stdout)
    raw = array("f", pcm.read_bytes())
    assert raw[::2] == raw[1::2]
    samples = raw[::2]
    hint = capture_origin_hint(*observed[0], start)
    marker = next(i for i in range(max(0,hint+48000-12000), min(len(samples)-6,hint+48000+12000))
                  if samples[i] == 0.75 and samples[i+6] == 0)
    origin = marker - 48000
    assert len(src) == 84800 and origin >= 0 and abs(origin-hint) < 12000
    assert len(samples) >= origin + 6*len(src)
    for i, current in enumerate(src):
        following = src[min(i+1, len(src)-1)]
        for phase in range(6):
            expected = current + (following-current)*phase/6
            assert abs(samples[origin+6*i+phase]-expected) < 1e-6, (i, phase)
    for title, count in observed:
        clock_text = title.split("Sequence ")[1].split(" |")[0]
        hh, mm, ss = clock_text.split(":")
        timeline = int(hh)*3600 + int(mm)*60 + float(ss)
        assert abs((count-origin)/48000 - (timeline-start)) < 0.15, (title, count, origin)
    return {"command": command, "cwd": str(work), "exit": 0, "observed_device_frames": observed,
            "device_origin_sample": origin, "picture_origin_hint": hint, "compared_sample_frames": 6*len(src),
            "last_label": "00:30:02.560 | Slide source 02:05:59.560 | End"}


def dialogue_playback(cli, fixture, work, display, name):
    """Compare live seeked PCM with FFmpeg run continuously from the source trim."""
    from test_dialogue import FILTER, RATE, dialogue_settings, f32
    directory = work / "dialogue"
    directory.mkdir()
    project = json.loads((fixture / "long.json").read_text())
    dialogue_settings(project)
    for resource in ("long.mkv", "keynote.srt", "DejaVuSans.ttf", "portrait-layout"):
        (directory / resource).symlink_to((fixture / resource).resolve())
    path = directory / "project.json"
    path.write_text(json.dumps(project))
    validated = json.loads(subprocess.check_output([cli, "edit", "validate", path, "--json"]))["resolved"]
    assert validated["output_sample_count"] == 86524800 and validated["output_frame_count"] == 45065

    # Verify each 8 kHz cycle from the actual muxed fixture. Feed its 48 kHz
    # linear interpolation into an independent, continuous FFmpeg graph. Keep
    # only the final 10.6 seconds of output for the window comparison.
    start = 1792
    seek_sample = (start - 5) * RATE
    reference_file = directory / "continuous-tail.raw"
    oracle_env = dict(os.environ)
    oracle_env.pop("LD_LIBRARY_PATH", None)
    decode = ["ffmpeg", "-v", "error", "-i", str(fixture / "long.mkv"), "-map", "0:a", "-f", "f32le", "-"]
    oracle = ["ffmpeg", "-v", "error", "-f", "f32le", "-ar", str(RATE), "-ac", "1", "-i", "-",
              "-af", f"{FILTER},atrim=start_sample={seek_sample}", "-f", "f32le", str(reference_file)]
    with subprocess.Popen(decode, stdout=subprocess.PIPE, env=oracle_env) as source, \
            subprocess.Popen(oracle, stdin=subprocess.PIPE, env=oracle_env) as processor:
        cycle = source.stdout.read(12 * 8000 * 4)
        src = array("f", cycle)
        assert len(src) == 96000 and src[0] == .75
        expanded = array("f", (current + (src[(i+1) % len(src)] - current) * phase / 6
                               for i,current in enumerate(src) for phase in range(6)))
        for iteration in range(149):
            if iteration:
                assert source.stdout.read(len(cycle)) == cycle
            processor.stdin.write(expanded)
        tail = source.stdout.read()
        assert len(tail) == 76800 * 4 and tail == cycle[:len(tail)]
        last = expanded[:76800*6]
        last[-6:] = array("f", [src[76799]]) * 6
        processor.stdin.write(last)
        processor.stdin.close()
        assert source.wait(timeout=10) == processor.wait(timeout=20) == 0
    expected = array("f", reference_file.read_bytes())
    assert len(expected) == 508800
    for i in range(len(expected)-24000, len(expected)):
        expected[i] *= f32((len(expected)-i)/24000)

    pcm = directory / "device.raw"
    env = playback_environment(name, pcm)
    env["PATH"] = "/no-runtime-tools"
    command = [str(cli), "edit", "play", str(path), "--layout", "Landscape", "--start", clock(start), "--timings"]
    with (directory / "player.log").open("wb") as stream, subprocess.Popen(
            command, cwd=directory, env=env, stdout=stream, stderr=subprocess.STDOUT) as player:
        try:
            win = await_title(display, player, "Landscape | Sequence 00:29:53.", timeout=20)
            hint = capture_origin_hint(display.window_title(win),pcm.stat().st_size//8,start,RATE)
            key(display, win, ord("l"))
            await_title(display, player, "Portrait | Sequence 00:29:54.", timeout=10)
            await_title(display, player, "00:30:02.560 | Slide source 02:05:59.560 | End", timeout=20)
            key(display, win, ord("q"))
            assert player.wait(timeout=5) == 0
        finally:
            if player.poll() is None:
                player.kill()
    captured = array("f", pcm.read_bytes())
    assert captured[::2] == captured[1::2]
    heard = captured[::2]
    marker = next(i for i in range(max(0,hint+RATE-12000),min(len(heard)-6,hint+RATE+12000))
                  if abs(heard[i]-.79) < 1e-6 and heard[i+6] == 0 and
                  abs(heard[i-1]-expected[47999]) < 1e-6)
    origin = marker - RATE
    assert origin >= 0 and abs(origin-hint) < 12000 and len(heard) >= origin+len(expected)
    worst = max(abs(a-b) for a,b in zip(heard[origin:origin+len(expected)],expected))
    assert worst < 2e-6, (origin, worst)
    return {"command":command,"reference_command":oracle,"decode_command":decode,"device_origin_sample":origin,"picture_origin_hint":hint,
            "sequence_samples":validated["output_sample_count"],"sequence_frames":validated["output_frame_count"],
            "continuous_reference_input_samples":149*12*RATE+len(last),"compared_tail_frames":len(expected),
            "worst_absolute_error":worst,"peak":max(map(abs,expected)),"layout_switch":"Landscape to Portrait"}


def check_finished_clips(cli, fixture, work, display, name):
    # Each cut refers to the same recording. Only the displayed clip needs a
    # live decoder, even after traversing many source handles in one process.
    # Playback also pins one input inode for a recoverable reload snapshot.
    directory = work / "cuts"
    directory.mkdir()
    project = json.loads((fixture / "opening.json").read_text())
    video = project["clips"][0]
    project.update(canvas={"width": 160, "height": 90}, titles=[], tracks=project["tracks"][:1], clips=[])
    movie = fixture / "keynote.mkv"
    (directory / "keynote.mkv").symlink_to(movie)
    for i in range(12):
        clip = copy.deepcopy(video)
        clip.update(id=f"clip{i}", at={"num": i, "den": 5})
        clip["range"]["end"] = {"num": 28811, "den": 5}
        project["clips"].append(clip)
    path = directory / "cuts.json"
    path.write_text(json.dumps(project))
    command = [str(cli), "edit", "play", str(path), "--pause-at", "00:00:02"]
    with (directory / "player.log").open("wb") as stream, subprocess.Popen(command, cwd=directory,
            env=playback_environment(name, os.devnull), stdout=stream, stderr=subprocess.STDOUT) as p:
        try:
            win = await_title(display, p, "Sequence 00:00:02.000", "clip10 source", "Paused")
            handles = [fd for fd in Path(f"/proc/{p.pid}/fd").iterdir() if fd.resolve() == movie.resolve()]
            pinned = [fd for fd in handles if int((fd.parent.parent/"fdinfo"/fd.name).read_text().split("flags:\t")[1].splitlines()[0],8) & os.O_NONBLOCK]
            assert len(pinned) == 1, f"{len(pinned)} pinned recording inputs after ten cuts"
            assert len(handles)-len(pinned) <= 1, f"{len(handles)-len(pinned)} decoder handles after ten cuts"
            key(display, win, ord("q"))
            assert p.wait(timeout=5) == 0
        finally:
            if p.poll() is None:
                p.kill()
    return {"command": command, "cwd": str(directory), "exit": 0, "completed_cuts": 10,
            "open_recording_handles": len(handles), "pinned_input_handles":len(pinned),
            "decoder_handles":len(handles)-len(pinned)}


def check_caption_capacity(cli, fixture, work, display, name):
    directory = work / "transcript"
    directory.mkdir()
    project = json.loads((fixture / "long.json").read_text())
    for resource in ("long.mkv", "portrait-layout"):
        (directory / resource).symlink_to((fixture / resource).resolve())
    font = directory / "DejaVuSans.ttf"
    shutil.copyfile(fixture / font.name, font)
    original_font = font.read_bytes()
    srt = directory / "captions.srt"
    cue_count = 450
    data = "\n\n".join(
        f"{i+1}\n{clock(5762+i*4)},000 --> {clock(5762+(i+1)*4)},000\n"
        f"Keynote caption {i+1:03d} describes the slide.\n"
        "Check each label before the next change."
        for i in range(cue_count)
    ).encode() + b"\n"
    srt.write_bytes(data)
    imported = json.loads(run([cli, "edit", "import-srt", srt, "--json"]).stdout)
    assert len(imported["cues"]) == cue_count
    assert imported["source_sha256"] == hashlib.sha256(data).hexdigest()
    attachment, = project["subtitle_attachments"]
    attachment.update(path=srt.name, sha256=imported["source_sha256"])
    corrected = "Read the final slide before the cut."
    attachment["caption_overrides"] = {"srt-450": {"text": corrected, "hidden": False,
                                                   "sha256": attachment["sha256"]}}
    project["default_layout"] = "Portrait"
    path = directory / "project.json"
    path.write_text(json.dumps(project))
    validated = json.loads(run([cli, "edit", "validate", path, "--json"]).stdout)["resolved"]
    assert validated["output_frame_count"] == 45065
    assert validated["subtitle_attachments"][0]["cues"] == imported["cues"]
    explained = json.loads(run([cli, "edit", "explain", path, "--frame", 45064, "--json"]).stdout)
    cue, = explained["subtitles"]
    assert cue["visible"] and cue["cue"] == imported["cues"][-1]
    assert cue["caption"]["text"] == corrected and cue["end"] == {"num":9013,"den":5}
    ink = cue["painted_bounds"]
    assert 64 <= ink["x"] < ink["x"] + ink["width"] <= 1016
    assert 1450 <= ink["y"] < ink["y"] + ink["height"] <= 1824

    log = directory / "player.log"
    command = [str(cli), "edit", "play", str(path), "--layout", "Landscape",
               "--start", "00:30:02", "--pause-at", "00:30:02", "--timings"]
    env = playback_environment(name, os.devnull)
    env["PATH"] = "/no-runtime-tools"
    seeks = list(range(1797, 1741, -5))
    with log.open("wb") as stream, subprocess.Popen(command, cwd=directory, env=env,
            stdout=stream, stderr=subprocess.STDOUT) as player:
        try:
            win = await_title(display, player, label(1802).replace("Portrait", "Landscape"))
            # The late caption must still use the watched font bytes when first
            # rasterized after the layout switch. A path reread would fail.
            font.write_bytes(b"font path changed after opening the project")
            key(display, win, ord("l"))
            assert await_title(display, player, label(1802)) == win
            # Use the host tools only to capture evidence of the FreeJ window.
            capture_window(display, win, directory / "late-portrait.png")
            for target in seeks:
                key(display, win, 0xff51)
                assert await_title(display, player, label(target)) == win
            key(display, win, ord("a"))
            await_title(display, player, "Confirm approval")
            key(display, win, 0xff0d)
            await_title(display, player, "Approved Portrait")
            key(display, win, ord("q"))
            assert player.wait(timeout=5) == 0
        finally:
            font.write_bytes(original_font)
            if player.poll() is None:
                player.kill()

    status = json.loads(run([cli, "edit", "review-status", path, "--json"]).stdout)
    assert {view["layout"]:view["status"] for view in status["layouts"]} == {
        "Landscape": "pending", "Portrait": "approved",
    }
    counters = dict(re.findall(r"(caption_\w+)=(\d+)", log.read_text()))
    assert int(counters["caption_rasterizations"]) == 1 + len(seeks), counters
    assert 0 < int(counters["caption_raster_peak_bytes"]) <= 1024*1024, counters
    print(f"PASS {cue_count} imported cues, late layout switch and {len(seeks)} seeks; "
          f"peak retained caption rasters {counters['caption_raster_peak_bytes']} bytes")
    return {"command": command, "cue_count": cue_count, "last_cue": cue, "seeks": seeks,
            "counters": counters, "status": status}


def profile(args, work):
    fixture = args.fixture or work / "fixture"
    if not args.fixture:
        create(fixture, long_form=True)
    result = {"media": source_oracle(fixture / "long.mkv"), "runs": [], "medians": []}
    with x11(work, os.environ.copy()) as name:
        display = xlib["Display"](name)
        try:
            env = playback_environment(name, os.devnull)
            if args.dialogue_only:
                result["dialogue"] = dialogue_playback(args.cli, fixture, work, display, name)
                (work / "profile.json").write_text(json.dumps(result, indent=2) + "\n")
                print(json.dumps(result["dialogue"]))
                return
            for start, paused in [(3, False), (13, False), (1802, False), (3, True),
                                  (13, True), (8, True), (1802, True)]:
                group = []
                for repetition in range(args.repeats):
                    row = observe(args.cli, fixture, work, display, env, start, paused, repetition, args.baseline)
                    group.append(row)
                    result["runs"].append(row)
                    (work / "profile.json").write_text(json.dumps(result, indent=2) + "\n")
                metrics = ["elapsed_ms", "launch_to_display_ms", "keypress_to_display_ms", "peak_rss_kib"]
                result["medians"].append(dict(start_sequence_s=start, paused=paused, **{
                    k: statistics.median(r[k] for r in group) for k in metrics if group[0][k] is not None}))
            if not args.baseline:
                result["duration_scaling"] = check_duration_scaling(args.cli, fixture, work, display, env)
                result["sustained"] = sustained(args.cli, fixture, work, display, name)
                result["dialogue"] = dialogue_playback(args.cli, fixture, work, display, name)
                result["cut_resources"] = check_finished_clips(args.cli, fixture, work, display, name)
                result["caption_capacity"] = check_caption_capacity(args.cli, fixture, work, display, name)
        finally:
            display.x.XCloseDisplay(display.ptr)
    (work / "profile.json").write_text(json.dumps(result, indent=2) + "\n")
    print(json.dumps(result["medians"]))


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("cli", type=Path)
    parser.add_argument("--fixture", type=Path)
    parser.add_argument("--output", type=Path)
    parser.add_argument("--dialogue-only", action="store_true", help="compare seeked dialogue with the continuous reference")
    parser.add_argument("--baseline", action="store_true", help="accept the prior binary's timing fields")
    parser.add_argument("--repeats", type=int, choices=range(1, 11), default=1)
    args = parser.parse_args()
    args.cli = args.cli.resolve()
    if args.fixture:
        args.fixture = args.fixture.resolve()
    if args.output:
        args.output.mkdir()
        profile(args, args.output.resolve())
    else:
        with tempfile.TemporaryDirectory() as work:
            profile(args, Path(work))
