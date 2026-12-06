"""Rehearse the saved keynote handoff with the real player and independent PCM."""

import argparse
from array import array
from contextlib import contextmanager
from fractions import Fraction
import hashlib
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile

sys.dont_write_bytecode = True
from keynote_fixture import create
from test_composite_fade import table
from test_dialogue import FILTER, RATE, f32
from test_play import (LAYOUT_FOOTER, await_title, capture_window, check_window_picture,
                       key, playback_environment, run, x11, xlib)


SOURCE_SKILL = Path(__file__).resolve().parents[2] / ".agents/skills/freej-edit"
ASSETS = ("keynote.mkv", "slide.mkv", "DejaVuSans.ttf", "glossary.srt",
          "portrait-layout/upper.png", "portrait-layout/lower.png")
PAUSE = "Sequence 00:00:13.000 | Slide source 01:36:10.000 | Paused"
TITLE_PAUSE = "Portrait | Sequence 00:00:03.000 | No video clip | Paused"
END = "Sequence 00:00:16.360 | Slide source 01:36:13.360 | End"


def hashes(directory):
    return {asset: hashlib.sha256((directory / asset).read_bytes()).hexdigest() for asset in ASSETS}


def title_band(capture):
    rgb, width, height = capture
    picture_height = height - LAYOUT_FOOTER
    stride = width * 3
    rows = [y / picture_height for y in range(picture_height)
            if any(min(rgb[i:i+3]) > 220 for i in range(y*stride, (y+1)*stride, 3))]
    assert rows, "opening title is missing"
    return min(rows), max(rows)


def compare_audio(movie, capture):
    speech_samples = 547200  # 11.4 s at 48 kHz, after the five-second opening.
    decoded = run(["ffmpeg", "-v", "error", "-i", movie, "-map", "0:a", "-af",
                   f"atrim=end_sample={speech_samples},{FILTER}", "-f", "f32le", "-"]).stdout
    speech = array("f", decoded)
    assert len(speech) == speech_samples
    expected = array("f", (sample * f32(min(1, i / 3840, (len(speech)-i) / 24000))
                           for i, sample in enumerate(speech)))
    device = array("f", capture.read_bytes())
    assert device[::2] == device[1::2]
    actual = device[::2]
    source_onset = next(i for i, sample in enumerate(expected) if abs(sample) > .05)
    device_onset = next(i for i, sample in enumerate(actual) if abs(sample) > .05)
    origin = device_onset - 2*RATE - source_onset
    start = origin + 2*RATE
    assert 0 <= origin < RATE//4 and len(actual) >= start + len(expected), (origin, len(actual))
    assert not any(actual[origin:start])
    max_error = max(abs(a-b) for a, b in zip(actual[start:start+len(expected)], expected))
    assert max_error < 2e-6 and abs(max(map(abs, expected)) - .79) < 1e-6, max_error
    return {"compared_frames": len(expected), "worst_absolute_error": max_error,
            "peak": max(map(abs, expected)), "device_preroll_frames": origin,
            "fade_in_frames": 3840, "fade_out_frames": 24000}


