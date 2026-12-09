"""Observe successful presentation and retain reproducible output-device failures."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile
import time

sys.dont_write_bytecode = True
from keynote_fixture import create
from test_play import await_title, capture_window, key, playback_environment, x11, xlib


def counters(text, prefix):
    lines = [line for line in text.splitlines() if line.startswith(prefix)]
    return [{name: float(value) for name, value in re.findall(r"(\w+)=([\d.]+)", line)}
            for line in lines]


def wait_marker(path, prefix, process):
    deadline = time.monotonic() + 15
    while time.monotonic() < deadline:
        rows = counters(path.read_text(), prefix)
        if rows:
            return rows[-1]
        assert process.poll() is None, path.read_text()
        time.sleep(.005)
    raise AssertionError(path.read_text())


def exercise(cli, work):
    fixture = work / "fixture"
    create(fixture)
    # Begin on the actual source picture, rather than the five-second title.
    original = json.loads((fixture / "opening.json").read_text())
    original["titles"] = []
    for clip in original["clips"]:
        clip["at"] = {"num": 0, "den": 1}
    project = fixture / "startup.json"
    project.write_text(json.dumps(original))
    rows = []
    with x11(work, os.environ.copy()) as name:
        display = xlib["Display"](name)
        try:
            for verb, cache_usable in (("play", True), ("preview", True), ("play", False), ("preview", False)):
                label = verb if cache_usable else verb + "-unusable-cache"
                base = [str(cli), "edit", verb, str(project)]
                if verb == "preview":
                    base.append("--screen")
                command = base + ["--pause-at", "00:00:00", "--timings", "--json"]
                env = playback_environment(name, work / f"{label}.raw")
                cache = work / f"{label}-cache"
                if not cache_usable:
                    cache.write_text("regular file, not a cache directory")
                env["XDG_CACHE_HOME"] = str(cache)
                log = work / f"{label}.stderr"
                output = work / f"{label}.stdout"
                launch = time.monotonic()
                with log.open("wb") as err, output.open("wb") as out, subprocess.Popen(
                        command, env=env, stdout=out, stderr=err) as process:
                    try:
                        window = await_title(display, process, "Sequence 00:00:00.000", "Paused")
                        observed = time.monotonic()
                        rgb, width, height = capture_window(display, window, work / f"{label}.png")
                        # The captured source has substantial nonblack ink above
                        # the footer; a window title alone is not picture evidence.
                        picture = rgb[:width * (height-40) * 3]
                        assert sum(value > 40 for value in picture) > len(picture) // 20
                        first = wait_marker(log, "first_picture_ms=", process)
                        lag = observed * 1000 - first["present_monotonic_ms"]
                        assert 0 <= lag < 1000, (lag, first)
                        assert 0 < first["startup_hash_bytes"] and first["startup_index_frames"] > 0
                        assert first["first_decode_ms"] <= first["first_evaluate_ms"] + .01
                        assert first["first_picture_ms"] >= first["load_project_ms"]
                        # A source step adds decoder work without changing the
                        # already emitted first-picture snapshot.
                        key(display, window, 0xff53)
                        await_title(display, process, "Sequence 00:00:00.040", "Paused")
                        assert counters(log.read_text(), "first_picture_ms=") == [first]
                        updated = dict(original, revision=2)
                        project.write_text(json.dumps(updated))
                        requested = time.monotonic()
                        key(display, window, ord("r"))
                        await_title(display, process, "Reloaded revision 2")
                        reload = wait_marker(log, "reload_picture_ms=", process)
                        assert reload["present_monotonic_ms"] >= requested * 1000
                        assert reload["reload_picture_ms"] > 0
                        assert reload["reload_index_frames"] == 0
                        assert reload["reload_index_memory_hits"] == 1 and reload["reload_index_disk_hits"] == 0
                        project.write_text("{")
                        key(display, window, ord("r"))
                        await_title(display, process, "Reload failed:")
                        assert len(counters(log.read_text(), "reload_picture_ms=")) == 1
                        key(display, window, ord("q"))
                        assert process.wait(timeout=5) == 0
                    finally:
                        if process.poll() is None:
                            process.kill()
                        process.wait(timeout=5)
                project.write_text(json.dumps(original))
                rows.append(dict(command=command, cache_usable=cache_usable, launch_monotonic=launch,
                                 observed_picture_monotonic=observed, presentation_lag_ms=lag,
                                 picture_sha256=hashlib.sha256(picture).hexdigest(),
                                 first=first, reload=reload, exit=process.returncode))
                if not cache_usable:
                    assert cache.is_file()
                    continue
                for failure, changes in (
                    ("unavailable-backend", {"SDL_AUDIO_DRIVER": "freej-unavailable-audio"}),
                    ("unopenable-device", {"SDL_AUDIO_DISK_OUTPUT_FILE": str(work / "absent/output.raw")}),
                    ("unavailable-video", {"SDL_VIDEO_DRIVER": "freej-unavailable-video"})):
                    result = subprocess.run(command, env=dict(env, **changes), capture_output=True, timeout=15)
                    stem = work / f"{verb}-{failure}"
                    stem.with_suffix(".stdout").write_bytes(result.stdout)
                    stem.with_suffix(".stderr").write_bytes(result.stderr)
                    value = json.loads(result.stdout)
                    assert result.returncode == 2 and not value["ok"], (failure, value)
                    assert value["error"]["code"] == "playback_error", value
                    message = value["error"]["message"]
                    expected = "open audio playback device" if failure == "unopenable-device" else "initialize preview devices"
                    assert expected in message, (failure, message)
                    assert not counters(result.stderr.decode(), "first_picture_ms=")
                    rows.append(dict(command=command, overrides=changes, exit=result.returncode, error=value))
        finally:
            display.x.XCloseDisplay(display.ptr)
    (work / "observations.json").write_text(json.dumps(rows, indent=2) + "\n")
    print("PASS startup: both routes with usable/unusable stores, successful-present snapshots, pixel observations, reload, failed reload; six device failures")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("cli", type=Path)
    parser.add_argument("--output", type=Path)
    args = parser.parse_args()
    if args.output:
        args.output.mkdir()
        exercise(args.cli.resolve(), args.output.resolve())
    else:
        with tempfile.TemporaryDirectory(prefix="edit-play-startup-") as directory:
            exercise(args.cli.resolve(), Path(directory))
