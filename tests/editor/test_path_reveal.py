"""Verify the shipped inline path reveal through the native editor."""
import math
import os
from pathlib import Path
import sys
import tempfile

sys.dont_write_bytecode = True
from test_geometry_cues import command
from test_media_free_sequence import decoded

WIDTH, HEIGHT = 320, 180
STROKE = bytes.fromhex("54d8eaff")
MARKER = bytes.fromhex("ffc15aff")


def pixel(pixels, x, y):
    offset = (y * WIDTH + x) * 4
    return pixels[offset:offset + 4]


def frame(cli, root, project, time, name):
    target = root / (name + ".rgba")
    command(cli, root, "frame", project, "--time", time, "--alpha", "straight", "-o", target)
    pixels = target.read_bytes()
    assert len(pixels) == WIDTH * HEIGHT * 4
    return pixels


def midpoint(cli, root, project, fps):
    cue, = command(cli, root, "explain", project, "--frame", 2 * fps)["geometry_cues"]
    assert cue["type"] == "path_reveal" and cue["version"] == 1 and cue["path_id"] == "route"
    return cue


def render(cli, root, project, fps, name):
    target = root / (name + ".mkv")
    rendered = command(cli, root, "render", project, "--preset", "reference", "-o", target)
    assert rendered["frames"] == 8 * fps
    delivery = command(cli, root, "verify", project, target, "--target", "technical")
    assert delivery["video"]["decoded_frames"] == 8 * fps
    size = WIDTH * HEIGHT * 3
    start = 2 * fps * size
    return target, decoded(target)[start:start + size]


def check_render(cli, root, source):
    cue_start = "geometry_cues:\n"
    original = source.read_text()
    project = root / "sequence.yaml"
    project.write_text(original)
    result = command(cli, root, "validate", project, "--preset", "reference")["resolved"]
    assert result["output_frame_count"] == 192
    assert not command(cli, root, "explain", project, "--frame", "23")["geometry_cues"]
    assert not any(frame(cli, root, project, "1/2", "before"))
    opening = frame(cli, root, project, "1/1", "opening")
    assert pixel(opening, 32, 48) == MARKER and pixel(opening, 50, 48) == bytes(4)

    cue = midpoint(cli, root, project, 24)
    # Lengths are 48, 64 and 192. Half of 304 is 40 into the third segment.
    assert cue["progress"] == 0.5
    assert math.isclose(cue["endpoint"]["x"], 120) and cue["endpoint"]["y"] == 112
    middle = frame(cli, root, project, "2/1", "mid-24")
    assert pixel(middle, 50, 48) == pixel(middle, 80, 90) == pixel(middle, 110, 112) == STROKE
    assert pixel(middle, 120, 112) == MARKER and pixel(middle, 128, 112) == bytes(4)
    completed = frame(cli, root, project, "3/1", "complete")
    assert pixel(completed, 272, 112) == MARKER and pixel(completed, 120, 112) == STROKE
    assert frame(cli, root, project, "7/1", "held") == completed

    movie, rgb = render(cli, root, project, 24, "reveal-24")
    assert rgb == b"".join(middle[i:i + 3] for i in range(0, len(middle), 4))

    fast = root / "sequence-60.yaml"
    fast.write_text(original.replace("cadence:\n  num: 24", "cadence:\n  num: 60", 1))
    cue_bytes = [len(p.read_bytes().split(cue_start.encode(), 1)[1]) for p in (project, fast)]
    assert project.read_bytes().split(cue_start.encode(), 1)[1] == fast.read_bytes().split(cue_start.encode(), 1)[1]
    assert frame(cli, root, fast, "2/1", "mid-60") == middle
    assert midpoint(cli, root, fast, 60) == cue
    assert render(cli, root, fast, 60, "reveal-60")[1] == rgb
    between = frame(cli, root, project, "299/150", "between-24")
    assert between == frame(cli, root, fast, "299/150", "between-60")
    assert pixel(between, 124, 112) == MARKER and pixel(between, 125, 112) == bytes(4)
    print(f"Inline cue binding YAML bytes (excluding geometry_cues key): 24 fps={cue_bytes[0]}, 60 fps={cue_bytes[1]}")
    print(f"Complete sequence file bytes: 24 fps={project.stat().st_size}, 60 fps={fast.stat().st_size}")

    retimed = root / "slower.yaml"
    duration = "    duration:\n      num: 2"
    assert original.count(duration) == 1
    retimed.write_text(original.replace(duration, "    duration:\n      num: 4", 1))
    slower = midpoint(cli, root, retimed, 24)
    assert slower["sha256"] == cue["sha256"] and slower["progress"] == 0.25
    assert math.isclose(slower["endpoint"]["x"], 80) and math.isclose(slower["endpoint"]["y"], 76)
    assert pixel(frame(cli, root, retimed, "2/1", "slow"), 80, 76) == MARKER
    assert command(cli, root, "verify", retimed, movie, error=True)["ok"] is False

    # Start and duration add up to one second, but subtracting the start
    # from the half-second sample needs a wider denominator.
    precision = root / "wide-time.yaml"
    denominator = 9223372036854775783
    short_interval = (f"      num: 1\n      den: {denominator}\n"
                      f"    duration:\n      num: {denominator - 1}\n      den: {denominator}")
    precision.write_text(original.replace("      num: 1\n      den: 1\n    duration:\n      num: 2\n      den: 1",
                                          short_interval, 1))
    wide_cue, = command(cli, root, "explain", precision, "--frame", 12)["geometry_cues"]
    assert wide_cue["progress"] == 0.5 and wide_cue["endpoint"] == cue["endpoint"]
    assert frame(cli, root, precision, "1/2", "wide-time") == middle

    two = root / "cover.yaml"
    second = original.split(cue_start, 1)[1].replace("id: route-reveal", "id: cover", 1)
    second = second.replace("color: 4290861823", "color: 551608575", 1)
    two.write_text(original + second)
    assert pixel(frame(cli, root, two, "2/1", "ordered"), 120, 112) == bytes.fromhex("20e0e0ff")

    version = "    version: 1\n"
    assert original.count(version) == 1
    for label, bad in (
        ("missing-version", original.replace(version, "", 1)),
        ("unsupported-version", original.replace(version, "    version: 2\n", 1)),
        ("zero-duration", original.replace(duration, "    duration:\n      num: 0", 1)),
        ("empty-path", original.replace("            - L", "            - M")),
        ("overflow-duration", original.replace(duration, "    duration:\n      num: 8", 1)),
    ):
        path = root / (label + ".yaml")
        path.write_text(bad)
        error = command(cli, root, "validate", path, error=True)["error"]
        assert error["code"] == "invalid_geometry_cue"
        if label == "unsupported-version":
            assert error["message"] == "unsupported path reveal version"
    print("PASS distance-weighted reveal, shared marker endpoint, hold, time-only edit, binding order and FFV1 parity")


