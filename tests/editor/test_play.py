"""Observe the production review window, transport and device PCM on an isolated X display."""
from array import array
import argparse
import copy
from contextlib import ExitStack
import ctypes as C
import fcntl
import json
import os
import re
from pathlib import Path
import runpy
import shutil
import subprocess
import sys
import tempfile
import time
import wave

sys.dont_write_bytecode = True
from keynote_fixture import create, REPO
from test_probe import run

sys.path.insert(0, str(REPO / "tests"))
from native_profile_services import owned, x11

xlib = runpy.run_path(str(REPO / "tests/native-profile-runtime.py"))
FOOTER = 40


def bright_rows(display, window):
    geometry = xlib["WindowAttributes"]()
    assert display.x.XGetWindowAttributes(display.ptr, window, C.byref(geometry))
    image = display.x.XGetImage(display.ptr, window, 0, 0, geometry.width, geometry.height,
                                C.c_ulong(-1).value, 2)
    assert image
    try:
        height = geometry.height - FOOTER
        return [y / height for y in range(0, height, 3)
                if any(display.x.XGetPixel(image, x, y) & 0xffffff > 0x808080
                       for x in range(0, geometry.width, 3))]
    finally:
        display.x.XDestroyImage(image)


def key(display, window, symbol):
    server, ptr = display.x, C.c_void_p(display.ptr)
    code = server.XKeysymToKeycode(ptr, C.c_ulong(symbol))
    assert code, f"keysym {symbol:#x} is absent from the X11 keymap"
    keycode(display, window, code)


def keycode(display, window, code):
    server, ptr = display.x, C.c_void_p(display.ptr)
    server.XSetInputFocus(ptr, C.c_ulong(window), 1, 0)
    xtest = C.CDLL("libXtst.so.6")
    for pressed in (1, 0):
        assert xtest.XTestFakeKeyEvent(ptr, code, pressed, C.c_ulong(0))
    server.XSync(ptr, 0)


def await_title(display, process, *parts, timeout=15, exact=False):
    deadline = time.monotonic() + timeout
    title = ""
    while time.monotonic() < deadline and process.poll() is None:
        # SDL can destroy a transient window between XQueryTree and the next
        # attribute or title query. Read one consistent snapshot, then release
        # the server before waiting for the player to update its title.
        ptr = C.c_void_p(display.ptr)
        display.x.XGrabServer(ptr)
        try:
            for win in display.windows():
                title = display.window_title(win)
                matches = title == parts[0] if exact else all(part in title for part in parts)
                if matches:
                    return win
        finally:
            display.x.XUngrabServer(ptr)
            display.x.XFlush(ptr)
        time.sleep(0.01)
    raise AssertionError(f"waiting for {parts}, last title {title!r}, exit {process.poll()}")


def playback_environment(name, pcm):
    return dict(os.environ, DISPLAY=name, SDL_VIDEO_DRIVER="x11", SDL_RENDER_DRIVER="software",
                SDL_AUDIO_DRIVER="disk", SDL_AUDIO_DISK_OUTPUT_FILE=str(pcm),
                SDL_AUDIO_CHANNELS="2", SDL_AUDIO_FORMAT="F32LE", SDL_AUDIO_FREQUENCY="48000")


def await_first_picture(root, revision, process):
    log = root / (revision+".log")
    deadline = time.monotonic() + 15
    while "first_picture_ms=" not in log.read_text():
        assert process.poll() is None and time.monotonic() < deadline, log.read_text()
        time.sleep(0.005)


def source_speech():
    return array("f", run(["ffmpeg", "-v", "error", "-i", REPO / "doc/editor-demo/interview.mov",
                           "-map", "0:a", "-t", "8", "-f", "f32le", "-"]).stdout)


def recorded_speech(root, revision):
    log = (root / f"{revision}.log").read_text()
    assert log.count("format=F32LE channels=2 freq=48000") == 1
    samples = array("f", (root / f"{revision}.raw").read_bytes())
    assert samples[::2] == samples[1::2]
    return samples[::2]


def compare_speech(root, revision, cut_sample):
    reference = source_speech()
    recorded = recorded_speech(root, revision)
    onset = next(i for i, v in enumerate(reference) if abs(v) > 0.05)
    heard = next(i for i, v in enumerate(recorded) if abs(v) > 0.05)
    # Compare against the actual window transition, within polling and device-buffer granularity.
    assert abs(heard-cut_sample-onset) < 48000*0.12, (heard, cut_sample, onset)
    assert reference[onset:] == recorded[heard:heard+len(reference)-onset], "speech was interrupted or altered"
    print(f"speech PCM matches, onset {(heard-cut_sample)/48000:.3f}s after picture cut "
          f"(source {onset/48000:.3f}s)")


def exercise(cli, root):
    fixture = root / "keynote"
    create(fixture)
    with x11(root, os.environ.copy()) as name:
        display = xlib["Display"](name)
        try:
            for revision in ("opening", "revised"):
                project = fixture / (revision + ".json")
                pcm = root / (revision + ".raw")
                env = playback_environment(name, pcm)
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
                command = [cli, "edit", "preview", project, "--screen", "--start", "00:00:03", "--pause-at", "00:00:13", "--timings"]
                with owned(command, root, env, revision) as p:
                    # SDL probes transient windows during initialization. Inspect only the review window.
                    await_first_picture(root, revision, p)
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
                    assert "encoder" not in line.lower(), line
                    if line.startswith(("first_picture_ms=", "backward_seek_ms=", "Portrait |")):
                        print(line)
        finally:
            display.x.XCloseDisplay(display.ptr)

    compare_speech(root, "opening", cut_sample)
    assert not list(root.glob("*.mkv")) and not list(root.glob("*.ogg"))
    exercise_screen_show(cli, root)
    exercise_geometry_cue(cli, root / "cue-display")
    from screen_proposal_fixture import exercise as exercise_proposal
    exercise_proposal(cli,root/'proposal')


def exercise_screen_show(cli, root):
    rehearsal = root / "rehearsal"
    rehearsal.mkdir()
    fingerprint = REPO / ".agents/skills/freej-edit/scripts/fingerprint-show.js"
    show = rehearsal / "fingerprint-live.js"
    show.write_text(fingerprint.read_text().replace("const live = false;", "const live = true;"))
    with x11(rehearsal, os.environ.copy()) as name:
        display = xlib["Display"](name)
        try:
            env = dict(os.environ, DISPLAY=name, SDL_VIDEO_DRIVER="x11", SDL_RENDER_DRIVER="software",
                       HOME=str(rehearsal))
            with owned([cli, "edit", "preview", "--show", show, "--screen"], rehearsal, env, "show") as p:
                win = await_title(display, p, "freej ")
                deadline = time.monotonic() + 10
                while not display.contains_image(0xe8dbc4):
                    assert p.poll() is None and time.monotonic() < deadline
                    time.sleep(0.01)
                key(display, win, 0xff57)  # End reveals all ridges.
                deadline = time.monotonic() + 5
                while not display.contains_image(0x182b31):
                    assert p.poll() is None and time.monotonic() < deadline
                    time.sleep(0.01)
                capture_window(display, win, rehearsal / "fingerprint.png")
                key(display, win, 0xff1b)  # Script's Esc controller ends rehearsal.
                assert p.wait(timeout=5) == 1  # Documented startup-script quit status.
            log = (rehearsal / "show.log").read_text()
            assert "Fingerprint keys:" in log and "encoder" not in log.lower(), log
            assert not list(rehearsal.glob("*.ogg")) and not list(rehearsal.glob("*.mkv"))
        finally:
            display.x.XCloseDisplay(display.ptr)
    print("PASS screen rehearsal displays fingerprint ink and retains live keyboard controls without an encoder")


