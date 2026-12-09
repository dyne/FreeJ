"""Prove preview presents during indexing and checkpoints resume exactly."""
from contextlib import contextmanager
import ctypes as C
import json
import os
from pathlib import Path
import select
import signal
import struct
import subprocess
import sys
import tempfile
import time

sys.dont_write_bytecode = True
from test_play import await_title, key, playback_environment, x11, xlib
from test_play_startup import wait_marker
from test_probe import run


class ClientMessage(C.Structure):
    _fields_ = [
        ("type", C.c_int), ("serial", C.c_ulong), ("send_event", C.c_int),
        ("display", C.c_void_p), ("window", C.c_ulong), ("message_type", C.c_ulong),
        ("format", C.c_int), ("data", C.c_long * 5),
    ]


def close_window(display, window):
    class Event(C.Union):
        _fields_ = [("client", ClientMessage), ("pad", C.c_long * 24)]

    x = display.x
    x.XInternAtom.argtypes = [C.c_void_p, C.c_char_p, C.c_int]
    x.XInternAtom.restype = C.c_ulong
    x.XSendEvent.argtypes = [C.c_void_p, C.c_ulong, C.c_int, C.c_long, C.POINTER(Event)]
    event = Event()
    event.client.type = 33  # ClientMessage
    event.client.display = display.ptr
    event.client.window = window
    event.client.message_type = x.XInternAtom(display.ptr, b"WM_PROTOCOLS", 0)
    event.client.format = 32
    event.client.data[0] = x.XInternAtom(display.ptr, b"WM_DELETE_WINDOW", 0)
    assert x.XSendEvent(display.ptr, window, 0, 0, C.byref(event))
    x.XFlush(display.ptr)


def project_for(movie, duration, audio):
    q = lambda n: {"num": n, "den": 1}
    clips = [
        dict(id="picture", asset="movie", track="video", stream=0, at=q(0),
             range=dict(unit="time", start=q(0), end=q(duration)), fade_in=q(0), fade_out=q(0),
             transform=dict(fit="fit", rotation=0, crop=None))
    ]
    if audio:
        clips.append(dict(clips[0], id="sound", track="audio", stream=1, transform=None))
    document = dict(format="freej-edit", version=2, id="Resume", revision=1,
                    assets=[dict(id="movie", path=movie.name)],
                    tracks=[dict(id=c["track"], kind=c["track"]) for c in clips],
                    clips=clips, canvas=dict(width=192, height=108), cadence=q(25),
                    audio=dict(sample_rate=48000, channels=1))
    path = movie.with_suffix(".json")
    path.write_text(json.dumps(document))
    return path


def until_log(path, text, child):
    deadline = time.monotonic() + 15
    while text not in path.read_text():
        assert child.poll() is None and time.monotonic() < deadline, path.read_text()
        time.sleep(.005)


@contextmanager
def player(cli, barrier, route, work, name, project, cache, label, gate=False, pause=True, overrun=False):
    env = dict(playback_environment(name, os.devnull), XDG_CACHE_HOME=str(cache))
    read_notice = write_notice = read_release = write_release = None
    if gate:
        read_notice, write_notice = os.pipe()
        read_release, write_release = os.pipe()
        env.update(FREEJ_TEST_PREPARATION_NOTIFY=str(write_notice), FREEJ_TEST_SCREEN_FRAME_LIMIT="0",
                   FREEJ_TEST_INDEX_CHECKPOINT_RELEASE=str(read_release))
    if overrun:
        env.update(FREEJ_TEST_PREVIEW_OVERRUN="1", FREEJ_TEST_SCREEN_TRACE=str(work / "overrun.ndjson"))
    if (gate or overrun) and route == "preload":
        env["LD_PRELOAD"] = str(barrier)
    command = [str(barrier if (gate or overrun) and route == "inprocess" else cli), "edit", "preview",
               str(project), "--screen", "--timings", "--json"]
    if pause:
        command += ["--pause-at", "00:00:00"]
    log = work / (label + ".stderr")
    with log.open("wb") as error, subprocess.Popen(
            command, env=env, stderr=error, stdout=subprocess.PIPE,
            pass_fds=(write_notice, read_release) if gate else ()) as child:
        if gate:
            os.close(write_notice)
            os.close(read_release)
        try:
            yield child, log, read_notice, write_release
        finally:
            if gate:
                os.close(write_release)
                os.close(read_notice)
            if child.poll() is None:
                child.kill()
            child.wait(timeout=5)


def indexed(cache, suffix):
    return [p.read_bytes() for p in cache.rglob("*." + suffix)]