def exercise(cli, skill, raw, evidence):
    work = evidence / "Keynote edit"
    inputs = work / "source"
    shutil.copytree(skill / "guide/editor-demo/keynote", work)
    for asset in ASSETS:
        target = inputs / asset
        target.parent.mkdir(parents=True, exist_ok=True)
        shutil.copyfile(raw / asset, target)
    original_assets = hashes(raw)
    assert hashes(inputs) == original_assets
    project = work / "project.json"
    scene = work / "portrait.json"
    playback = {}
    commands = []
    only_cli = evidence / "runtime"
    only_cli.mkdir()
    (only_cli / "freej").symlink_to(cli)
    environment = dict(os.environ, PATH=str(only_cli), HOME=str(evidence),
                       XDG_CACHE_HOME=str(evidence / ".cache"))

    def edit(*args, expected_exit=0):
        argv = ["freej", "edit", *map(str, args), "--json"]
        response = subprocess.run(argv, cwd=work, env=environment, capture_output=True, timeout=30)
        commands.append({"argv": argv, "exit": response.returncode})
        assert response.returncode == expected_exit, (argv, response.stdout, response.stderr)
        return json.loads(response.stdout)

    @contextmanager
    def player(name, *args):
        argv = ["freej", "edit", "play", project.name, *args]
        device = evidence / f"{name}.raw"
        env = dict(playback_environment(display_name, device), **{
            key: environment[key] for key in ("PATH", "HOME", "XDG_CACHE_HOME")})
        with (evidence / f"{name}.log").open("wb") as stream:
            process = subprocess.Popen(argv, cwd=work, env=env, stdout=stream, stderr=subprocess.STDOUT)
            try:
                yield process
            finally:
                if process.poll() is None:
                    process.terminate()
                    try:
                        process.wait(timeout=5)
                    except subprocess.TimeoutExpired:
                        process.kill()
                        process.wait(timeout=5)
                commands.append({"argv": argv, "exit": process.returncode})

    def shot(display, window, name):
        playback[name] = display.window_title(window)
        return capture_window(display, window, evidence / f"{name}.png")

    def close(display, window, process):
        key(display, window, ord("q"))
        assert process.wait(timeout=5) == 0

    trim = ("patch", project.name, "--patch", "trim.patch.json")
    assert edit(*trim, "--dry-run")["revision"] == 2
    assert edit(*trim)["revision"] == 2
    initial = edit("review-status", project.name)
    baseline = project.read_bytes()
    (evidence / "baseline-project.json").write_bytes(baseline)
    assert all(layout["status"] == "pending" for layout in initial["layouts"])
    with x11(evidence, os.environ.copy()) as display_name:
        display = xlib["Display"](display_name)
        try:
            with player("baseline", "--layout", "Landscape", "--start", "00:00:03",
                        "--pause-at", "00:00:13") as process:
                window = await_title(display, process, "Landscape | Sequence 00:00:03.", "No video clip")
                assert title_band(shot(display, window, "opening-landscape"))[1] < .35
                assert await_title(display, process, "Sequence 00:00:05.", "Slide source 01:36:02.") == window
                assert await_title(display, process, f"Landscape | {PAUSE}", exact=True) == window
                check_window_picture(shot(display, window, "landscape-pause"), "Landscape")
                key(display, window, ord("l"))
                assert await_title(display, process, f"Portrait | {PAUSE}", exact=True) == window
                check_window_picture(shot(display, window, "portrait-pause"), "Portrait")
                key(display, window, ord("n"))
                await_title(display, process, PAUSE, "Add note")
                for char in "move caption down":
                    key(display, window, ord(char))
                key(display, window, 0xff0d)
                await_title(display, process, PAUSE, "Saved note-1 (rev 2)")
                shot(display, window, "note-saved")
                close(display, window, process)
            assert project.read_bytes() == baseline
            note, = edit("notes", project.name)["notes"]
            position = note["position"]
            assert edit("note", project.name, "--id", note["id"])["note"] == note
            assert note["text"] == "move caption down"
            assert position["revision"] == initial["revision"] and position["layout"] == "Portrait"
            assert position["frame"] == 325 and position["source_time"] == {"num": 5770, "den": 1}

            revised = json.loads(baseline)
            revised["layouts"][1]["title_placements"][0]["y"] = 1530
            revised["revision"] = 3
            project.write_text(json.dumps(revised) + "\n")
            layout = json.loads(scene.read_bytes())
            next(box for box in layout["root"]["children"]
                 if box["id"] == "caption-region")["overlay"]["y"] = 1400
            scene.write_text(json.dumps(layout) + "\n")
            assert edit("validate", project.name)["resolved"]["layouts"][1]["subtitle_style"]["safe_area"]["y"] == 1450
            with player("title", "--layout", "Portrait", "--start", "00:00:03",
                        "--pause-at", "00:00:03") as process:
                window = await_title(display, process, TITLE_PAUSE, exact=True)
                assert title_band(shot(display, window, "revised-title"))[0] > .75
                close(display, window, process)

            correction = ("patch", project.name, "--patch", "caption.patch.json")
            suggestions = edit("suggest-captions", project.name, "--attachment", "keynote-captions")
            assert suggestions["suggestions"][0]["after"] == "BIP SHRINCS and BIP SHRINCS."
            assert edit(*correction, "--dry-run")["revision"] == 4
            assert edit(*correction)["revision"] == 4
            (evidence / "revised-project.json").write_bytes(project.read_bytes())
            (evidence / "revised-scene.json").write_bytes(scene.read_bytes())

            with player("review", "--note", note["id"]) as process:
                window = await_title(display, process, f"Portrait | {PAUSE}", "note-1 | Remapped | Revision 4",
                                     "Original Portrait | Sequence 00:00:13.000 | rev 2")
                shot(display, window, "note-return")
                key(display, window, ord("a"))
                await_title(display, process, PAUSE, "Approve Portrait", "Revision 4", "Confirm approval")
                key(display, window, 0xff0d)
                await_title(display, process, PAUSE, "Approved Portrait", "Revision 4", "approval-1")
                shot(display, window, "portrait-approved")
                close(display, window, process)

            # Play the approved edit through EOF to capture both dialogue fades.
            with player("dialogue", "--layout", "Landscape", "--start", "00:00:03") as process:
                window = await_title(display, process, "Landscape | Sequence 00:00:05.", "Slide source 01:36:02.")
                key(display, window, ord("l"))
                assert await_title(display, process, "Portrait | Sequence 00:00:05.",
                                   "Slide source 01:36:02.") == window
                await_title(display, process, f"Portrait | {END}", timeout=20)
                close(display, window, process)
        finally:
            display.x.XCloseDisplay(display.ptr)
    pcm = compare_audio(inputs / "keynote.mkv", evidence / "dialogue.raw")
    approved = edit("review-status", project.name)
    approval, = approved["approvals"]
    assert approval["id"] == "approval-1" and approval["revision"] == approved["revision"]
    assert [entry["status"] for entry in approved["layouts"]] == ["pending", "approved"]
    assert approval["watched_sha256"] == approved["layouts"][1]["watched_sha256"]
    assert edit("notes", project.name)["notes"] == [note]
    sidecar = work / "project.json.notes.json"
    sidecar_before = sidecar.read_bytes()

    # Inspect the final tick of the saved Portrait cut and a no-fade reference.
    document = json.loads(project.read_bytes())
    document["default_layout"] = "Portrait"
    reference = work / "fade-oracle.json"
    reference.write_text(json.dumps(document))
    faded = evidence / "faded"
    frame = edit("swatch", reference.name, "--frame", 409, "-o", faded)["explain"]
    document.pop("picture_fade_out")
    reference.write_text(json.dumps(document))
    plain = evidence / "plain"
    edit("swatch", reference.name, "--frame", 409, "-o", plain)
    reference.unlink()
    cue, = frame["subtitles"]
    assert cue["visible"] and cue["cue"]["id"] == "srt-11"
    assert cue["cue"]["end"] == {"num": 144338, "den": 25}
    assert cue["end"] == {"num": 82, "den": 5} and cue["painted_bounds"]["y"] >= 1450
    assert frame["picture_gain"] == {"num": 2, "den": 25}
    def rgb(directory):
        return run(["ffmpeg", "-v", "error", "-i", directory / "after.bmp", "-pix_fmt", "rgb24",
                    "-threads", "1", "-f", "rawvideo", "-"]).stdout

    expected = rgb(plain).translate(table(Fraction(2, 25)))
    actual = rgb(faded)
    assert len(actual) == len(expected) and max(actual) > 0
    difference = max(abs(a-b) for a, b in zip(actual, expected))
    assert difference <= 1, difference
    assert edit("explain", project.name, "--frame", 410, expected_exit=2)["error"]["field"] == "/frame"

    changed = json.loads(project.read_bytes())
    changed["revision"] = 5
    changed["titles"][0]["text"] = "Keynote recut"
    project.write_text(json.dumps(changed) + "\n")
    history = edit("review-status", project.name)
    assert history["revision"]["number"] == 5 and history["approvals"] == [approval]
    assert history["layouts"][1]["status"] == "pending"
    assert history["layouts"][1]["earlier_approval_ids"] == ["approval-1"]
    assert sidecar.read_bytes() == sidecar_before and hashes(raw) == hashes(inputs) == original_assets
    assert all(not path.is_file() for pattern in ("*.mkv", "*.webm", "*.mov") for path in work.glob(pattern))
    evidence.joinpath("handoff.json").write_text(json.dumps({
        "cli": str(cli), "cwd": str(work), "window_titles": playback, "commands": commands,
        "baseline": initial["revision"], "approved": approved, "history": history, "note": note,
        "artwork_corners": ["upper-left", "upper-right", "lower-left", "lower-right"],
        "pcm": pcm, "picture_fade": {"frame": 409, "gain": frame["picture_gain"], "max_error": difference},
        "clipped_cue": cue, "source_assets": original_assets,
    }, indent=2) + "\n")
    print(f"PASS keynote review and approval history, all slide corners, clipped caption and "
          f"{pcm['compared_frames']} dialogue frames (max error {pcm['worst_absolute_error']:.3g})")


def main(args, directory):
    raw = args.fixture
    if raw is None:
        raw = directory / "Keynote source"
        create(raw, portrait=True)
    exercise(args.cli.resolve(), args.skill, raw.resolve(), directory)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("cli", type=Path)
    parser.add_argument("--skill", type=Path, default=SOURCE_SKILL)
    parser.add_argument("--fixture", type=Path)
    parser.add_argument("--output", type=Path)
    args = parser.parse_args()
    if args.output:
        args.output.mkdir()
        main(args, args.output.resolve())
    else:
        with tempfile.TemporaryDirectory(prefix="FreeJ keynote ") as directory:
            main(args, Path(directory))