def check_play(cli, root, source):
    from test_play import await_title, capture_window, key, owned, playback_environment, x11, xlib

    project = root / "sequence.yaml"
    project.write_bytes(source.read_bytes())
    _, reference = render(cli, root, project, 24, "play-reference")
    with x11(root, os.environ.copy(), screen="800x600x24") as name:
        display = xlib["Display"](name)
        try:
            env = playback_environment(name, root / "audio.raw")
            args = [cli, "edit", "play", project, "--pause-at", "00:00:02"]
            with owned(args, root, env, "path-reveal-playthrough") as process:
                window = await_title(display, process, "Sequence 00:00:02.000", "Paused")
                played = capture_window(display, window, root / "played.png")
                key(display, window, ord("q"))
                assert process.wait(timeout=10) == 0

            args = [cli, "edit", "play", project, "--start", "00:00:07", "--pause-at", "00:00:07"]
            with owned(args, root, env, "path-reveal") as process:
                window = await_title(display, process, "Sequence 00:00:07.000", "Paused")
                key(display, window, 0xff51)
                await_title(display, process, "Sequence 00:00:02.000", "Paused")
                backward = capture_window(display, window, root / "backward.png")
                key(display, window, 0xff51)
                await_title(display, process, "Sequence 00:00:00.000", "Paused")
                for tick in range(1, 49):
                    key(display, window, 0xff53)
                    stamp = f"Sequence 00:00:{tick // 24:02d}.{tick * 1000 // 24 % 1000:03d}"
                    await_title(display, process, stamp, "Paused")
                forward = capture_window(display, window, root / "forward.png")
                for pixels, width, height in (played, backward, forward):
                    assert (width, height) == (WIDTH, HEIGHT + 40)
                    assert pixels[:WIDTH * HEIGHT * 3] == reference
                key(display, window, ord("q"))
                assert process.wait(timeout=10) == 0
        finally:
            display.x.XCloseDisplay(display.ptr)
    print("PASS freej edit play through 2 s and seek from both directions, entire canvas equals decoded reference render")


if __name__ == "__main__":
    cli, source = map(lambda value: Path(value).resolve(), sys.argv[1:3])
    with tempfile.TemporaryDirectory(prefix="freej-path-reveal-") as work:
        if "--play" in sys.argv[3:]:
            check_play(cli, Path(work), source)
        else:
            check_render(cli, Path(work), source)
