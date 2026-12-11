"""Measure input-click to SDL surface submission on a private native graph."""
import json
import errno
import os
from pathlib import Path
import statistics
import sys
import tempfile
import time

sys.dont_write_bytecode = True
sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from native_profile_services import owned, pipewire_dummy, until


def open_gate(path, process):
    limit = time.monotonic() + 16
    while True:
        try:
            return os.fdopen(os.open(path, os.O_WRONLY | os.O_NONBLOCK), "w")
        except OSError as error:
            if error.errno != errno.ENXIO or process.poll() is not None or time.monotonic() >= limit:
                raise
            time.sleep(0.03)


def measure(directory, fps, client, cli, observer, pulse):
    directory.mkdir()
    (directory / "cadence").write_text(str(fps))
    trace = directory / "timing.trace"
    env = dict(client, SDL_VIDEODRIVER="dummy", FREEJ_TIMING_TRACE=str(trace),
               FREEJ_TIMING_VISIBLE_AUDIO="1", FREEJ_TIMING_BEAT_INPUT="1",
               LD_PRELOAD=str(observer))
    show = Path(__file__).with_suffix(".js")
    command = [cli, "-c", "-D", "1", "-s", "80x60", "-j", show]
    os.mkfifo(directory/"hold-frame")
    if fps == 40:
        os.mkfifo(directory/"unlink")
    with owned(command, directory, env, "engine") as process:
        with open_gate(directory/"hold-frame", process):
            # Resume between clicks. A fixed wall delay can release the frame
            # immediately before the next beat, superseding the catch-up
            # color before the independent 25 fps layer worker publishes it.
            click_count = lambda: trace.read_text().count(" input-click ")
            target = click_count() + 2
            until(lambda: click_count() >= target, process)
            time.sleep(0.12)
        if fps == 40:
            with open_gate(directory/"unlink", process):
                time.sleep(1.42)
                pulse.terminate()
                assert pulse.wait(timeout=3) == 0
        status = process.wait(timeout=17)
    log = (directory / "engine.log").read_text()
    rows = [line.partition(" ")[2] for line in log.splitlines() if line.startswith("dispatch-proof ")]
    assert status == 1 and len(rows) == 1 and "intentional live callback exception" in log, log[-3000:]
    show = json.loads(rows[0])
    beats = show["first"]
    assert show["consistent"] and show["blocked"] and show["selfCalls"] == 1 and show["removedCalls"] == 0
    disconnect = show["disconnect"]
    if fps == 40:
        assert disconnect["pending"] >= 2 and disconnect["after"] == disconnect["before"], disconnect
        assert disconnect["status"] == "disconnected" and disconnect["newGeneration"] > disconnect["generation"], disconnect
    counts = [row[0] for row in beats]
    assert len(beats) >= 12 and counts == show["second"] == list(range(1, len(beats) + 1)), show
    assert all(row[4:] == [beats[0][4], 0, 0] for row in beats), beats
    groups = {}
    for row in beats:
        groups.setdefault(row[3], []).append(row)
    assert max(map(len, groups.values())) >= 2, groups
    clicks, pixels, presents = {}, {}, []
    for line in trace.read_text().splitlines():
        stamp, kind, value, detail = line.split()
        if kind == "input-click":
            clicks[int(value)] = int(stamp)
        if kind == "present":
            assert int(value) == 0
            presents.append(int(stamp))
            if int(detail) & 0xffff == 0x3366:
                pixels.setdefault(int(detail) >> 16, int(stamp))
    intervals = [(b-a)/1e6 for a,b in zip(presents,presents[1:])]
    observed_frame_ms = statistics.median(intervals)
    assert abs(observed_frame_ms - 1000/fps) < 0.3*1000/fps, observed_frame_ms
    matches = []
    for group in groups.values():
        # A late frame displays the final callback's geometry. Only a beat at
        # the very end may finish before the layer worker publishes its color.
        count, frame, dispatched, *_ = group[-1]
        if count == counts[-1] and count not in pixels:
            continue
        click = min(clicks, key=lambda x: abs(x-frame))
        assert abs(click-frame) < 0.065*48000 and count in pixels, (count, frame, click, pixels)
        latency = (pixels[count] - clicks[click])/1e6
        assert 0 <= latency < 2000, latency
        matches.append(dict(beat=count, eventFrame=frame, inputFrame=click,
                            captureNs=clicks[click], pixelNs=pixels[count],
                            inputToPixelMs=latency, batchSize=len(group),
                            dispatchDelayMs=1000*(dispatched-frame/48000)))
    assert len(matches) >= 10
    summary = dict(fps=fps, beats=len(beats), presents=len(presents), matches=len(matches),
                   frameMs=observed_frame_ms, catchUp=max(map(len,groups.values())), disconnect=disconnect,
                   maxDispatchDelayMs=max(1000*(x[2]-x[1]/48000) for x in beats),
                   medianInputToPixelMs=statistics.median(m["inputToPixelMs"] for m in matches))
    (directory / "observations.json").write_text(json.dumps(dict(summary=summary, matches=matches), indent=2))
    print("PASS live beat dispatch", json.dumps(summary), flush=True)


def exercise(work, daemon, libdir, pulse, cli, observer):
    work.mkdir(parents=True, exist_ok=True)
    env = dict(os.environ, PIPEWIRE_MODULE_DIR=str(libdir/"pipewire-0.3"),
               SPA_PLUGIN_DIR=str(libdir/"spa-0.2"))
    with pipewire_dummy(daemon, work, env, rate=48000, period=2048, libdir=libdir) as client:
        with owned([pulse, "--beat", "48000", "2048"], work, client, "source") as source:
            until(lambda: "replay_pcm:pulse" in (work/"source.log").read_text(), source)
            for fps in (12, 40):
                measure(work/str(fps), fps, client, cli, observer, source)
            assert source.returncode == 0


if __name__ == "__main__":
    daemon, libdir, pulse, cli, observer = map(Path, sys.argv[1:6])
    if not daemon.is_file():
        print("SKIP isolated PipeWire daemon unavailable at", daemon)
        sys.exit(77)
    if len(sys.argv) == 7:
        exercise(Path(sys.argv[6]), daemon, libdir, pulse, cli, observer)
    else:
        with tempfile.TemporaryDirectory(prefix="beat-dispatch-") as directory:
            exercise(Path(directory), daemon, libdir, pulse, cli, observer)
