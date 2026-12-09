"""Generated proof for the reported command; no field-project attribution."""
import hashlib
import json
import os
from pathlib import Path
import re
import select
import shutil
import struct
import subprocess
import sys
import tempfile
import time

sys.dont_write_bytecode = True
from test_probe import run
from test_play import capture_window, key, x11, xlib
from test_progress_rendering import Capture

WIDTH, HEIGHT, TARGET = 192, 128, 20
COMMAND = 'SDL_AUDIODRIVER=dummy freej edit preview "Quantum Landscape.json" --screen'


def fixture(work):
    raw = work / 'pictures.rgb'
    raw.write_bytes(b''.join(bytes((10 + n * 4, 60, 130)) * WIDTH * HEIGHT for n in range(50)))
    audio = work / 'audio.s16'
    audio.write_bytes(struct.pack('<96000h', *[1000 if n % 200 < 100 else -1000 for n in range(96000)]))
    movie = work / 'quantum.mkv'
    encode = ['ffmpeg', '-v', 'error', '-f', 'rawvideo', '-pixel_format', 'rgb24', '-video_size',
              f'{WIDTH}x{HEIGHT}', '-framerate', '25', '-i', raw, '-f', 's16le', '-ar', '48000',
              '-ac', '1', '-i', audio, '-frames:v', '50', '-c:v', 'libx264rgb', '-crf', '0',
              '-preset', 'ultrafast', '-g', '50', '-keyint_min', '50', '-sc_threshold', '0',
              '-bf', '0', '-threads:v', '1', '-c:a', 'aac', movie]
    run(encode)
    probe = json.loads(run(['ffprobe', '-v', 'error', '-show_streams', '-show_frames', '-of', 'json', movie]).stdout)
    video = [frame for frame in probe['frames'] if frame['media_type'] == 'video']
    assert len(video) == 50 and video[0]['key_frame'] == 1 and not any(frame['key_frame'] for frame in video[1:])
    assert [stream['codec_type'] for stream in probe['streams']] == ['video', 'audio']
    q = lambda n, d=1: dict(num=n, den=d)
    document = dict(format='freej-edit', version=2, revision=1, id='generated Quantum Landscape',
        assets=[dict(id='recording', path=movie.name)],
        tracks=[dict(id='picture', kind='video'), dict(id='sound', kind='audio')],
        clips=[dict(id='video-clip', asset='recording', stream=0, track='picture', at=q(0),
                    range=dict(unit='frames', start=TARGET, end=45),
                    fade_in=q(0), fade_out=q(0),
                    transform=dict(fit='fit', rotation=0, crop=None)),
               dict(id='audio-clip', asset='recording', stream=1, track='sound', at=q(0),
                    range=dict(unit='time', start=q(4, 5), end=q(9, 5)), fade_in=q(0), fade_out=q(0), transform=None)],
        canvas=dict(width=WIDTH, height=HEIGHT), cadence=q(25), audio=dict(sample_rate=48000, channels=1))
    (work / 'Quantum Landscape.json').write_text(json.dumps(document, indent=2) + '\n')
    expected_rgb = bytes((10 + TARGET * 4, 60, 130)) * WIDTH * HEIGHT
    oracle = run(['ffmpeg', '-v', 'error', '-i', movie, '-map', '0:v', '-vf', f'select=eq(n\\,{TARGET})',
                  '-frames:v', '1', '-f', 'rawvideo', '-pix_fmt', 'rgb24', '-']).stdout
    assert oracle == expected_rgb, 'independent lossless source-picture oracle differs'
    (work / 'expected.rgb').write_bytes(oracle)
    expected_argb = bytes((130, 60, 10 + TARGET * 4, 255)) * WIDTH * HEIGHT
    (work / 'expected.argb').write_bytes(expected_argb)
    (work / 'fixture-proof.json').write_text(json.dumps(dict(command=[str(x) for x in encode],
        codec_video=probe['streams'][0]['codec_name'], codec_audio=probe['streams'][1]['codec_name'],
        target=TARGET, keyframes=[n for n, frame in enumerate(video) if frame['key_frame']],
        expected_argb_sha256=hashlib.sha256(expected_argb).hexdigest(), generated=True,
        field_project_available=False), indent=2) + '\n')
    return expected_argb, expected_rgb


