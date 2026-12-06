"""Observe the production review window, transport and device PCM on an isolated X display."""
from array import array
import ctypes as C
import os
from pathlib import Path
import runpy
import shutil
import subprocess
import sys
import tempfile
import time

sys.dont_write_bytecode = True
from keynote_fixture import create, REPO
from test_probe import run

sys.path.insert(0, str(REPO / "tests"))
from native_profile_services import owned, x11

xlib = runpy.run_path(str(REPO / "tests/native-profile-runtime.py"))


def bright_rows(display, window):
    geometry = xlib["WindowAttributes"]()
    assert display.x.XGetWindowAttributes(display.ptr, window, C.byref(geometry))
    image = display.x.XGetImage(display.ptr, window, 0, 0, geometry.width, geometry.height,
                                C.c_ulong(-1).value, 2)
    assert image
    try:
        height = geometry.height - 28  # Exclude the two-line transport footer.
        return [y / height for y in range(0, height, 3)
                if any(display.x.XGetPixel(image, x, y) & 0xffffff > 0x808080
                       for x in range(0, geometry.width, 3))]
    finally:
        display.x.XDestroyImage(image)


def key(display, window, symbol):
    server, ptr = display.x, C.c_void_p(display.ptr)
    server.XSetInputFocus(ptr, C.c_ulong(window), 1, 0)
    code = server.XKeysymToKeycode(ptr, C.c_ulong(symbol))
    xtest = C.CDLL("libXtst.so.6")
    for pressed in (1, 0):
        assert xtest.XTestFakeKeyEvent(ptr, code, pressed, C.c_ulong(0))
    server.XSync(ptr, 0)


def await_title(display, process, *parts, timeout=15):
    deadline = time.monotonic() + timeout
    title = ""
    while time.monotonic() < deadline and process.poll() is None:
        for win in display.windows():
            title = display.window_title(win)
            if all(part in title for part in parts):
                return win
        time.sleep(0.01)
    raise AssertionError(f"waiting for {parts}, last title {title!r}, exit {process.poll()}")


def exercise(cli, root):
    fixture = root / "keynote"
    create(fixture)
    with x11(root, os.environ.copy()) as name:
        display = xlib["Display"](name)
        try:
            for revision in ("opening", "revised"):
                project = fixture / (revision + ".json")
                pcm = root / (revision + ".raw")
                env = dict(os.environ, DISPLAY=name, SDL_VIDEO_DRIVER="x11", SDL_RENDER_DRIVER="software",
                           SDL_AUDIO_DRIVER="disk", SDL_AUDIO_DISK_OUTPUT_FILE=str(pcm),
                           SDL_AUDIO_CHANNELS="2", SDL_AUDIO_FORMAT="F32LE", SDL_AUDIO_FREQUENCY="48000")
                if revision == "opening":
                    for asset in (fixture / "keynote.mkv", fixture / "DejaVuSans.ttf", project):
                        with asset.open("rb") as f:
                            os.fsync(f.fileno())
                            os.posix_fadvise(f.fileno(), 0, 0, os.POSIX_FADV_DONTNEED)
                    if shutil.which("fincore"):
                        print("fixture resident bytes, total bytes:",
                              subprocess.check_output(["fincore", "-bnro", "RES,SIZE", fixture / "keynote.mkv"],
                                                      text=True).strip())
                launch = time.monotonic()
                command = [cli, "edit", "play", project, "--start", "00:00:03", "--pause-at", "00:00:13", "--timings"]
                with owned(command, root, env, revision) as p:
                    # SDL probes transient windows during initialization. Inspect only the review window.
                    deadline = time.monotonic() + 15
                    while "first_picture_ms=" not in (root / (revision+".log")).read_text():
                        assert p.poll() is None and time.monotonic() < deadline, (root / (revision+".log")).read_text()
                        time.sleep(0.005)
                    win = await_title(display, p, "Portrait", "Sequence 00:00:03", "No video clip")
                    rows = bright_rows(display, win)
                    assert rows, "opening title is missing"
                    if revision == "opening":
                        print(f"launch to observed title {(time.monotonic()-launch)*1000:.1f} ms")
                        assert max(rows) < 0.25, rows
                    else:
                        assert min(rows) > 0.75, rows
                    await_title(display, p, "Sequence 00:00:05", "Keynote source 01:36:02")
                    if revision == "opening":
                        cut_sample = pcm.stat().st_size // 8  # Stereo float device
                    assert bright_rows(display, win), "no footage after title"
                    if revision == "opening":
                        paused = "Sequence 00:00:13.000 | Keynote source 01:36:10.000 | Paused"
                        await_title(display, p, paused)
                        time.sleep(0.25)
                        assert paused in display.window_title(win)
                        sought = time.monotonic()
                        key(display, win, 0xff51)  # Left
                        await_title(display, p, "Sequence 00:00:08.000 | Keynote source 01:36:05.000 | Paused")
                        print(f"Left to observed timecode {(time.monotonic()-sought)*1000:.1f} ms")
                        key(display, win, 0xff53)  # Right
                        await_title(display, p, "Sequence 00:00:08.040", "Paused")
                        key(display, win, 0x20)
                        await_title(display, p, "Sequence 00:00:09")
                        key(display, win, 0x20)
                        await_title(display, p, "Sequence 00:00:09", "Paused")
                    key(display, win, ord("q"))
                    assert p.wait(timeout=5) == 0
                for line in (root / (revision + ".log")).read_text().splitlines():
                    if line.startswith(("first_picture_ms=", "backward_seek_ms=", "Portrait |")):
                        print(line)
        finally:
            display.x.XCloseDisplay(display.ptr)

    # Compare speaker onset and a distinctive stretch of speech against the original PCM.
    original = run(["ffmpeg", "-v", "error", "-i", REPO / "doc/editor-demo/interview.mov",
                    "-map", "0:a", "-t", "8", "-f", "f32le", "-"]).stdout
    reference = array("f", original)
    assert "format=F32LE channels=2 freq=48000" in (root / "opening.log").read_text()
    recorded = array("f", (root / "opening.raw").read_bytes())[::2]
    onset = next(i for i, v in enumerate(reference) if abs(v) > 0.05)
    heard = next(i for i, v in enumerate(recorded) if abs(v) > 0.05)
    # Compare against the actual window transition, within polling and device-buffer granularity.
    assert abs(heard-cut_sample-onset) < 48000*0.12, (heard, cut_sample, onset)
    assert reference[onset:] == recorded[heard:heard+len(reference)-onset], "speech was interrupted or altered"
    print(f"speech PCM matches, onset {(heard-cut_sample)/48000:.3f}s after picture cut "
          f"(source {onset/48000:.3f}s)")


if __name__ == "__main__":
    with tempfile.TemporaryDirectory() as work:
        exercise(Path(sys.argv[1]).resolve(), Path(work))