def wait_checkpoint_gate(log, notice):
    deadline = time.monotonic() + 15
    while True:
        assert select.select([notice], [], [], max(0, deadline - time.monotonic()))[0], log.read_text()
        event = os.read(notice, 1)
        assert event, log.read_text()
        if event == b"I":
            return


def add_composition_table(source, destination):
    data = bytearray(source.read_bytes())
    parents = []
    begin, end = 0, len(data)
    for wanted in (b"moov", b"trak", b"mdia", b"minf", b"stbl"):
        for offset in iter_boxes(data, begin, end):
            length, kind = struct.unpack_from(">I4s", data, offset)
            if kind == wanted:
                parents.append((offset, length))
                begin, end = offset + 8, offset + length
                break
        else:
            raise AssertionError(wanted)
    # A valid, zero-offset composition table leaves the fixture's exact
    # display times intact and still requires the conservative decoder path.
    table = struct.pack(">I4sIIII", 24, b"ctts", 0, 1, 75, 0)
    for offset, length in parents:
        struct.pack_into(">I", data, offset, length + len(table))
    data[end:end] = table
    destination.write_bytes(data)


def iter_boxes(data, begin, end):
    while begin < end:
        length, = struct.unpack_from(">I", data, begin)
        assert 8 <= length <= end - begin
        yield begin
        begin += length


def check_transition_startup(cli, barrier, route, work, display, name, project):
    seen = subprocess.run([str(cli), "edit", "capabilities", "--json"], capture_output=True, check=True, timeout=15)
    plugin = "builtin:sleid0r_wipe-left"
    if not any(effect["id"] == plugin for effect in json.loads(seen.stdout)["effects"]):
        return
    data = json.loads(project.read_bytes())
    q = lambda n: {"num": n, "den": 1}
    out,sound = data["clips"]
    out["range"]["end"] = q(6)
    incoming = dict(out, id="incoming", at=q(6), range=dict(unit="time", start=q(2), end=q(8)))
    data["clips"] = [out,incoming,sound]
    data["canvas"]["height"] = 112
    data["transitions"] = [dict(id="wipe", outgoing="picture", incoming="incoming",
        inputs=["picture","incoming"], plugin=plugin, parameters={}, overlap=q(4), easing="linear",
        progress={"parameter":"p1","from":0,"to":1})]
    candidate = work / "future-transition.json"
    candidate.write_text(json.dumps(data))
    cache = work / "transition-cache"
    trace = work / "overrun.ndjson"
    with player(cli,barrier,route,work,name,candidate,cache,"future-transition",pause=False,overrun=True) as (
            child,log,_,_):
        first = wait_marker(log,"first_picture_ms=",child)
        assert 0 < first["startup_index_frames"] <= 32, first
        deadline = time.monotonic() + 10
        ticks = []
        while len(ticks)<2:
            lines = trace.read_text().splitlines() if trace.exists() else []
            ticks = list(dict.fromkeys(row["millis"] for row in map(json.loads,lines)
                                      if row["event"] == "preview_tick"))
            assert child.poll() is None and time.monotonic()<deadline, log.read_text()
            time.sleep(.005)
        assert ticks[:2] == [0,40], ticks
        child.send_signal(signal.SIGINT)
        assert child.wait(timeout=10) == 130, log.read_text()
    print("PASS future transition leaves cold startup and keeps sequential playback after a forced audio clock jump")


