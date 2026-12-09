"""Retain paired H.264/AAC opens and reloads with per-file OS cache controls."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import platform
import shutil
import statistics
import subprocess
import sys
import time

sys.dont_write_bytecode = True
from test_play import await_title, capture_window, key, playback_environment, run, x11, xlib
from test_play_long import prepare_cache
from test_play_startup import wait_marker
from native_profile_services import utc


def write(path, value):
    path.write_text(json.dumps(value, indent=2) + "\n")


def digest(path):
    h = hashlib.sha256()
    with path.open("rb") as stream:
        for block in iter(lambda: stream.read(1024 * 1024), b""):
            h.update(block)
    return h.hexdigest()


def fixture(directory, seconds, source=None, title_edits=False):
    directory.mkdir()
    movie = directory / "source.mp4"
    command = ["ffmpeg", "-v", "error", "-f", "lavfi", "-i", "testsrc2=size=96x54:rate=5",
               "-f", "lavfi", "-i", "sine=frequency=440:sample_rate=8000",
               "-t", str(seconds), "-map", "0:v", "-map", "1:a",
               "-vf", "drawbox=color=red:t=fill:enable=eq(n\\,0)",
               "-c:v", "libx264", "-threads:v", "1", "-g", "10", "-keyint_min", "10",
               "-sc_threshold", "0", "-bf", "2", "-c:a", "aac", "-b:a", "32k", "-ac", "1",
               "-movflags", "+faststart", str(movie)]
    if source:
        original = json.loads((source / "input.json").read_text())
        shutil.copyfile(source / "source.mp4", movie)
        assert digest(movie) == original["input_sha256"]
        command = original["generation_command"]
    else:
        run(command)
    probe_command = ["ffprobe", "-v", "error", "-show_streams", "-show_format", "-of", "json", str(movie)]
    probe = json.loads(run(probe_command).stdout)
    assert [stream["codec_name"] for stream in probe["streams"]] == ["h264", "aac"]
    assert probe["streams"][0]["has_b_frames"] > 0
    oracle_command = ["ffmpeg", "-v", "error", "-i", str(movie), "-map", "0:v", "-frames:v", "1",
                      "-vf", "scale=192:108", "-threads", "1", "-pix_fmt", "rgb24", "-f", "rawvideo", "-"]
    oracle = run(oracle_command).stdout
    assert len(oracle) == 192 * 108 * 3 and oracle[0] > 200 and oracle[1] < 10
    (directory / "first.rgb").write_bytes(oracle)
    q = lambda n: {"num": n, "den": 1}
    clips = [dict(id="clip-"+kind, asset="recording", stream=index, track=kind, at=q(0),
                  range={"unit": "time", "start": q(0), "end": q(seconds)},
                  fade_in=q(0), fade_out=q(0),
                  transform={"fit": "fit", "rotation": 0, "crop": None} if index == 0 else None)
             for index, kind in enumerate(("video", "audio"))]
    document = dict(format="freej-edit", version=2, revision=1, id="Startup",
                    assets=[{"id": "recording", "path": movie.name}],
                    tracks=[{"id": kind, "kind": kind} for kind in ("video", "audio")],
                    clips=clips, canvas={"width": 192, "height": 108}, cadence=q(25),
                    audio={"sample_rate": 48000, "channels": 1})
    if title_edits:
        font = directory / "DejaVuSans.ttf"
        shutil.copyfile(Path(__file__).parent / "fonts/DejaVuSans.ttf", font)
        document["titles"] = [dict(id="heading", text="Revision 1", begin=q(0), end=q(seconds),
            font=dict(path=font.name, sha256=digest(font)), size=10, wrap_width=180,
            align="left", padding=0, foreground="#ffffffff", background="#00000000",
            outline=dict(width=0, color="#00000000"),
            safe=dict.fromkeys(("left", "right", "top", "bottom"), 0),
            transform=dict(x=1, y=60, scale=q(1), rotation=0))]
    project = directory / "project.json"
    write(project, document)
    metadata = dict(generation_command=command, copied_from=str(source) if source else None,
                    probe_command=probe_command, oracle_command=oracle_command,
                    duration_seconds=seconds, input_sha256=digest(movie), input_bytes=movie.stat().st_size,
                    first_picture_sha256=hashlib.sha256(oracle).hexdigest(), probe=probe)
    write(directory / "input.json", metadata)
    return project, metadata, oracle


def residency(movie, state):
    result = dict(request=state, resident_bytes=None, error=None)
    try:
        result["resident_bytes"] = prepare_cache(movie, state == "DONTNEED")
        if result["resident_bytes"] is None:
            result["error"] = "fincore unavailable; residency unknown"
    except (OSError, AttributeError, subprocess.SubprocessError) as error:
        result["error"] = str(error)
    result["observed_at"] = utc()
    return result


def cache_files(root):
    return [{"path": str(path.relative_to(root)), "bytes": path.stat().st_size}
            for path in sorted(root.rglob("*")) if path.is_file()]


def picture(display, window, output, oracle):
    rgb, width, height = capture_window(display, window, output)
    assert (width, height) == (192, 148), (width, height)
    # Reload status overlays the bottom of the picture. The upper half remains
    # source pixels, including the independent first-frame-only red marker.
    actual, expected = rgb[:192 * 54 * 3], oracle[:192 * 54 * 3]
    error = max(abs(a-b) for a, b in zip(actual, expected))
    assert error <= 3, error
    return dict(max_rgb_error=error, observed_rgb_sha256=hashlib.sha256(actual).hexdigest())


def observe(args, project, metadata, oracle, work, display, name, cache, state, repetition, process_number):
    movie = project.parent / "source.mp4"
    stem = f"{project.parent.name}-{args.verb}-{state}-{repetition}-process{process_number}"
    command = [str(args.cli), "edit", args.verb, str(project)]
    if args.verb == "preview":
        command.append("--screen")
    command += ["--pause-at", "00:00:00", "--timings"]
    env = dict(playback_environment(name, os.devnull), XDG_CACHE_HOME=str(cache),
               MESA_SHADER_CACHE_DIR=str(work / "driver-cache"))
    environment = {key: env[key] for key in ("DISPLAY", "SDL_VIDEO_DRIVER", "SDL_RENDER_DRIVER", "SDL_AUDIO_DRIVER", "SDL_AUDIO_DISK_OUTPUT_FILE", "XDG_CACHE_HOME", "MESA_SHADER_CACHE_DIR", "LD_LIBRARY_PATH") if key in env}
    log, output = work / f"{stem}.stderr", work / f"{stem}.stdout"
    before = cache_files(cache)
    os_state = residency(movie, state)
    launched_at, launch = utc(), time.monotonic()
    common = dict(media=project.parent.name, verb=args.verb, os_cache_request=state, repetition=repetition,
                  process_number=process_number, cache_history="new-root" if process_number == 1 else "after-prior-process",
                  freej_cache_state="populated" if before else "empty", freej_cache_files=before,
                  input_sha256=metadata["input_sha256"], command=command, cwd=str(work), environment=environment)
    rows = []
    with log.open("wb") as err, output.open("wb") as out, subprocess.Popen(
            command, cwd=work, env=env, stdout=out, stderr=err) as process:
        try:
            window = await_title(display, process, "Sequence 00:00:00.000", "Paused", timeout=30)
            observed = time.monotonic()
            first = wait_marker(log, "first_picture_ms=", process)
            evidence = picture(display, window, work / f"{stem}-open.png", oracle)
            rows.append(dict(common, operation="fresh-process-open", os_residency=os_state,
                             started_at=launched_at, launch_monotonic=launch,
                             observed_picture_monotonic=observed, launch_to_observed_ms=(observed-launch)*1000,
                             observation_lag_ms=observed*1000-first["present_monotonic_ms"],
                             timings=first, picture=evidence))
            document = json.loads(project.read_text())
            document["revision"] += 1
            if args.title_edits:
                document["titles"][0]["text"] = f"Revision {document['revision']}"
            write(project, document)
            before_reload = cache_files(cache)
            reload_os_state = residency(movie, state)
            requested_at, requested = utc(), time.monotonic()
            key(display, window, ord("r"))
            await_title(display, process, f"Reloaded revision {document['revision']}", timeout=30)
            observed = time.monotonic()
            reload = wait_marker(log, "reload_picture_ms=", process)
            evidence = picture(display, window, work / f"{stem}-reload.png", oracle)
            rows.append(dict(common, operation="same-process-reload", freej_cache_state="populated" if before_reload else "empty",
                             freej_cache_files=before_reload, cache_history="after-open-in-same-process",
                             os_residency=reload_os_state, started_at=requested_at, request_monotonic=requested,
                             observed_picture_monotonic=observed, request_to_observed_ms=(observed-requested)*1000,
                             observation_lag_ms=observed*1000-reload["present_monotonic_ms"],
                             timings=reload, picture=evidence))
            if args.verb == "preview" and args.expect_index_reuse and process_number == 1:
                # The timing observations above stop at presentation. Wait
                # for the background job only to seed the next process.
                deadline = time.monotonic() + 30
                while not list(cache.rglob("*.fjvi")):
                    assert process.poll() is None and time.monotonic() < deadline, log.read_text()
                    time.sleep(.005)
            key(display, window, ord("q"))
            assert process.wait(timeout=5) == 0
        finally:
            if process.poll() is None:
                process.kill()
            process.wait(timeout=5)
    stderr = log.read_text()
    assert "play_device video_driver=x11 audio_driver=disk" in stderr
    for row in rows:
        row.update(exit=process.returncode, finished_at=utc(), stdout_file=output.name, stderr_file=log.name,
                   cache_files_after=cache_files(cache))
    write(work / f"{stem}.rows.json", rows)
    for row in rows:
        assert 0 <= row["observation_lag_ms"] < 1000, (stem, row["operation"], row["observation_lag_ms"])
        prefix = "startup" if row["operation"] == "fresh-process-open" else "reload"
        timings = row["timings"]
        row["hit_tier"] = ("memory" if timings.get(f"{prefix}_index_memory_hits", 0) else
                           "disk" if timings.get(f"{prefix}_index_disk_hits", 0) else
                           "scan" if timings[f"{prefix}_index_frames"] else "unknown")
        row["title_edit"] = args.title_edits
        if args.expect_scans:
            assert row["timings"][f"{prefix}_index_frames"] == metadata["duration_seconds"] * 5, row
            assert row["timings"][f"{prefix}_hash_bytes"] >= metadata["input_bytes"], row
            assert row["freej_cache_state"] == "empty" and not row["cache_files_after"], (stem, "unexpected XDG cache files")
        if args.expect_index_reuse:
            wanted = "memory" if prefix == "reload" else "scan" if process_number == 1 else "disk"
            assert row["hit_tier"] == wanted, row
            indexed_frames = timings[f"{prefix}_index_frames"]
            if args.verb == "preview" and wanted == "scan":
                assert 0 < indexed_frames <= metadata["duration_seconds"] * 5, row
            else:
                assert indexed_frames == (metadata["duration_seconds"] * 5 if wanted == "scan" else 0), row
            assert timings[f"{prefix}_index_builds"] == int(wanted == "scan"), row
            assert timings[f"{prefix}_index_memory_hits"] == int(wanted == "memory"), row
            assert timings[f"{prefix}_index_disk_hits"] == int(wanted == "disk"), row
            expected_hash_bytes = (1 if args.verb == "preview" else 2) * metadata["input_bytes"] if wanted == "scan" else 0
            assert timings[f"{prefix}_hash_bytes"] == expected_hash_bytes, row
    write(work / f"{stem}.rows.json", rows)
    return rows


def main(args):
    args.output.mkdir()
    work = args.output.resolve()
    args.cli = args.cli.resolve()
    fixtures = {label: fixture(work / label, seconds, args.fixture_root / label if args.fixture_root else None, args.title_edits)
                for label, seconds in (("short", 12), ("long", 1800))}
    filesystem_command = ["findmnt", "-J", "-T", str(work), "-o", "SOURCE,FSTYPE,TARGET,OPTIONS"]
    filesystem = subprocess.run(filesystem_command, capture_output=True, text=True, timeout=10)
    cache = args.cli.parent.parent / "CMakeCache.txt"
    identity = dict(binary=str(args.cli), binary_sha256=digest(args.cli), benchmark_sha256=digest(Path(__file__)),
                    platform=platform.uname()._asdict(),
                    build_cache=str(cache), build_cache_sha256=digest(cache) if cache.exists() else None,
                    page_size=os.sysconf("SC_PAGE_SIZE"), screen="640x480x24", canvas="192x108", start="00:00:00",
                    filesystem_command=filesystem_command, filesystem_exit=filesystem.returncode,
                    filesystem_stdout=filesystem.stdout, filesystem_stderr=filesystem.stderr,
                    storage_type="unknown: backing block-device identity not established", physical_hardware="unmeasured",
                    ffmpeg_version=run(["ffmpeg", "-version"]).stdout.decode().splitlines()[0],
                    cache_expectation="absent persistent FreeJ index; all operations scan" if args.expect_scans else "record actual cache state",
                    repeats=args.repeats, observed_at=utc())
    identity.update(title_edits=args.title_edits, expect_index_reuse=args.expect_index_reuse)
    write(work / "identity.json", identity)
    rows = []
    with x11(work, os.environ.copy()) as name:
        display = xlib["Display"](name)
        try:
            for media, (project, metadata, oracle) in fixtures.items():
                for state in ("DONTNEED", "preread"):
                    for repetition in range(1, args.repeats+1):
                        cache_root = work / f"cache-{media}-{state}-{repetition}"
                        cache_root.mkdir()
                        for process_number in (1, 2):
                            rows.extend(observe(args, project, metadata, oracle, work, display, name,
                                                cache_root, state, repetition, process_number))
                            write(work / "rows.json", rows)
        finally:
            display.x.XCloseDisplay(display.ptr)
    groups = []
    for media in fixtures:
        for state in ("DONTNEED", "preread"):
            for process_number in (1, 2):
                for operation, metric in (("fresh-process-open", "first_picture_ms"), ("same-process-reload", "reload_picture_ms")):
                    selected = [row for row in rows if (row["media"], row["os_cache_request"], row["process_number"], row["operation"]) == (media, state, process_number, operation)]
                    values = [row["timings"][metric] for row in selected]
                    groups.append(dict(media=media, verb=args.verb, os_cache_request=state, process_number=process_number,
                                       operation=operation, repetitions=len(values), median_ms=statistics.median(values),
                                       minimum_ms=min(values), maximum_ms=max(values)))
    write(work / "summary.json", groups)
    print(f"PASS {len(rows)} paired startup/reload observations; raw rows and summaries at {work}")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("cli", type=Path)
    parser.add_argument("--output", type=Path, required=True)
    parser.add_argument("--fixture-root", type=Path, help="copy verified inputs from a previous retained benchmark")
    parser.add_argument("--verb", choices=("preview", "play"), default="preview")
    parser.add_argument("--repeats", type=int, choices=range(1, 11), default=3)
    expectations = parser.add_mutually_exclusive_group()
    expectations.add_argument("--expect-scans", action="store_true", help="assert baseline has no persistent video index")
    expectations.add_argument("--expect-index-reuse", action="store_true", help="assert scan/disk opens and memory reloads")
    parser.add_argument("--title-edits", action="store_true", help="change a real title on reload; fresh process keeps that edit")
    main(parser.parse_args())
