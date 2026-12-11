"""Verify the shipped live show on a private PipeWire graph and SDL surface."""
import json
import os
from pathlib import Path
import re
import signal
import statistics
import sys
import tempfile

sys.dont_write_bytecode = True
sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from native_profile_services import owned, pipewire_dummy, until


BEAT_COLORS = (0x356BB0, 0xF55C71)
WARMING = 0xB57520
DISCONNECTED = 0x3C4658
PARKED = 8
RATE = 48000
PERIOD = 2048


def read_trace(trace):
    rows = []
    if trace.exists():
        for line in trace.read_text().splitlines():
            stamp, kind, value, detail = line.split()
            rows.append((int(stamp), kind, int(value), int(detail)))
    return rows


def beat_pixels(rows):
    previous = None
    for stamp, kind, status, color in rows:
        if kind != "present":
            continue
        assert status == 0, (stamp, status)
        if color != previous and color in BEAT_COLORS:
            yield stamp, color
        previous = color


def parked_tint(rows, color, after=0):
    parked = {stamp for stamp, kind, x, _ in rows if kind == "phase-pixel" and x == PARKED}
    return next((stamp for stamp, kind, _, marker in rows
                 if kind == "present" and marker == color and stamp > after and stamp in parked), None)


def verify(work, rows):
    log = (work / "engine.log").read_text()
    beats = re.findall(r"^Beat (\d+): ([\d.]+) BPM at capture frame (\d+)$", log, re.M)
    pixels = list(beat_pixels(rows))
    phases = [(stamp, x) for stamp, kind, x, _ in rows if kind == "phase-pixel"]
    clicks = {frame: stamp for stamp, kind, frame, _ in rows if kind == "input-click"}
    assert "Acquiring tempo" in log and "Input disconnected" in log, log[-3000:]
    first_beat, last_beat = pixels[0][0], pixels[-1][0]
    # Layer workers publish independently. Check the combined resting state
    # after publication rather than requiring it on the lamp's first frame.
    warming = parked_tint(rows, WARMING)
    disconnected = parked_tint(rows, DISCONNECTED, after=last_beat)
    assert warming is not None and warming < first_beat and disconnected is not None
    assert len(beats) == len(pixels) >= 8, (beats, pixels)
    measurements = []
    for expected, ((count, bpm, frame), (stamp, color)) in enumerate(zip(beats, pixels), 1):
        assert int(count) == expected and color == BEAT_COLORS[expected % 2], (count, color)
        assert 115 <= float(bpm) <= 125, bpm
        event_frame = int(frame)
        click_frame = min(clicks, key=lambda click: abs(click - event_frame))
        assert abs(click_frame - event_frame) < 0.065 * RATE, (click_frame, event_frame)
        capture_ns = clicks[click_frame]
        latency_ms = (stamp - capture_ns) / 1e6
        assert 0 <= latency_ms < 250, latency_ms
        measurements.append(dict(count=expected, bpm=float(bpm), eventFrame=event_frame,
                                 clickFrame=click_frame, captureNs=capture_ns, submittedNs=stamp,
                                 captureToSdlMs=latency_ms))
    assert len({beat["clickFrame"] for beat in measurements}) == len(beats)
    sweeps = []
    for (start, _), (end, _) in zip(pixels, pixels[1:]):
        positions = [x for stamp, x in phases if start <= stamp < end]
        assert len(set(positions)) >= 5 and max(positions) - min(positions) >= 25, positions
        assert sum(a < b for a, b in zip(positions, positions[1:])) >= 4, positions
        sweeps.append(len(set(positions)))
    latencies = [beat["captureToSdlMs"] for beat in measurements]
    summary = dict(beats=len(beats), sweeps=len(sweeps), distinctPositionsPerSweep=sweeps,
                   warmingNs=warming, disconnectNs=disconnected,
                   captureToSdlMs=dict(min=min(latencies), median=statistics.median(latencies),
                                       max=max(latencies)),
                   timingScope="PipeWire input callback with the click to SDL window-surface submission")
    (work / "measurements.json").write_text(json.dumps(dict(summary=summary, beats=measurements), indent=2))
    print("PASS live beat-sync", json.dumps(summary), flush=True)


def exercise(work, daemon, libdir, pulse, cli, observer, script):
    work.mkdir(parents=True, exist_ok=True)
    trace = work / "timing.trace"
    env = dict(os.environ, PIPEWIRE_MODULE_DIR=str(libdir / "pipewire-0.3"),
               SPA_PLUGIN_DIR=str(libdir / "spa-0.2"))
    with pipewire_dummy(daemon, work, env, rate=RATE, period=PERIOD, libdir=libdir) as client:
        with owned([pulse, "--beat", str(RATE), str(PERIOD)], work, client, "source") as source:
            until(lambda: "replay_pcm:pulse" in (work / "source.log").read_text(), source)
            (work / "beat-sync-port.txt").write_text("replay_pcm:pulse\n")
            show_env = dict(client, SDL_VIDEODRIVER="dummy", FREEJ_TIMING_TRACE=str(trace),
                            FREEJ_TIMING_VISIBLE_AUDIO="1", FREEJ_TIMING_BEAT_INPUT="1",
                            FREEJ_TIMING_BEAT_PHASE="1", LD_PRELOAD=str(observer))
            command = [cli, "-c", "-s", "80x60", "-f", "40", "-j", script]
            with owned(command, work, show_env, "engine") as process:
                # The first click is near launch. Wait in two bounded stages so
                # acquisition and at least eight beats fit the fixture window.
                until(lambda: len(list(beat_pixels(read_trace(trace)))) >= 3, process)
                until(lambda: len(list(beat_pixels(read_trace(trace)))) >= 8, process)
                last_beat = list(beat_pixels(read_trace(trace)))[-1][0]
                source.terminate()
                assert source.wait(timeout=3) == 0
                until(lambda: parked_tint(read_trace(trace), DISCONNECTED, after=last_beat), process)
                process.send_signal(signal.SIGINT)
                assert process.wait(timeout=5) == 130
    verify(work, read_trace(trace))


if __name__ == "__main__":
    daemon, libdir, pulse, cli, observer, script = (Path(arg).resolve() for arg in sys.argv[1:7])
    if not daemon.is_file():
        print("SKIP isolated PipeWire daemon unavailable at", daemon)
        sys.exit(77)
    if len(sys.argv) == 8:
        exercise(Path(sys.argv[7]).resolve(), daemon, libdir, pulse, cli, observer, script)
    else:
        with tempfile.TemporaryDirectory(prefix="beat-sync-") as directory:
            exercise(Path(directory), daemon, libdir, pulse, cli, observer, script)