def exercise(cli, barrier, route, driver, work):
    movie = work / "bframes.mp4"
    run(["ffmpeg", "-v", "error", "-f", "lavfi", "-i", "testsrc2=size=128x72:rate=25",
         "-f", "lavfi", "-i", "sine=frequency=440:sample_rate=48000", "-t", "12",
         "-c:v", "libx264", "-threads:v", "1", "-g", "25", "-bf", "2",
         "-c:a", "aac", "-movflags", "+faststart", movie])
    project = project_for(movie, 12, True)
    cache = work / "resume"
    with x11(work, os.environ.copy()) as name:
        display = xlib["Display"](name)
        try:
            with player(cli, barrier, route, work, name, project, cache, "interrupt", gate=True, pause=False) as (
                    child, log, notice, release):
                wait_checkpoint_gate(log, notice)
                row = wait_marker(log, "first_picture_ms=", child)
                assert 0 < row["startup_index_frames"] < 300, row
                assert not indexed(cache, "fjvi") and not indexed(cache, "fjai")
                child.send_signal(signal.SIGINT)
                os.write(release, b"G")
                assert child.wait(timeout=10) == 130, log.read_text()
                assert not child.stdout.read(), log.read_text()
            video_prefix, = indexed(cache, "fjvp")
            audio_prefix, = indexed(cache, "fjap")
            assert video_prefix.startswith(b"FJVPFX") and audio_prefix.startswith(b"FJAPFX")

            close_cache = work / "close"
            with player(cli, barrier, route, work, name, project, close_cache, "close-while-indexing", gate=True, pause=False) as (
                    child, log, notice, release):
                wait_checkpoint_gate(log, notice)
                window = await_title(display, child, "Sequence")
                close_window(display, window)
                os.write(release, b"G")
                assert child.wait(timeout=10) == 0, log.read_text()
                assert not child.stdout.read(), log.read_text()
            assert len(indexed(close_cache, "fjvp")) == len(indexed(close_cache, "fjap")) == 1

            with player(cli, barrier, route, work, name, project, cache, "resume") as (child, log, _, _):
                window = await_title(display, child, "Sequence 00:00:00.000", "Paused")
                until_log(log, "Preview video index saved", child)
                until_log(log, "Preview audio index saved", child)
                assert "Preview video index resuming" in log.read_text()
                assert "Preview audio index resuming" in log.read_text()
                assert "Preview video index continued from seek point" in log.read_text()
                assert "Preview audio index continued from seek point" in log.read_text()
                close_window(display, window)
                assert child.wait(timeout=10) == 0, log.read_text()

            reference = work / "reference"
            env = dict(os.environ, XDG_CACHE_HOME=str(reference))
            result = subprocess.run([str(driver), "source", str(movie)], env=env,
                                    capture_output=True, timeout=15, check=True)
            assert json.loads(result.stdout)["stats"]["scan_frames"] == 300
            assert indexed(cache, "fjvi") == indexed(reference, "fjvi")
            with player(cli, barrier, route, work, name, project, reference, "continuous") as (child, log, _, _):
                window = await_title(display, child, "Sequence 00:00:00.000", "Paused")
                until_log(log, "Preview audio index saved", child)
                key(display, window, ord("q"))
                assert child.wait(timeout=10) == 0, log.read_text()
            assert indexed(cache, "fjai") == indexed(reference, "fjai")

            with player(cli, barrier, route, work, name, project, cache, "warm") as (child, log, _, _):
                window = await_title(display, child, "Sequence 00:00:00.000", "Paused")
                row = wait_marker(log, "first_picture_ms=", child)
                assert row["startup_hash_bytes"] == row["startup_index_frames"] == 0 and row["startup_index_disk_hits"] == 1, row
                assert "Preview audio index cache hit" in log.read_text()
                key(display, window, ord("q"))
                assert child.wait(timeout=10) == 0
            print("PASS first picture during cold indexing, SIGINT saves both prefixes, exact resume, window close, warm reuse")

            intra = work / "intra.mp4"
            run(["ffmpeg", "-v", "error", "-f", "lavfi", "-i", "testsrc2=size=128x72:rate=25",
                 "-t", "3", "-c:v", "libx264", "-threads:v", "1", "-g", "1", "-bf", "0", intra])
            intra_cache = work / "intra"
            with player(cli, barrier, route, work, name, project_for(intra, 3, False), intra_cache,
                        "table") as (child, log, _, _):
                window = await_title(display, child, "Sequence 00:00:00.000", "Paused")
                until_log(log, "Preview video index MP4 timing table", child)
                until_log(log, "Preview video index saved", child)
                key(display, window, ord("q"))
                assert child.wait(timeout=10) == 0
            subprocess.run([str(driver), "source", str(intra)], env=env, capture_output=True, timeout=15, check=True)
            assert indexed(intra_cache, "fjvi")[0] in indexed(reference, "fjvi")

            offsets = work / "composition-offsets.mp4"
            add_composition_table(intra, offsets)
            offset_cache = work / "offsets"
            with player(cli, barrier, route, work, name, project_for(offsets, 3, False), offset_cache,
                        "offsets") as (child, log, _, _):
                window = await_title(display, child, "Sequence 00:00:00.000", "Paused")
                until_log(log, "Preview video index saved", child)
                assert "MP4 timing table" not in log.read_text()
                key(display, window, ord("q"))
                assert child.wait(timeout=10) == 0
            subprocess.run([str(driver), "source", str(offsets)], env=env, capture_output=True, timeout=15, check=True)
            assert indexed(offset_cache, "fjvi")[0] in indexed(reference, "fjvi")
            print("PASS validated all-intra MP4 timing path and composition-table fallback match linear indexes")
            check_transition_startup(cli,barrier,route,work,display,name,project)
        finally:
            display.x.XCloseDisplay(display.ptr)


if __name__ == "__main__":
    with tempfile.TemporaryDirectory(prefix="edit-preview-background-") as directory:
        exercise(Path(sys.argv[1]), Path(sys.argv[2]), sys.argv[3], Path(sys.argv[4]), Path(directory))
