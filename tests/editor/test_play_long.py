"""Profile real long-form opens and five-second Left seeks in the review window."""
import argparse
from array import array
import copy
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
from test_play import await_title, key, playback_environment, run, x11, xlib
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
    marker = next(i for i in range(42000, min(len(samples)-6, 63000))
                  if samples[i] == 0.75 and samples[i+6] == 0)
    origin = marker - 48000
    assert len(src) == 84800 and 0 <= origin < 12000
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
            "device_origin_sample": origin, "compared_sample_frames": 6*len(src),
            "last_label": "00:30:02.560 | Slide source 02:05:59.560 | End"}


def check_finished_clips(cli, fixture, work, display, name):
    # Each cut refers to the same recording. Only the displayed clip needs a
    # live decoder, even after traversing many source handles in one process.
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
            assert len(handles) <= 1, f"{len(handles)} open recording handles after ten cuts"
            key(display, win, ord("q"))
            assert p.wait(timeout=5) == 0
        finally:
            if p.poll() is None:
                p.kill()
    return {"command": command, "cwd": str(directory), "exit": 0, "completed_cuts": 10,
            "open_recording_handles": len(handles)}


def profile(args, work):
    fixture = args.fixture or work / "fixture"
    if not args.fixture:
        create(fixture, long_form=True)
    result = {"media": source_oracle(fixture / "long.mkv"), "runs": [], "medians": []}
    with x11(work, os.environ.copy()) as name:
        display = xlib["Display"](name)
        try:
            env = playback_environment(name, os.devnull)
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
                result["cut_resources"] = check_finished_clips(args.cli, fixture, work, display, name)
        finally:
            display.x.XCloseDisplay(display.ptr)
    (work / "profile.json").write_text(json.dumps(result, indent=2) + "\n")
    print(json.dumps(result["medians"]))


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("cli", type=Path)
    parser.add_argument("--fixture", type=Path)
    parser.add_argument("--output", type=Path)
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