def capture_window(display, window, path):
    geometry = xlib["WindowAttributes"]()
    assert display.x.XGetWindowAttributes(display.ptr, window, C.byref(geometry))
    w, h = geometry.width, geometry.height
    image = display.x.XGetImage(display.ptr, window, 0, 0, w, h, C.c_ulong(-1).value, 2)
    assert image
    rgb = bytearray()
    try:
        for y in range(h):
            for x in range(w):
                pix = display.x.XGetPixel(image, x, y)
                rgb.extend(((pix >> 16) & 255, (pix >> 8) & 255, pix & 255))
    finally:
        display.x.XDestroyImage(image)
    ppm = path.with_suffix(".ppm")
    ppm.write_bytes(f"P6\n{w} {h}\n255\n".encode() + rgb)
    run(["ffmpeg", "-v", "error", "-i", ppm, "-threads", "1", path])
    ppm.unlink()
    return rgb, w, h


def rgb_pixel(rgb, width, x, y):
    at = (y*width+x)*3
    return tuple(rgb[at:at+3])


def footer_line(capture, row):
    rgb, w, h = capture
    y = h-FOOTER+3+row*12
    return rgb[y*w*3:(y+8)*w*3]


def check_footer(capture, has_source):
    for row in range(3):
        assert b"\xff\xff\xff" in footer_line(capture, row), row
    _, w, _ = capture
    # The source value starts at glyph ten. Each SDL debug glyph is 8 px wide.
    line = footer_line(capture, 2)
    white = [x for x in range(77,w) if any(rgb_pixel(line,w,x,y)==(255,255,255) for y in range(8))]
    assert white and ((max(white) >= 160) if has_source else (max(white) < 93))


def check_stage(rgb, width, native_at):
    for x, y, color in [(20, 642, (166,55,50)), (1059, 642, (52,120,91)),
                        (20, 1205, (44,99,139)), (1059, 1205, (188,125,33)),
                        (500, 619, (23,37,50)), (500, 1228, (23,37,50)),
                        (540, 1450, (23,37,50))]:
        px, py = native_at(x, y)
        actual = rgb_pixel(rgb, width, px, py)
        assert actual == color, (x, y, px, py, actual, color)


def check_landscape(rgb, width, native_at):
    for x, y, color in [(20,20,(166,55,50)), (1899,20,(52,120,91)),
                        (20,1059,(44,99,139)), (1899,1059,(188,125,33))]:
        px, py = native_at(x, y)
        assert rgb_pixel(rgb, width, px, py) == color


def edit_json(cli, *args):
    result = subprocess.run([cli, "edit", *map(str,args), "--json"], env=os.environ,
                            capture_output=True, check=True, timeout=30)
    return json.loads(result.stdout)


def exercise_portrait(cli, root):
    fixture = root / "keynote"
    create(fixture, portrait=True)
    project = fixture / "portrait.json"
    assets = sorted(p for p in fixture.rglob("*") if p.is_file())
    for asset in assets:
        with asset.open("rb") as f:
            os.fsync(f.fileno())
            os.posix_fadvise(f.fileno(), 0, 0, os.POSIX_FADV_DONTNEED)
    print(f"portrait fixture bytes: {sum(p.stat().st_size for p in assets)}")
    if shutil.which("fincore"):
        print("portrait media resident/bytes at launch:",
              run(["fincore", "-bnro", "RES,SIZE,FILE", fixture / "keynote.mkv",
                   fixture / "slide.mkv"]).stdout.decode().strip())
    else:
        print("portrait cache unmeasured after advising release")

    with x11(root, os.environ.copy()) as name:
        display = xlib["Display"](name)
        try:
            revision = "portrait"
            pcm = root / (revision + ".raw")
            env = playback_environment(name, pcm)
            env["PATH"] = "/no-runtime-tools"
            command = [cli, "edit", "play", project, "--start", "00:00:03", "--pause-at", "00:00:13", "--timings"]
            launch = time.monotonic()
            with owned(command, root, env, revision) as p:
                await_first_picture(root, revision, p)
                win = await_title(display, p, "Portrait | Sequence 00:00:03", "No video clip")
                print(f"portrait launch to observed title {(time.monotonic()-launch)*1000:.1f} ms")
                assert max(bright_rows(display, win)) < 0.25
                title = capture_window(display, win, root / "window-title.png")
                check_footer(title, False)
                await_title(display, p, "Sequence 00:00:05", "Slide source 01:36:02")
                cut_sample = pcm.stat().st_size // 8
                paused = "Sequence 00:00:13.000 | Slide source 01:36:10.000 | Paused"
                await_title(display, p, paused, timeout=25)
                time.sleep(0.2)
                assert paused in display.window_title(win)
                footage = capture_window(display, win, root / "window-footage.png")
                rgba, width, height = footage
                assert 190 <= width < 640 and height < 480
                check_footer(footage, True)
                # The paused footer adds a note action beside the project name.
                title_line, paused_line = footer_line(title, 0), footer_line(footage, 0)
                title_width = title[1]
                for row in range(8):
                    assert (title_line[row*title_width*3:(row*title_width+80)*3]
                            == paused_line[row*width*3:(row*width+80)*3])
                assert footer_line(title, 2) != footer_line(footage, 2)
                scale = min(width/1080, (height-FOOTER)/1920)
                # Sample the interior near each window feature. The separate
                # native oracle below checks the artwork at its exact edges.
                def at_window(x, y):
                    y = {619: 605, 1228: 1242}.get(y, y)
                    return (int((width-1080*scale)/2+(x+0.5)*scale),
                            int((height-FOOTER-1920*scale)/2+(y+0.5)*scale))
                check_stage(rgba, width, at_window)
                seek = time.monotonic()
                key(display, win, 0xff51)
                await_title(display, p, "Sequence 00:00:08.000 | Slide source 01:36:05.000 | Paused")
                print(f"portrait Left to observed frame {(time.monotonic()-seek)*1000:.1f} ms")
                sought = capture_window(display, win, root / "window-sought.png")
                assert footer_line(sought, 1) != footer_line(footage, 1)
                assert footer_line(sought, 2) != footer_line(footage, 2)
                key(display, win, ord("q"))
                assert p.wait(timeout=5) == 0

            revision = "portrait-revised"
            env["SDL_AUDIO_DISK_OUTPUT_FILE"] = str(root / (revision + ".raw"))
            command[3] = fixture / (revision + ".json")
            with owned(command, root, env, revision) as p:
                await_first_picture(root, revision, p)
                win = await_title(display, p, "Portrait | Sequence 00:00:03", "No video clip")
                assert min(bright_rows(display, win)) > 0.75
                revised = capture_window(display, win, root / "window-revised-title.png")
                check_footer(revised, False)
                key(display, win, ord("q"))
                assert p.wait(timeout=5) == 0
        finally:
            display.x.XCloseDisplay(display.ptr)
    for revision in ("portrait", "portrait-revised"):
        for line in (root / f"{revision}.log").read_text().splitlines():
            if line.startswith(("first_picture_ms=", "backward_seek_ms=", "Portrait |")):
                print(line)
    compare_speech(root, "portrait", cut_sample)

    native = root / "native-cut"
    report = edit_json(cli, "preview", project, "--around", "Slide", "--context-frames", 1, "-o", native)
    assert [frame["frame"] for frame in report["frames"]] == [124, 125]
    assert report["frames"][0]["explain"]["video"] == []
    assert report["frames"][1]["explain"]["video"][0]["destination"] == {
        "box": "stage", "x": 0, "y": 620, "width": 1080, "height": 608}
    for n, source_time in ((125, 5762), (200, 5765), (325, 5770)):
        trace = edit_json(cli, "explain", project, "--frame", n)
        assert trace["video"][0]["source_time"] == {"num": source_time, "den": 1}
        (root / f"native-explain-{n}.json").write_text(json.dumps(trace, indent=2) + "\n")
    for n in (124, 125):
        pixels = run(["ffmpeg", "-v", "error", "-i", native / f"frame-{n}.bmp",
                      "-pix_fmt", "rgb24", "-threads", "1", "-f", "rawvideo", "-"]).stdout
        assert len(pixels) == 1080*1920*3
        if n == 124:
            assert b"\xff\xff\xff" in pixels[:480*1080*3] and not any(pixels[480*1080*3:])
        else:
            check_stage(pixels, 1080, lambda x, y: (x, y))
    print("PASS portrait window title, framed slide, footer, seek, revision, speech PCM and native cut")