def parse_report(raw, json_output):
    if json_output: return json.loads(raw)
    document = {}
    for line in raw.splitlines():
        if line == 'error:': document['error'] = {}; continue
        name, value = line.strip().split(': ', 1)
        (document['error'] if line.startswith('  ') else document)[name] = json.loads(value)
    return document


def exercise(cli, barrier, route, work, display, name, spelling, kind, json_output, expected_argb, expected_rgb):
    label = f'{spelling}-{kind}-{json_output}'
    case = work / label; case.mkdir()
    trace = case / 'events.ndjson'
    nr, nw = os.pipe()
    rr, rw = os.pipe()
    env = dict(os.environ, DISPLAY=name, SDL_VIDEO_DRIVER='x11', SDL_RENDER_DRIVER='software')
    for variable in ('SDL_AUDIODRIVER', 'SDL_AUDIO_DRIVER', 'SDL_AUDIO_DISK_OUTPUT_FILE',
                     'SDL_AUDIO_CHANNELS', 'SDL_AUDIO_FREQUENCY', 'SDL_AUDIO_FORMAT'):
        env.pop(variable, None)
    env[spelling] = 'dummy'
    env['XDG_CACHE_HOME'] = str(case / 'cache')
    env['PATH'] = str(cli.parent) + os.pathsep + env['PATH']
    if route == 'preload': env['LD_PRELOAD'] = str(barrier)
    env.update(FREEJ_TEST_SCREEN_TRACE=str(trace), FREEJ_TEST_PREPARATION_NOTIFY=str(nw),
               FREEJ_TEST_PREPARATION_RELEASE=str(rr), FREEJ_TEST_SCREEN_PRESENT_RELEASE=str(rr),
               FREEJ_TEST_SCREEN_WIDTH=str(WIDTH), FREEJ_TEST_SCREEN_HEIGHT=str(HEIGHT),
               FREEJ_TEST_SCREEN_TEXTURE=str(case / 'first-picture.argb'))
    limit = 8 if kind == 'progressing' else 3 if kind == 'stalled' else 0
    env['FREEJ_TEST_SCREEN_FRAME_LIMIT'] = str(limit)
    if kind == 'progressing' and not json_output:
        env.update(FREEJ_TEST_STARTUP_NOTIFY=str(nw), FREEJ_TEST_STARTUP_RELEASE=str(rr))
    command = ['freej' if route == 'preload' else str(barrier), 'edit', 'preview', 'Quantum Landscape.json', '--screen']
    if json_output: command += ['--json']
    (case / 'command.json').write_text(json.dumps(dict(command=command, cwd=str(work), spelling=spelling,
        value='dummy', route=route, kind=kind, json_output=json_output,
        other_audio_selection={key: env.get(key) for key in ('SDL_AUDIODRIVER', 'SDL_AUDIO_DRIVER')},
        trace=str(trace)), indent=2) + '\n')
    capture = Capture(False)
    stdout_path = case / 'stdout'
    start = time.monotonic()
    observations = dict(start=start, first_diagnostic=None, release_events=[], held_gates=0)
    pending = []
    released = 0
    killed = False
    expected_exit = 0

    def rows():
        if not trace.exists(): return []
        data = trace.read_text()
        return [json.loads(line) for line in data.splitlines(keepends=True) if line.endswith('\n')]

    def pump(timeout=.03):
        capture.read(timeout)
        if capture.data and observations['first_diagnostic'] is None:
            observations['first_diagnostic'] = time.monotonic()
        if select.select([nr], [], [], 0)[0]: pending.extend(os.read(nr, 65536))

    def until(predicate, seconds=12):
        deadline = time.monotonic() + seconds
        while not predicate():
            pump()
            assert process.poll() is None, (label, capture.data.decode(), stdout_path.read_text())
            assert time.monotonic() < deadline, (label, pending, capture.data.decode())

    def event(expected, seconds=12):
        until(lambda: bool(pending), seconds)
        actual = bytes((pending.pop(0),))
        assert actual == expected, (label, expected, actual, rows())
        observations['held_gates'] += expected in (b'P', b'D', b'V')

    def release():
        nonlocal released
        os.write(rw, b'G'); released += 1
        observations['release_events'].append(time.monotonic())

    def hold(seconds):
        deadline = time.monotonic() + seconds
        while time.monotonic() < deadline:
            pump(min(.03, max(0, deadline - time.monotonic())))
            assert process.poll() is None, capture.data.decode()

    with stdout_path.open('wb') as stdout, subprocess.Popen(command, cwd=work, env=env,
            stdout=stdout, stderr=capture.writer, pass_fds=(nw, rr)) as process:
        os.close(nw); os.close(rr); os.close(capture.writer)
        try:
            if kind == 'historical':
                # This spelling is observed as supplied. Native-backend failure
                # is retained; no other audio hint silently selects dummy.
                deadline = time.monotonic() + 10
                while b'V'[0] not in pending and process.poll() is None and time.monotonic() < deadline: pump()
                if process.poll() is not None:
                    expected_exit = 2
                elif b'V'[0] not in pending:
                    killed = True; process.kill(); process.wait(timeout=3)
                    expected_exit = process.returncode
                else:
                    pending.clear()
                    observations['held_gates'] += 1
            else:
                if kind == 'progressing' and not json_output:
                    event(b'P')
                    before = len(capture.data)
                    until(lambda: re.search(r'probing media[^\n]*\| working', capture.data[before:].decode()) is not None)
                    observations['pre_window_heartbeat'] = time.monotonic()
                    assert not any(row['event'] == 'window' for row in rows()), rows()
                    assert not select.select([nr], [], [], 0)[0] and not pending
                    assert stdout_path.read_bytes() == b''
                    release()
                event(b'W')
                for unit in range(1, limit + 1):
                    event(b'D')
                    if kind == 'stalled' and unit == limit:
                        before = len(capture.data)
                        pattern = rf'decoding picture[^\n]*\| working[^\n]*\| {limit-1} frames'
                        until(lambda: re.search(pattern, capture.data[before:].decode()) is not None)
                        observations['frozen_count_heartbeat'] = time.monotonic()
                        assert 'stall detected' not in capture.data.decode()
                        until(lambda: 'stall detected; settling admitted work' in capture.data.decode())
                        observations['expiry_received'] = time.monotonic()
                        assert stdout_path.read_bytes() == b'' and not any(row['event'] == 'presentation' for row in rows())
                        before = len(capture.data)
                        until(lambda: 'working' in capture.data[before:].decode() and 'settling admitted work' in capture.data[before:].decode())
                        release(); expected_exit = 3
                        break
                    hold(1.0 if kind == 'progressing' else .7)
                    release()
                if kind == 'progressing': event(b'V')
            if expected_exit == 0:
                trace_rows = rows()
                audio_open = [row for row in trace_rows if row['event'] == 'audio_open']
                assert audio_open and audio_open[-1]['opened'], trace_rows
                if spelling == 'SDL_AUDIO_DRIVER': assert audio_open[-1]['driver'] == 'dummy', trace_rows
                assert (case / 'first-picture.argb').read_bytes() == expected_argb
                window = next((window for window in display.windows() if display.window_title(window) == 'FreeJ'), None)
                assert window, trace_rows
                rgb, width, height = capture_window(display, window, case / 'first-picture.png')
                assert width == WIDTH and height == HEIGHT + 40, (width, height)
                assert rgb[:WIDTH * HEIGHT * 3] == expected_rgb, 'successfully presented picture differs from independent source oracle'
                key(display, window, ord('q'))
                release()
            if not killed:
                deadline = time.monotonic() + 4
                while process.poll() is None:
                    pump()
                    assert time.monotonic() < deadline, (label, capture.data.decode())
                assert process.wait(timeout=1) == expected_exit, (label, process.returncode, capture.data.decode())
            observations['settled'] = time.monotonic()
        finally:
            # Release every possibly admitted gate on failure, then bound child
            # cleanup. A cleanup kill is recorded, never a product stall claim.
            if process.poll() is None:
                try: os.write(rw, b'G' * (limit + 3))
                except OSError: pass
                try: process.wait(timeout=3)
                except subprocess.TimeoutExpired: killed = True; process.kill(); process.wait(timeout=3)
            os.close(rw); os.close(nr)
            if sys.exc_info()[0] is not None:
                (case / 'stderr').write_text(capture.finish())
                (case / 'failure.json').write_text(json.dumps(dict(observations, exit=process.returncode,
                    killed=killed, released=released, process_events=rows(), surviving_children=0), indent=2) + '\n')
    text = capture.finish()
    (case / 'stderr').write_text(text)
    trace_rows = rows()
    raw = stdout_path.read_text()
    if expected_exit == 3:
        expected = dict(ok=False, error=dict(code='internal_error', field='', message='composition preparation deadline exceeded'))
        assert parse_report(raw, json_output) == expected, raw
        assert 'configured budget 5000ms' in text and 'stream 0' in text and 'quantum.mkv' in text
        assert 'first picture presented' not in text and 'preparation settled ' in text
        assert observations['settled'] - observations['release_events'][-1] < 1
    elif expected_exit == 2:
        report = parse_report(raw, json_output)
        assert report['error']['code'] == 'playback_error' and report['error']['field'] == '/play', report
        assert 'initialize preview devices' in report['error']['message'] or 'open audio playback device' in report['error']['message']
    elif expected_exit == 0:
        assert raw == '' and text.count('Startup: first picture presented') == 1
        assert not any(row['event'] == 'decoded_unit_gate' for row in trace_rows) if kind == 'historical' else True
        if kind == 'progressing':
            gates = [row for row in trace_rows if row['event'] == 'decoded_unit_gate']
            present = next(row for row in trace_rows if row['event'] == 'presentation')
            assert len(gates) == limit and [row['returned_frames'] for row in gates] == list(range(1, limit + 1))
            assert present['monotonic'] - gates[0]['monotonic'] > 5
            counts = list(map(int, re.findall(r'decoding picture[^\n]*\| working[^\n]*\| (\d+) frames', text)))
            assert len(set(counts)) >= 3 and max(counts) >= 5, counts
    assert observations['first_diagnostic'] is not None
    assert released == observations['held_gates'], (label, released, observations['held_gates'])
    if kind != 'historical': assert not killed
    window_events = [row for row in trace_rows if row['event'] == 'window']
    if window_events: assert observations['first_diagnostic'] < window_events[0]['monotonic']
    actual_text = f'{spelling}=dummy freej edit preview "Quantum Landscape.json" --screen'
    observations.update(label=label, command=command, command_text=actual_text + (' --json' if json_output else ''),
        historical_command_text=COMMAND,
        cwd=str(work), spelling=spelling, injected_kind=kind, stdout_format='json' if json_output else 'default YAML',
        exit=process.returncode, killed=killed, driver_events=[row for row in trace_rows if row['event'].startswith('audio_')],
        process_events=trace_rows, released=released, surviving_children=0,
        generated_fixture=True, field_incident_cause='unknown', missing_output_scenario=False)
    (case / 'observation.json').write_text(json.dumps(observations, indent=2) + '\n')
    print(f'PASS {label}: exit={process.returncode}, actual driver events={observations["driver_events"]}', flush=True)
    return observations


def main():
    cli, barrier, route = sys.argv[1:]
    parent = os.environ.get('FREEJ_PREPARATION_EVIDENCE')
    temporary = Path(tempfile.mkdtemp(prefix='preparation-dummy-', dir=parent))
    success = False
    try:
        expected_argb, expected_rgb = fixture(temporary)
        validation = subprocess.run([cli, 'edit', 'validate', str(temporary / 'Quantum Landscape.json'), '--json'],
                                    capture_output=True, timeout=15)
        (temporary / 'validation.stdout').write_bytes(validation.stdout)
        (temporary / 'validation.stderr').write_bytes(validation.stderr)
        assert validation.returncode == 0 and json.loads(validation.stdout)['ok'], validation.stdout.decode()
        observations = []
        with x11(temporary, os.environ.copy()) as name:
            display = xlib['Display'](name)
            try:
                for spelling, kind, json_output in (
                    ('SDL_AUDIODRIVER', 'historical', False), ('SDL_AUDIODRIVER', 'historical', True),
                    ('SDL_AUDIO_DRIVER', 'progressing', False), ('SDL_AUDIO_DRIVER', 'progressing', True),
                    ('SDL_AUDIO_DRIVER', 'stalled', False), ('SDL_AUDIO_DRIVER', 'stalled', True)):
                    observations.append(exercise(Path(cli).resolve(), Path(barrier).resolve(), route, temporary,
                        display, name, spelling, kind, json_output, expected_argb, expected_rgb))
            finally: display.x.XCloseDisplay(display.ptr)
        (temporary / 'observations.json').write_text(json.dumps(observations, indent=2) + '\n')
        success = True
    finally:
        if parent:
            destination = Path(parent) / ('preparation-dummy-evidence' if success else 'preparation-dummy-failure-evidence')
            shutil.copytree(temporary, destination)
        shutil.rmtree(temporary)


if __name__ == '__main__': main()