LAYOUT_FOOTER = 72


def check_layout_footer(capture, focused, has_source=True, desktop=(640,480)):
    rgb, width, height = capture
    top = height - LAYOUT_FOOTER
    assert (460 <= width < desktop[0]) and height < desktop[1], (width, height)
    assert rgb_pixel(rgb, width, 0, top) == (21,31,43)
    white = (242,246,251)
    for y, high in ((top+9, 12), (top+31, 10), (top+50, 10)):
        text_pixels = [x for x in range(12, width-210)
                       if any(rgb_pixel(rgb, width, x, row) == white for row in range(y, y+high))]
        assert text_pixels, (width, height, y)
        if y == top+50:
            assert (max(text_pixels) >= 205) == has_source
    button_x = width-206
    assert any(rgb_pixel(rgb, width, x, y) == white
               for x in range(button_x+10, width-12) for y in range(top+31, top+41))
    expected = (139,217,207) if focused else (21,31,43)
    assert rgb_pixel(rgb, width, button_x-3, top+20) == expected


def await_layout_focus(display, window):
    await_footer_focus(display, window, 209, 20)


def await_footer_focus(display, window, right, y):
    geometry = xlib["WindowAttributes"]()
    assert display.x.XGetWindowAttributes(display.ptr, window, C.byref(geometry))
    deadline = time.monotonic()+3
    while time.monotonic()<deadline:
        image = display.x.XGetImage(display.ptr, window, geometry.width-right, geometry.height-LAYOUT_FOOTER+y,
                                    1, 1, C.c_ulong(-1).value, 2)
        assert image
        try:
            if display.x.XGetPixel(image, 0, 0) & 0xffffff == 0x8bd9cf:
                return
        finally:
            display.x.XDestroyImage(image)
        time.sleep(0.01)
    raise AssertionError(f"review control did not show keyboard focus at right={right}, y={y}")


def check_window_picture(capture, layout, extra_footer=0):
    rgb, width, height = capture
    native_width, native_height = (1080,1920) if layout == "Portrait" else (1920,1080)
    area = height-LAYOUT_FOOTER-extra_footer
    scale = min(width/native_width, area/native_height)

    def at_window(x, y):
        y = {619: 605, 1228: 1242}.get(y,y) if layout == "Portrait" else y
        return (int((width-native_width*scale)/2+(x+0.5)*scale),
                int((area-native_height*scale)/2+(y+0.5)*scale))

    oracle = check_stage if layout == "Portrait" else check_landscape
    oracle(rgb, width, at_window)
    if layout == "Portrait":
        assert rgb_pixel(rgb,width,10,area//2) == (0,0,0)


def check_window_caption(capture, extra_footer=0):
    rgb, width, height = capture
    picture_height = height-LAYOUT_FOOTER-extra_footer
    scale = min(width/1080, picture_height/1920)
    top = (picture_height-1920*scale)/2
    left = (width-1080*scale)/2
    # White glyphs stand apart from the blue-gray plate and its pale rules.
    rows = {y for y in range(int(top+1450*scale), int(top+1824*scale))
            if any(min(rgb_pixel(rgb,width,x,y))>226
                   for x in range(int(left+64*scale), int(left+1016*scale)))}
    assert len(rows)>12 and max(rows)-min(rows)>22, rows


def native_caption_frame(cli, fixture, root, saved, layout, offset):
    # Split the slide at the inspection tick so preview emits native BMPs at
    # that exact cut. Source time, placement, style and SRT bytes stay fixed.
    doc = json.loads(saved)
    before = doc["clips"][0]
    after = dict(copy.deepcopy(before), id="Probe", at={"num":325+offset,"den":25})
    cut = {"num":5770*25+offset,"den":25}
    before["range"]["end"] = after["range"]["start"] = cut
    doc["clips"].insert(1, after)
    placement = doc["layouts"][1]["clip_placements"]
    placement.append(dict(placement[0], clip="Probe"))
    variant = fixture / f"native-{layout.lower()}-caption-{offset}.json"
    variant.write_text(json.dumps(doc))
    target = root / variant.stem
    report = edit_json(cli,"preview",variant,"--layout",layout,"--around","Probe","--context-frames",1,"-o",target)
    assert [frame["frame"] for frame in report["frames"]] == [324+offset,325+offset]
    def decoded(frame):
        return run(["ffmpeg","-v","error","-i",target/f"frame-{frame}.bmp","-pix_fmt","rgb24",
                    "-threads","1","-f","rawvideo","-"]).stdout
    return decoded(324+offset), decoded(325+offset)


def ink_bounds(before, after, width, left, top, right, bottom):
    min_x,min_y,max_x,max_y = right,bottom,left,top
    for y in range(top,bottom):
        start = (y*width+left)*3
        end = (y*width+right)*3
        if before[start:end] == after[start:end]:
            continue
        for i in range(start,end,3):
            if before[i:i+3] != after[i:i+3]:
                x = (i-start)//3+left
                min_x,min_y = min(min_x,x),min(min_y,y)
                max_x,max_y = max(max_x,x+1),max(max_y,y+1)
    return {"x":min_x,"y":min_y,"width":max_x-min_x,"height":max_y-min_y} if min_x<max_x else None


def exercise_layouts(cli, root):
    fixture = root / "keynote"
    create(fixture, portrait=True)
    project = fixture / "subtitle-layouts.json"
    saved = project.read_bytes()
    srt = fixture / "keynote.srt"
    original_srt = srt.read_bytes()
    # Recover the timeline origin from an independent speech landmark. A
    # fixed-device leading or trailing buffer must not hide a missing sample.
    reference = source_speech()
    onset = next(i for i, value in enumerate(reference) if abs(value)>0.05)
    expected = array("f", [0])*96000 + reference
    pcm = {}
    with x11(root, os.environ.copy()) as name:
        display = xlib["Display"](name)
        try:
            for case in ("uninterrupted", "switched"):
                env = playback_environment(name, root / f"{case}.raw")
                env["PATH"] = "/no-runtime-tools"
                command = [cli, "edit", "play", project, "--start", "00:00:03", "--pause-at", "00:00:13", "--timings"]
                if case == "switched":
                    command += ["--layout", "Landscape"]
                with owned(command, root, env, case) as process:
                    await_first_picture(root, case, process)
                    window = await_title(display, process, "Landscape | Sequence 00:00:03", "No video clip")
                    if case == "switched":
                        initial = capture_window(display, window, root / "window-opening-landscape.png")
                        check_layout_footer(initial, focused=False, has_source=False)
                        await_title(display, process, "Landscape | Sequence 00:00:05.4", "Slide source 01:36:02.")
                        key(display, window, ord("l"))
                        assert await_title(display, process, "Portrait | Sequence 00:00:05.", "Slide source 01:36:02.") == window
                        playing = capture_window(display, window, root / "window-playing-portrait.png")
                        check_window_picture(playing, "Portrait")
                        assert "Paused" not in display.window_title(window)
                    layout = "Portrait" if case == "switched" else "Landscape"
                    paused = "Sequence 00:00:13.000 | Slide source 01:36:10.000 | Paused"
                    assert await_title(display, process, f"{layout} |", paused, timeout=25) == window
                    if case == "switched":
                        key(display, window, 0xff09)  # Tab focuses Switch layout.
                        await_layout_focus(display, window)
                        focused = capture_window(display, window, root / "window-paused-portrait.png")
                        check_layout_footer(focused, focused=True)
                        check_window_picture(focused, "Portrait")
                        check_window_caption(focused)
                        for selected in ("Landscape", "Portrait"):
                            key(display, window, 0xff0d)  # Enter activates the focused control.
                            assert await_title(display, process, f"{selected} |", paused) == window
                            shot = capture_window(display, window, root / f"window-switched-{selected.lower()}.png")
                            check_layout_footer(shot, focused=True)
                            check_window_picture(shot, selected)
                            if selected == "Portrait":
                                check_window_caption(shot)
                        assert display.window_title(window).endswith(paused)
                    key(display, window, ord("q"))
                    assert process.wait(timeout=5) == 0
                recorded = recorded_speech(root, case)
                heard = next(i for i, value in enumerate(recorded) if abs(value)>0.05)
                offset = heard - onset - 96000
                assert offset >= 0 and not any(recorded[:offset]), (case, offset)
                pcm[case] = recorded[offset:offset+len(expected)]
                assert pcm[case] == expected, (case, len(pcm[case]), len(expected))
                assert not any(recorded[offset+len(expected):]), "device played past the pause"
                (root / f"{case}-timeline.raw").write_bytes(pcm[case].tobytes())
            launch = [cli, "edit", "play", project, "--layout", "Portrait", "--start", "00:00:13", "--pause-at", "00:00:13"]
            env = playback_environment(name, root / "launch-portrait.raw")
            with owned(launch, root, env, "launch-portrait") as process:
                window = await_title(display, process, "Portrait | Sequence 00:00:13.000", "Slide source 01:36:10.000 | Paused")
                key(display, window, 0xff51)
                assert await_title(display, process, "Portrait | Sequence 00:00:08.000",
                                   "Slide source 01:36:05.000 | Paused") == window
                key(display, window, 0xff53)
                assert await_title(display, process, "Portrait | Sequence 00:00:08.040", "Paused") == window
                key(display, window, 0x20)
                assert await_title(display, process, "Portrait | Sequence 00:00:09.") == window
                key(display, window, ord("q"))
                assert process.wait(timeout=5) == 0
        finally:
            display.x.XCloseDisplay(display.ptr)
    assert pcm["switched"] == pcm["uninterrupted"] and project.read_bytes() == saved
    invalid = subprocess.run([cli, "edit", "play", project, "--layout", "Missing"], capture_output=True, timeout=10)
    assert invalid.returncode == 2 and b"/layout" in invalid.stderr + invalid.stdout

    source_cues = {}
    for layout in ("Landscape", "Portrait"):
        variant = project
        target = root / f"native-{layout.lower()}"
        report = edit_json(cli, "preview", variant, "--layout", layout, "--around", "Slide", "--context-frames", 1, "-o", target)
        assert [f["frame"] for f in report["frames"]] == [124, 125]
        trace = edit_json(cli, "explain", variant, "--layout", layout, "--frame", 325)
        assert trace["layout"] == layout and trace["video"][0]["source_time"] == {"num": 5770, "den": 1}
        (root / f"native-{layout.lower()}-paused.json").write_text(json.dumps(trace, indent=2)+"\n")
        pic = target / "frame-125.bmp"
        dimensions = json.loads(run(["ffprobe", "-v", "error", "-show_entries", "stream=width,height",
                                    "-of", "json", pic]).stdout)["streams"][0]
        width, height = (1080,1920) if layout == "Portrait" else (1920,1080)
        assert report["view"] == trace["view"] == {"id":layout,"width":width,"height":height}
        assert dimensions == {"width": width, "height": height}
        pixels = run(["ffmpeg", "-v", "error", "-i", pic, "-pix_fmt", "rgb24", "-threads", "1",
                      "-f", "rawvideo", "-"]).stdout
        oracle = check_stage if layout == "Portrait" else check_landscape
        oracle(pixels, width, lambda x, y: (x, y))
        assert not edit_json(cli,"explain",variant,"--layout",layout,"--frame",324)["subtitles"]
        cue, = trace["subtitles"]
        assert cue["visible"] == (layout == "Portrait") and cue["cue"]["id"] == "srt-1"
        source_cues[layout] = {key: cue[key] for key in ("attachment","clip","source","cue","begin","end")}
        empty, caption = native_caption_frame(cli,fixture,root,saved,layout,0)
        assert len(empty) == len(caption) == width*height*3
        if layout == "Landscape":
            assert empty == caption and cue["painted_bounds"] is None
            continue
        assert cue["box"]["box"] == "caption-region"
        changed = ink_bounds(empty,caption,width,0,0,width,height)
        assert changed == cue["painted_bounds"], (changed,cue)
        assert 64 <= changed["x"] and changed["x"]+changed["width"] <= 1016
        assert 1450 <= changed["y"] and changed["y"]+changed["height"] <= 1824
        assert changed["height"] > 100, changed  # Multiple lines of 54 px type.
        _, overlap = native_caption_frame(cli,fixture,root,saved,layout,10)
        shared = edit_json(cli,"explain",variant,"--layout",layout,"--frame",335)["subtitles"]
        assert [entry["cue"]["id"] for entry in shared] == ["srt-1","srt-2"]
        a,b = [entry["painted_bounds"] for entry in shared]
        assert a == changed and a["y"]+a["height"] < b["y"]
        assert 64 <= b["x"] and b["x"]+b["width"] <= 1016 and b["y"]+b["height"] <= 1824
        assert ink_bounds(caption,overlap,width,0,0,width,height) == b
        (root/"native-portrait-caption-ink.json").write_text(json.dumps({"single":changed,"overlap":[a,b]},indent=2)+"\n")
    assert source_cues["Landscape"] == source_cues["Portrait"] and srt.read_bytes() == original_srt
    assert project.read_bytes() == saved
    print("PASS source subtitles in paired Xvfb windows, native safe-area ink, overlap and hidden Landscape")
    print("PASS shared-layout launch, live and paused switch in one Xvfb window, focus, native pixels and exact 480000-sample PCM")
    exercise_reload(cli, root / "reload", fixture)


def exercise_reload(cli, root, fixture):
    root.mkdir()
    original = json.loads((fixture / "subtitle-layouts.json").read_bytes())
    q = lambda n: {"num": n, "den": 1}
    project = fixture / "reload.json"
    tone = fixture / "reload.wav"

    def save(document):
        pending = project.with_suffix(".pending")
        pending.write_text(json.dumps(document))
        pending.replace(project)

    def audio(value):
        pending = tone.with_suffix(".pending")
        with wave.open(str(pending), "wb") as stream:
            stream.setparams((1, 2, 48000, 0, "NONE", "not compressed"))
            stream.writeframes(array("h", [value] * (48000 * 16)).tobytes())
        pending.replace(tone)

    def white_picture(shot):
        rgb, width, height = shot
        return {i for i in range(0, width * (height-LAYOUT_FOOTER-40) * 3, 3)
                if rgb[i:i+3] == b"\xff\xff\xff"}

    observations = []
    for desktop in ("1280x900x24", "800x600x24"):
        screen_root = root / desktop
        screen_root.mkdir()
        with x11(screen_root, os.environ.copy(), screen=desktop) as name:
            display = xlib["Display"](name)
            try:
                for layout in ("Landscape", "Portrait"):
                    for running in (False, True):
                        case = f"{layout}-{'playing' if running else 'paused'}"
                        audio(8192)
                        document = copy.deepcopy(original)
                        document["titles"][0]["text"] = "BEFORE"
                        document["assets"].append({"id": "reload-tone", "path": tone.name})
                        sound = next(clip for clip in document["clips"] if clip["track"] == "sound")
                        sound.update(asset="reload-tone", stream=0, at=q(0), range={"unit":"time","start":q(0),"end":q(16)}, fade_in=q(0), fade_out=q(0))
                        save(document)
                        pcm = screen_root / f"{case}.raw"
                        env = playback_environment(name, pcm)
                        command = [cli, "edit", "preview", project, "--screen", "--layout", layout,
                                   "--start", "00:00:01", "--pause-at", "00:00:01"]
                        with owned(command, screen_root, env, case) as process:
                            window = await_title(display, process, layout, "Sequence 00:00:01.000", "Paused")
                            before = capture_window(display, window, screen_root / f"{case}-before.png")
                            if running:
                                key(display, window, 0x20)
                                time.sleep(0.20)
                            audio(-4096)  # Replace a local input, not just its JSON reference.
                            revised = copy.deepcopy(document)
                            revised["revision"] = document["revision"] + 1
                            revision = revised["revision"]
                            revised["titles"][0]["text"] = "AFTER RELOAD"
                            next(clip for clip in revised["clips"] if clip["track"] == "sound")["range"]["start"] = q(1)
                            save(revised)
                            position = lambda label: float(re.search(r"Sequence 00:00:(\d+\.\d+)", label)[1])
                            prior_position = position(display.window_title(window))
                            if desktop.startswith("1280") and layout == "Landscape" and not running:
                                for right, y in ((209,20),(126,55),(172,2),(204,55)):
                                    key(display, window, 0xff09)
                                    await_footer_focus(display, window, right, y)
                                key(display, window, 0xff0d)
                            else:
                                key(display, window, ord("r"))
                            assert await_title(display, process, layout, f"Reloaded revision {revision}") == window
                            label = display.window_title(window)
                            assert ("Paused" not in label) == running, label
                            assert abs(position(label)-prior_position) <= 0.12, (prior_position,label)
                            if not running:
                                assert "Sequence 00:00:01.000" in label, label
                            after = capture_window(display, window, screen_root / f"{case}-after.png")
                            assert white_picture(before) != white_picture(after), "reloaded title ink did not change"
                            if running:
                                time.sleep(0.15)
                                key(display, window, 0x20)
                                await_title(display, process, "Paused")
                            else:
                                key(display, window, 0x20)
                                time.sleep(0.20)
                                key(display, window, 0x20)
                                await_title(display, process, "Paused")
                            paused = display.window_title(window).split(" | Reloaded")[0]
                            # Notes and approvals bind to the newly loaded document and inputs.
                            if desktop.startswith("1280") and layout == "Landscape" and not running:
                                key(display, window, ord("n"))
                                await_title(display, process, "Add note")
                                for char in "reload": key(display, window, ord(char))
                                key(display, window, 0xff0d)
                                await_title(display, process, "Saved note-1")
                                note = edit_json(cli, "note", project, "--id", "note-1")["note"]
                                assert note["position"]["revision"]["number"] == revision
                                key(display, window, ord("a"))
                                await_title(display, process, f"Revision {revision}", "Confirm approval")
                                key(display, window, 0xff0d)
                                await_title(display, process, "Approved Landscape")
                                status = edit_json(cli, "review-status", project)
                                assert next(row for row in status["layouts"] if row["layout"] == layout)["status"] == "approved"
                                (screen_root / "loaded-review-identity.json").write_text(json.dumps(status, indent=2))
                            project.write_text("{malformed")
                            if running: key(display, window, 0x20)
                            key(display, window, ord("r"))
                            await_title(display, process, "Reload failed", f"Loaded revision {revision}")
                            if not running:
                                assert display.window_title(window).startswith(paused), display.window_title(window)
                            failed = capture_window(display, window, screen_root / f"{case}-failed.png")
                            assert white_picture(failed) == white_picture(after)
                            cut = pcm.stat().st_size
                            if not running: key(display, window, 0x20)
                            time.sleep(0.20)
                            key(display, window, 0x20)
                            await_title(display, process, "Paused", "Reload failed")
                            samples = array("f", pcm.read_bytes()[cut:])
                            assert any(value == -0.125 for value in samples), "failed reload lost previous master mix"
                            assert not any(value > 0 for value in samples), "old mix returned after failed reload"
                            missing = copy.deepcopy(revised)
                            missing["layouts"] = [entry for entry in missing["layouts"] if entry["id"] != layout]
                            missing["default_layout"] = missing["layouts"][0]["id"]
                            save(missing)
                            key(display, window, ord("r"))
                            await_title(display, process, f"layout {layout} is missing", f"Loaded revision {revision}")
                            if desktop.startswith("1280") and layout == "Landscape" and not running:
                                unavailable = copy.deepcopy(revised)
                                next(asset for asset in unavailable["assets"] if asset["id"] == "reload-tone")["path"] = "missing-reload.wav"
                                save(unavailable)
                                key(display, window, ord("r"))
                                await_title(display, process, "Reload failed", f"Loaded revision {revision}")
                                short = copy.deepcopy(revised)
                                short["revision"] += 1
                                for clip in short["clips"]:
                                    clip["at"] = q(0)
                                    start = clip["range"]["start"]["num"]
                                    clip["range"]["end"] = q(start+1)
                                short["titles"][0]["end"] = q(1)
                                save(short)
                                key(display, window, ord("r"))
                                await_title(display, process, "Sequence 00:00:00.960", "Clamped to end", "End")
                            observations.append({"case":case,"desktop":desktop,"loaded":label,"failed":display.window_title(window)})
                            key(display, window, ord("q"))
                            assert process.wait(timeout=5) == 0
                        samples = array("f", pcm.read_bytes())
                        assert any(value == -0.125 for value in samples), "revised device PCM absent"
                        if running: assert any(value == 0.25 for value in samples), "original device PCM absent"
            finally:
                display.x.XCloseDisplay(display.ptr)
    unnamed = copy.deepcopy(revised)
    landscape = next(entry for entry in unnamed.pop("layouts") if entry["id"] == "Landscape")
    unnamed.pop("default_layout")
    unnamed["canvas"] = landscape["canvas"]
    audio(-4096)
    save(unnamed)
    unnamed_root = root / "unnamed"
    unnamed_root.mkdir()
    with x11(unnamed_root, os.environ.copy()) as name:
        display = xlib["Display"](name)
        try:
            pcm = unnamed_root / "retained.raw"
            env = playback_environment(name, pcm)
            with owned([cli,"edit","preview",project,"--screen","--start","00:00:01","--pause-at","00:00:01"],
                       unnamed_root,env,"retained") as process:
                window = await_title(display,process,"Sequence 00:00:01.000","Paused")
                # No old mixer read has happened yet. Its unopened reader must
                # still resolve the loaded inode after a pathname replacement.
                audio(8192)
                project.write_text("{malformed")
                key(display,window,ord("r"))
                await_title(display,process,"Reload failed","Loaded revision")
                key(display,window,0x20)
                time.sleep(0.25)
                key(display,window,0x20)
                await_title(display,process,"Paused")
                key(display,window,ord("q"))
                assert process.wait(timeout=5) == 0
            samples = array("f",pcm.read_bytes())
            assert any(value == -0.125 for value in samples) and not any(value > 0 for value in samples)
        finally:
            display.x.XCloseDisplay(display.ptr)
    (root / "observations.json").write_text(json.dumps({"cases":observations,"unnamed_retained_mix":True,"ui_text_scaling":"fixed built-in UI; no independent text-size setting"}, indent=2))
    print("PASS reload matrix: two desktops, both layouts, paused/playing, title and replaced PCM input, malformed input, missing layout, clamp and loaded review identity")


def exercise_reload_only(cli, root):
    fixture = root / "keynote"
    create(fixture, portrait=True)
    exercise_reload(cli, root / "reload", fixture)


def await_note_input_ink(display, window):
    geometry = xlib["WindowAttributes"]()
    assert display.x.XGetWindowAttributes(display.ptr, window, C.byref(geometry))
    y = geometry.height - LAYOUT_FOOTER - 102
    deadline = time.monotonic() + 3
    while time.monotonic() < deadline:
        image = display.x.XGetImage(display.ptr, window, 78, y, 24, 24, C.c_ulong(-1).value, 2)
        assert image
        try:
            if any(display.x.XGetPixel(image, x, row) & 0xFF0000 >= 0xD00000
                   for x in range(24) for row in range(24)):
                return
        finally:
            display.x.XDestroyImage(image)
        time.sleep(0.01)
    raise AssertionError("typed note text did not appear in the input")


def exercise_notes(cli, root):
    fixture = root / "keynote"
    create(fixture, portrait=True)
    project = fixture / "subtitle-layouts.json"
    sidecar = project.with_name(project.name + ".notes.json")
    original = json.loads(project.read_bytes())
    old_revision = original["revision"]
    paused = "Portrait | Sequence 00:00:13.000 | Slide source 01:36:10.000 | Paused"
    opening = "Landscape | Sequence 00:00:03.000 | No video clip | Paused"
    assert edit_json(cli, "notes", project)["notes"] == []

    def launch(display, name, layout, at, case, stack):
        env = playback_environment(name, root / (case + ".raw"))
        env.update(PATH="/no-runtime-tools", LC_ALL="C.UTF-8")
        command = [cli, "edit", "play", project, "--layout", layout, "--start", at, "--pause-at", at]
        process = stack.enter_context(owned(command, root, env, case))
        window = await_title(display, process, paused if layout == "Portrait" else opening)
        return process, window

    with x11(root, os.environ.copy()) as name:
        display = xlib["Display"](name)
        try:
            # A private X server lets the test inject a Latin-1 keysym through SDL's
            # actual text events rather than editing the sidecar or hitting a test API.
            mapped_key = 200
            eacute = C.c_ulong(0xe9)
            display.x.XChangeKeyboardMapping(C.c_void_p(display.ptr), mapped_key, 1, C.byref(eacute), 1)
            display.x.XSync(C.c_void_p(display.ptr), 0)
            with ExitStack() as stack:
                process, window = launch(display, name, "Portrait", "00:00:13", "note-original", stack)
                key(display, window, 0xff09)
                await_layout_focus(display, window)
                key(display, window, ord("n"))
                assert await_title(display, process, paused + " | Add note") == window
                key(display, window, ord("q"))
                key(display, window, 0xff1b)
                assert await_title(display, process, paused, exact=True) == window
                await_layout_focus(display, window)
                assert not sidecar.exists()

                # Advance disk state while the original frame and revision remain loaded.
                current = dict(original, revision=old_revision + 1)
                replacement = project.with_suffix(".pending")
                replacement.write_text(json.dumps(current) + "\n")
                replacement.replace(project)
                new_bytes = project.read_bytes()
                key(display, window, 0xff09)  # Focus Add note, then activate it.
                key(display, window, 0xff0d)
                assert await_title(display, process, paused + " | Add note") == window
                for letter in "place q":
                    key(display, window, ord(letter))
                key(display, window, 0xff51)
                keycode(display, window, mapped_key)
                await_note_input_ink(display, window)
                assert display.window_title(window) == paused + " | Add note"
                capture_window(display, window, root / "note-editing.png")
                key(display, window, 0xff0d)
                assert await_title(display, process, paused, f"Saved note-1 (rev {old_revision})") == window
                confirmed = capture_window(display, window, root / "note-confirmed.png")
                check_layout_footer(confirmed, focused=False)
                key(display, window, ord("q"))
                assert process.wait(timeout=5) == 0

            assert project.read_bytes() == new_bytes
            copied = root / "second-editor"
            shutil.copytree(fixture, copied, ignore=shutil.ignore_patterns("*.freej-lock"))
            second = copied / project.name
            note, = edit_json(cli, "notes", second)["notes"]
            assert edit_json(cli, "note", second, "--id", note["id"])["note"] == note
            assert note["id"] == "note-1" and note["text"] == "place éq", note
            expected = note["position"]
            assert expected["sequence"] == original["id"] and expected["layout"] == "Portrait"
            assert expected["revision"]["number"] == old_revision
            assert len(expected["revision"]["project_sha256"]) == 64
            assert expected["frame"] == 325
            assert expected["sequence_time"] == {"num": 13, "den": 1}
            assert expected["source_time"] == {"num": 5770, "den": 1}
            assert expected["occurrence"]["clip"] == "Slide"
            assert [cue["id"] for cue in expected["cues"]] == ["srt-1"]

            with ExitStack() as stack:
                a, portrait = launch(display, name, "Portrait", "00:00:13", "note-concurrent-a", stack)
                b, landscape = launch(display, name, "Landscape", "00:00:03", "note-concurrent-b", stack)
                for process, window, label, content in (
                    (a, portrait, paused, "slide comment"),
                    (b, landscape, opening, "opening comment"),
                ):
                    key(display, window, ord("n"))
                    assert await_title(display, process, label + " | Add note") == window
                    for letter in content:
                        key(display, window, ord(letter))

                # A malformed concurrent replacement must survive the rejected save
                # byte-for-byte, and the player's draft stays available for retry.
                valid = sidecar.read_bytes()
                malformed = b'{"format":"freej-review-notes","version":99,"notes":[]}\n'
                sidecar.write_bytes(malformed)
                key(display, portrait, 0xff0d)
                assert await_title(display, a, paused, "expected freej-review-notes version 1") == portrait
                assert sidecar.read_bytes() == malformed
                sidecar.write_bytes(valid)

                lock = sidecar.with_name("." + sidecar.name + ".freej-lock")
                with lock.open("r+b") as guard:
                    fcntl.flock(guard, fcntl.LOCK_EX)
                    try:
                        key(display, portrait, 0xff0d)
                        key(display, landscape, 0xff0d)
                        deadline = time.monotonic() + 4
                        while time.monotonic() < deadline:
                            waiting = [Path(f"/proc/{p.pid}/wchan").read_text().strip() for p in (a, b)]
                            if all("lock" in state for state in waiting):
                                break
                            time.sleep(0.01)
                        else:
                            raise AssertionError(f"both note writers did not reach the lock: {waiting}")
                        assert sidecar.read_bytes() == valid
                    finally:
                        fcntl.flock(guard, fcntl.LOCK_UN)
                for process, window, label in ((a, portrait, paused), (b, landscape, opening)):
                    assert await_title(display, process, label, "Saved note-") == window
                    key(display, window, ord("q"))
                    assert process.wait(timeout=5) == 0
        finally:
            display.x.XCloseDisplay(display.ptr)

    saved = edit_json(cli, "notes", project)["notes"]
    assert [entry["id"] for entry in saved] == ["note-1", "note-2", "note-3"]
    assert saved[0] == note and project.read_bytes() == new_bytes
    latest = {entry["text"]: entry["position"] for entry in saved[1:]}
    assert set(latest) == {"slide comment", "opening comment"}
    for position in latest.values():
        assert position["revision"]["number"] == old_revision + 1
        assert position["revision"]["project_sha256"] != expected["revision"]["project_sha256"]
    title = latest["opening comment"]
    assert title["layout"] == "Landscape" and title["frame"] == 75
    assert title["sequence_time"] == {"num": 3, "den": 1}
    assert title["source_time"] is None and title["occurrence"] is None
    assert len(title["titles"]) == 1 and title["titles"][0]["offset"] == title["sequence_time"]
    print("PASS paused UTF-8 note entry, caret and focus, loaded revision and portable list/read")
    print("PASS title anchor, failed-save recovery and two concurrent note additions")


def exercise_note_return(cli, root):
    fixture = root / "keynote"
    create(fixture, portrait=True)
    project = fixture / "subtitle-layouts.json"
    sidecar = project.with_name(project.name + ".notes.json")
    original = json.loads(project.read_bytes())
    paused = "Portrait | Sequence 00:00:13.000 | Slide source 01:36:10.000 | Paused"
    opening = "Portrait | Sequence 00:00:03.000 | No video clip | Paused"
    observations = {}

    def rational(value):
        return {"num": value, "den": 1}

    def save_revision(case, document):
        bytes_ = json.dumps(document, indent=2) + "\n"
        project.write_text(bytes_)
        (root / f"{case}-project.json").write_text(bytes_)

    def launch(name, case, args):
        env = playback_environment(name, root / (case + ".raw"))
        env["PATH"] = "/no-runtime-tools"
        return owned([cli, "edit", "play", project, *args], root, env, case)

    def restore(display, name, case, label, status, at, revision, layout, args=(), capture=False):
        with launch(name, case, args) as process:
            window = await_title(display, process, label, f"{args[1]} | {status} | Revision {revision}",
                                 f"Original Portrait | Sequence 00:00:{at}.000 | rev 1")
            observed = display.window_title(window)
            observations[case] = {"title": observed, "layout": layout, "status": status, "revision": revision}
            if capture:
                shot = capture_window(display, window, root / f"{case}.png")
                _, w, h = shot
                assert 700 < h < 900, (w,h)
                check_layout_footer(shot, focused=False, desktop=(1280,900))
                check_window_picture(shot, layout, extra_footer=64)
                check_window_caption(shot, extra_footer=64)
                assert rgb_pixel(shot[0],w,0,h-LAYOUT_FOOTER-64) == (30,43,56)
                assert display.window_title(window) == observed
                observations[case]["size"] = [w,h]
            key(display, window, ord("q"))
            assert process.wait(timeout=5) == 0

    def unavailable(case, reason, candidates=(), ambiguous=False):
        env = dict(os.environ, SDL_VIDEO_DRIVER="invalid-review-device", PATH="/no-runtime-tools")
        command = [cli, "edit", "play", project, "--note", "note-1", "--json"]
        result = subprocess.run(command, env=env, capture_output=True, timeout=15)
        assert result.returncode == 2, (case,result.returncode,result.stdout,result.stderr)
        info = json.loads(result.stdout)
        (root / f"{case}.json").write_bytes(result.stdout)
        problem = info["error"]
        assert info["ok"] is False and info["note"] == notes[0]
        assert problem["code"] == ("note_ambiguous" if ambiguous else "note_unresolved"), info
        assert problem["reason"] == reason, info
        assert [(option["id"],option["frame"]) for option in problem["choices"] if "frame" in option] == list(candidates), info
        assert sidecar.read_bytes() == original_notes
        return problem["choices"]

    with x11(root, os.environ.copy(), screen="1280x900x24") as name:
        display = xlib["Display"](name)
        try:
            for case, timecode, label, text in (
                ("capture-slide", "00:00:13", paused, "move the caption below the slide"),
                ("capture-title", "00:00:03", opening, "opening title"),
            ):
                args = ["--layout", "Portrait", "--start", timecode, "--pause-at", timecode]
                with launch(name, case, args) as process:
                    window = await_title(display, process, label, exact=True)
                    key(display, window, ord("n"))
                    await_title(display, process, label, "Add note")
                    for letter in text:
                        key(display, window, ord(letter))
                    key(display, window, 0xff0d)
                    await_title(display, process, label, "Saved note-")
                    key(display, window, ord("q"))
                    assert process.wait(timeout=5) == 0

            notes = edit_json(cli, "notes", project)["notes"]
            original_notes = sidecar.read_bytes()
            assert [note["text"] for note in notes] == ["move the caption below the slide", "opening title"]
            assert [note["position"]["frame"] for note in notes] == [325,75]
            assert notes[0]["position"]["source_time"] == rational(5770)
            assert notes[1]["position"]["titles"] == [{"id": "opening", "offset": rational(3)}]
            restore(display, name, "original-frame", paused, "Original", "13", 1, "Portrait",
                    ("--note","note-1"), capture=True)

            shifted = copy.deepcopy(original)
            shifted["revision"] = 2
            shifted["titles"][0]["end"] = rational(7)
            for clip in shifted["clips"]:
                clip["at"] = rational(7)
            save_revision("title-lengthened", shifted)
            remapped = "Portrait | Sequence 00:00:15.000 | Slide source 01:36:10.000 | Paused"
            restore(display, name, "remapped-frame", remapped, "Remapped", "13", 2, "Portrait",
                    ("--note","note-1"), capture=True)
            assert sidecar.read_bytes() == original_notes

            moved = copy.deepcopy(original)
            moved["revision"] = 3
            moved["titles"][0].update(begin=rational(1), end=rational(6))
            save_revision("cue-moved", moved)
            restore(display, name, "remapped-title", opening.replace("03.000","04.000"), "Remapped", "03", 3,
                    "Portrait", ("--note","note-2"))

            save_revision("before-split", original)
            patch = root / "split.json"
            patch.write_text(json.dumps({"format": "freej-edit-patch", "version": 1, "expected_revision": 1,
                                         "operations": [{"op": "split", "clip": "Slide", "time": rational(10),
                                                         "new_clip": "Slide-right"}]}) + "\n")
            edit_json(cli, "patch", project, "--patch", patch)
            candidates = unavailable("split-occurrence", "changed_occurrence", [("Slide-right",325)])
            assert candidates[0]["source_time"] == rational(5770)

            repeated = copy.deepcopy(original)
            repeated["revision"] = 4
            slide, speech = repeated["clips"]
            repeated["clips"] = [speech, dict(slide,id="First-slide",at=rational(4)),
                                 dict(slide,id="Second-slide",at=rational(18))]
            placement, = repeated["layouts"][1]["clip_placements"]
            repeated["layouts"][1]["clip_placements"] = [dict(placement,clip="First-slide"),dict(placement,clip="Second-slide")]
            save_revision("source-repeated", repeated)
            candidates = unavailable("repeated-source", "repeated_source",
                                     [("First-slide",300),("Second-slide",650)], ambiguous=True)
            assert [option["source_time"] for option in candidates] == [rational(5770)]*2
            restore(display, name, "selected-occurrence",
                    "Portrait | Sequence 00:00:26.000 | Second-slide source 01:36:10.000 | Paused",
                    "Selected", "13", 4, "Portrait", ("--note","note-1","--frame",str(candidates[1]["frame"])))

            # Repeats do not take precedence over a surviving original occurrence.
            surviving = copy.deepcopy(repeated)
            surviving["revision"] = 5
            surviving["clips"] += [dict(slide,at=rational(32))]
            surviving["layouts"][1]["clip_placements"].append(placement)
            save_revision("source-original-survives", surviving)
            restore(display, name, "surviving-occurrence",
                    "Portrait | Sequence 00:00:40.000 | Slide source 01:36:10.000 | Paused",
                    "Remapped", "13", 5, "Portrait", ("--note","note-1"))

            removed = copy.deepcopy(original)
            removed["revision"] = 6
            removed["clips"] = [speech]
            removed["layouts"][1]["clip_placements"] = []
            save_revision("shot-removed", removed)
            unavailable("removed-shot", "clip_removed")

            deleted = copy.deepcopy(shifted)
            deleted["revision"] = 7
            deleted["layouts"] = deleted["layouts"][:1]
            save_revision("layout-deleted", deleted)
            choices = unavailable("deleted-layout", "layout_removed")
            assert choices == [{"layout":"Landscape"}]
            restore(display, name, "selected-layout", remapped.replace("Portrait","Landscape"), "Remapped", "13", 7,
                    "Landscape", ("--note","note-1","--layout",choices[0]["layout"]))
        finally:
            display.x.XCloseDisplay(display.ptr)
    assert sidecar.read_bytes() == original_notes
    assert edit_json(cli, "notes", project)["notes"] == notes
    (root / "return-window-observations.json").write_text(json.dumps(observations, indent=2) + "\n")
    print("PASS same-revision return and desktop Portrait remap after a two-second title extension")
    print("PASS moved title cue, explicit split/repeated source choices and surviving occurrence")
    print("PASS removed clip and deleted layout decisions with unchanged original notes")


def exercise_geometry_cue(cli, root):
    from geometry_fixture import create, save
    import hashlib
    evidence=os.environ.get("FREEJ_CUE_EVIDENCE_DIR")
    if evidence: root=Path(evidence)/"display"
    project,document,base,_=create(cli,root)
    original_document=copy.deepcopy(document)
    original_cue=(root/"fingerprint.json").read_bytes()
    # The composition driver exposes the exact pre-display texture. The
    # reference fixture independently compares these bytes to live host/FFV1.
    driver=cli.parent.parent/"tests/editor-cue-driver"
    observations=[]
    with x11(root,os.environ.copy(),screen="800x600x24") as name:
        display=xlib["Display"](name)
        try:
            for layout,sw,sh in [("Landscape",320,180),("Portrait",180,320)]:
                document=copy.deepcopy(original_document)
                (root/"fingerprint.json").write_bytes(original_cue)
                save(project,document)
                reference=root/("source-"+layout); reference.mkdir()
                subprocess.run([driver,project,layout,reference],input="1 23 51 69",text=True,check=True,timeout=30)
                references={frame:(reference/f"{n}.rgb").read_bytes() for n,frame in enumerate([1,23,51,69])}
                save(project,document)
                case="cue-"+layout
                pcm=root/(case+".raw")
                env=playback_environment(name,pcm)
                env["PATH"]="/no-runtime-tools"
                args=[cli,"edit","preview",project,"--screen","--layout",layout,"--start","00:00:00","--pause-at","00:00:00"]
                with owned(args,root,env,case) as process:
                    window=await_title(display,process,layout,"Sequence 00:00:00.000","Paused")
                    current=0
                    for target in [1,23,51,69,1,23]:
                        if target<current:
                            key(display,window,0xff51) # five-second seek clamps to frame zero
                            await_title(display,process,"Sequence 00:00:00.000","Paused")
                            current=0
                        while current<target:
                            key(display,window,0xff53)
                            current+=1
                            step=f"Sequence 00:00:{current//24:02d}.{current*1000//24%1000:03d}"
                            await_title(display,process,step,"Paused")
                        label=f"Sequence 00:00:{target//24:02d}.{target*1000//24%1000:03d}"
                        await_title(display,process,label,"Paused")
                        shot=capture_window(display,window,root/f"{case}-{target}-{len(observations)}.png")
                        rgb,w,h=shot
                        scale=min(w/sw,(h-72)/sh)
                        left=(w-sw*scale)/2; top=(h-72-sh*scale)/2
                        # At native scale the entire texture, including one-pixel
                        # strokes, must agree; horizontal window padding is ignored.
                        assert scale==1,(layout,w,h,scale)
                        texture=b"".join(bytes(rgb[((int(top)+y)*w+int(left))*3:((int(top)+y)*w+int(left)+sw)*3]) for y in range(sh))
                        assert texture==references[target],(layout,target,"SDL texture mismatch")
                        observations.append(dict(layout=layout,frame=target,scale=scale,left=left,top=top,
                                                 rgb_sha256=hashlib.sha256(texture).hexdigest()))
                    # Cue content changes at the same paused position. The new
                    # pin and file are admitted together by Reload.
                    cue_path=root/"fingerprint.json"
                    cue=json.loads(cue_path.read_bytes())
                    for frame in cue["frames"]:
                        for c in frame["layers"][1]:
                            if c[0]=="stroke": c[-1]=0x00ff00ff
                    save(cue_path,cue)
                    key(display,window,ord("r"))
                    await_title(display,process,"Reload failed",label,"Paused")
                    failed=capture_window(display,window,root/f"{case}-failed.png")
                    # Failure status can cover the bottom picture strip; center ink remains.
                    assert any(failed[0][i:i+3]==b"\xbc\x46\x28" for i in range(0,len(failed[0]),3))
                    document["geometry_cues"][0]["sha256"]=hashlib.sha256(cue_path.read_bytes()).hexdigest()
                    document["revision"]+=1; save(project,document)
                    key(display,window,ord("r"))
                    await_title(display,process,f"Reloaded revision {document['revision']}",label,"Paused")
                    reloaded=capture_window(display,window,root/f"{case}-reloaded.png")
                    assert any(reloaded[0][i:i+3]==b"\x00\xff\x00" for i in range(0,len(reloaded[0]),3))
                    key(display,window,0x20)
                    time.sleep(0.25)
                    key(display,window,0x20)
                    await_title(display,process,"Paused")
                    key(display,window,ord("q")); assert process.wait(timeout=5)==0
                assert pcm.stat().st_size>0
                assert "encoder" not in (root/(case+".log")).read_text().lower()
            (root/"cue-window-observations.json").write_text(json.dumps(observations,indent=2)+"\n")
        finally:
            display.x.XCloseDisplay(display.ptr)
    print("PASS cue SDL source pixels at opening/half/peak/rest, both layouts, backward/repeated seeks, pin failure and revised reload, device PCM and no encoder")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("freej", type=Path)
    modes = parser.add_mutually_exclusive_group()
    modes.add_argument("--portrait", action="store_true")
    modes.add_argument("--layouts", action="store_true")
    modes.add_argument("--notes", action="store_true")
    modes.add_argument("--note-return", action="store_true")
    modes.add_argument("--reload", action="store_true")
    modes.add_argument("--cues", action="store_true")
    parser.add_argument("--evidence-dir", type=Path, help="retain the review artifacts in this new directory")
    args = parser.parse_args()
    test = (exercise_geometry_cue if args.cues else exercise_reload_only if args.reload else exercise_note_return if args.note_return else exercise_notes if args.notes else exercise_layouts if args.layouts
            else exercise_portrait if args.portrait else exercise)
    cli = args.freej.resolve()
    if args.evidence_dir:
        root = args.evidence_dir.resolve()
        root.mkdir(parents=True, exist_ok=False)
        test(cli, root)
    else:
        with tempfile.TemporaryDirectory() as work:
            test(cli, Path(work))
