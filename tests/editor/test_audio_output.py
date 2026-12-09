"""Real SDL backend failures remain audio-only on both screen entry points."""
import copy
import hashlib
import json
import os
from pathlib import Path
import select
import shutil
import subprocess
import sys
import tempfile
import time

sys.dont_write_bytecode = True
from test_preparation_dummy_screen import fixture, parse_report, WIDTH, HEIGHT
from test_play import await_title, capture_window, key, x11, xlib


def events(path):
    return [json.loads(line) for line in path.read_text().splitlines()] if path.exists() else []


def launch(cli, barrier, route, work, case, display_name, command, backend):
    env = dict(os.environ, DISPLAY=display_name, SDL_VIDEO_DRIVER='x11', SDL_RENDER_DRIVER='software',
        SDL_AUDIO_DRIVER='freej-unavailable-test-backend' if backend == 'unavailable' else 'disk',
        SDL_AUDIO_DISK_OUTPUT_FILE=str(case / ('missing/output.raw' if backend == 'open-failure' else 'output.raw')),
        XDG_CACHE_HOME=str(case / 'cache'), FREEJ_TEST_SCREEN_TRACE=str(case / 'events.ndjson'),
        FREEJ_TEST_SCREEN_WIDTH=str(WIDTH), FREEJ_TEST_SCREEN_HEIGHT=str(HEIGHT),
        FREEJ_TEST_SCREEN_TEXTURE=str(case / 'first-picture.argb'))
    env.pop('SDL_AUDIODRIVER', None)
    if route == 'preload': env['LD_PRELOAD'] = str(barrier)
    executable = cli if route == 'preload' else barrier
    return env, [str(executable), 'edit', *command]


def screen_case(cli, barrier, route, work, display, name, entry, backend, silent=False):
    label = f'{entry}-{backend}' + ('-silent' if silent else '')
    case = work / label; case.mkdir()
    document = json.loads((work / 'Quantum Landscape.json').read_text())
    if silent: document['clips'] = document['clips'][:1]  # unused audio track remains
    project = case / 'project.json'
    document['assets'][0]['path'] = '../quantum.mkv'
    project.write_text(json.dumps(document))
    command = [entry, str(project)] + (['--screen'] if entry == 'preview' else []) + ['--pause-at', '00:00:00', '--timings']
    json_output = backend == 'open-failure'
    if json_output: command += ['--json']
    env, command = launch(cli, barrier, route, work, case, name, command, backend)
    nr, nw = os.pipe(); rr, rw = os.pipe()
    env.update(FREEJ_TEST_STARTUP_NOTIFY=str(nw), FREEJ_TEST_STARTUP_RELEASE=str(rr))
    released = False; process = None
    try:
        with (case / 'stdout').open('wb') as stdout, (case / 'stderr').open('wb') as stderr:
            process = subprocess.Popen(command, cwd=work, env=env, stdout=stdout, stderr=stderr, pass_fds=(nw, rr))
            os.close(nw); nw = None; os.close(rr); rr = None
            ready, _, _ = select.select([nr], [], [], 10)
            assert ready and os.read(nr, 1) == b'P', (label, process.poll(), (case / 'stderr').read_text())
            rows = events(case / 'events.ndjson')
            text = (case / 'stderr').read_text()
            assert not any(row['event'] == 'window' for row in rows), rows
            if silent:
                assert not any(row['event'].startswith('audio_') for row in rows), rows
                assert 'FreeJ warning:' not in text, text
            else:
                assert text.count('FreeJ warning:') == 1 and 'Playing without sound' in text and 'reload (R)' in text, text
                init = next(row for row in rows if row['event'] == 'audio_init')
                probe = next(row for row in rows if row['event'] == 'pre_window_gate')
                assert init['monotonic'] < probe['monotonic']
                if backend == 'open-failure':
                    assert init['ok'] and init['driver'] == 'disk', rows
                    opened = next(row for row in rows if row['event'] == 'audio_open')
                    assert not opened['opened'] and opened['monotonic'] < probe['monotonic'], rows
                    assert any(row['event'] == 'audio_quit' for row in rows), rows
                else:
                    assert not init['ok'] and not any(row['event'] == 'audio_open' for row in rows), rows
            os.write(rw, b'G'); released = True
            window = await_title(display, process, 'Sequence 00:00:00.000', 'Paused')
            rgb, width, height = capture_window(display, window, case / 'picture.png')
            assert width == WIDTH and height - 40 == HEIGHT, (width, height)
            assert bytes(rgb[:WIDTH * HEIGHT * 3]) == (work / 'expected.rgb').read_bytes(), label
            assert (case / 'first-picture.argb').read_bytes() == (work / 'expected.argb').read_bytes(), label
            # Same failure episode retries on reload without warning spam.
            for revision in (2, 3):
                document['revision'] = revision
                if revision == 3: document['audio']['sample_rate'] = 44100
                project.write_text(json.dumps(document))
                key(display, window, ord('r'))
                window = await_title(display, process, f'Reloaded revision {revision}', 'Paused')
            if backend == 'open-failure' and not silent:
                # Restore output, then close it with a video-only reload before
                # losing the destination. SDL otherwise reuses its open device.
                (case / 'missing').mkdir()
                document['revision'] = 4; project.write_text(json.dumps(document))
                key(display, window, ord('r'))
                window = await_title(display, process, 'Reloaded revision 4', 'Paused')
                audio_clip = document['clips'].pop()
                document['revision'] = 5
                project.write_text(json.dumps(document))
                key(display, window, ord('r'))
                window = await_title(display, process, 'Reloaded revision 5', 'Paused')
                (case / 'missing/output.raw').unlink(); (case / 'missing').rmdir()
                document['clips'].append(audio_clip)
                document['revision'] = 6; document['audio']['sample_rate'] = 48000
                project.write_text(json.dumps(document))
                key(display, window, ord('r'))
                window = await_title(display, process, 'Reloaded revision 6', 'Paused')
            key(display, window, ord('q'))
            assert process.wait(timeout=10) == 0, (case / 'stderr').read_text()
        assert (case / 'stdout').read_text() == ''
        text = (case / 'stderr').read_text()
        assert text.count('FreeJ warning:') == (0 if silent else 2 if backend == 'open-failure' else 1), text
        assert text.count('Startup: first picture presented') == 1
        rows = events(case / 'events.ndjson')
        assert sum(row['event'] == 'audio_init' for row in rows) == (0 if silent else 5 if backend == 'open-failure' else 3), rows
        if backend == 'open-failure' and not silent:
            assert [row['opened'] for row in rows if row['event'] == 'audio_open'] == [False,False,False,True,False], rows
            assert sum(row['event'] == 'audio_destroy' for row in rows) == 1, rows
            assert sum(row['event'] == 'audio_quit' for row in rows) == 5, rows
        observation = dict(label=label, command=command, backend=backend, json_output=json_output,
            exit=process.returncode, first_picture_sha256=hashlib.sha256(bytes(rgb[:WIDTH*HEIGHT*3])).hexdigest(),
            warning_count=text.count('FreeJ warning:'), early_probe_gate=True, released=True,
            surviving_children=0, events=rows, source='real SDL backend; hook observes only')
        (case / 'observation.json').write_text(json.dumps(observation, indent=2) + '\n')
        return observation
    finally:
        if not released:
            try: os.write(rw, b'G')
            except OSError: pass
        if process and process.poll() is None:
            process.terminate()
            try: process.wait(timeout=5)
            except subprocess.TimeoutExpired: process.kill(); process.wait(timeout=5)
        for descriptor in (nr, nw, rr, rw):
            if descriptor is not None: os.close(descriptor)


def error_cases(cli, barrier, route, work, display_name):
    observations = []
    base = json.loads((work / 'Quantum Landscape.json').read_text())
    for kind in ('video-driver', 'unreadable-asset', 'malformed-project', 'invalid-audio-format'):
        for entry in ('play', 'preview'):
            for json_output in (False, True):
                case = work / f'{entry}-{kind}-{json_output}'; case.mkdir()
                document = copy.deepcopy(base); document['assets'][0]['path'] = '../quantum.mkv'
                if kind == 'unreadable-asset': document['assets'][0]['path'] = 'absent.mkv'
                if kind == 'invalid-audio-format': document['audio']['channels'] = 0
                project = case / 'project.json'
                project.write_text('{' if kind == 'malformed-project' else json.dumps(document))
                command = [entry, str(project)] + (['--screen'] if entry == 'preview' else [])
                if json_output: command += ['--json']
                env, command = launch(cli, barrier, route, work, case, display_name, command, 'disk')
                if kind == 'video-driver': env['SDL_VIDEO_DRIVER'] = 'freej-unavailable-test-backend'
                result = subprocess.run(command, cwd=work, env=env, capture_output=True, timeout=15)
                (case / 'stdout').write_bytes(result.stdout); (case / 'stderr').write_bytes(result.stderr)
                report = parse_report(result.stdout.decode(), json_output)
                assert report['ok'] is False
                if kind == 'video-driver':
                    assert result.returncode == 2, (result.returncode, report)
                    assert report['error']['code'] == 'playback_error' and report['error']['field'] == '/play', report
                    assert 'initialize preview devices' in report['error']['message']
                else:
                    reference = subprocess.run([cli, 'edit', 'validate', project, '--json'], cwd=work,
                        env=env, capture_output=True, timeout=15)
                    assert reference.returncode in (2, 3) and result.returncode == reference.returncode
                    assert report == json.loads(reference.stdout), (kind, report, reference.stdout)
                assert 'first picture presented' not in result.stderr.decode() and 'FreeJ warning:' not in result.stderr.decode()
                rows = events(case / 'events.ndjson')
                if kind == 'video-driver':
                    assert any(row['event'] == 'audio_open' and row['opened'] for row in rows), rows
                    assert sum(row['event'] == 'audio_destroy' for row in rows) == 1, rows
                    assert any(row['event'] == 'audio_quit' for row in rows), rows
                if kind in ('malformed-project', 'invalid-audio-format'):
                    assert not any(row['event'].startswith('audio_') for row in rows), rows
                observations.append(dict(kind=kind, entry=entry, json_output=json_output,
                    command=command, exit=result.returncode, error=report['error'], events=rows, surviving_children=0))
    return observations


def main():
    cli, barrier, route = sys.argv[1:]
    cli, barrier = Path(cli).resolve(), Path(barrier).resolve()
    parent = os.environ.get('FREEJ_PREPARATION_EVIDENCE')
    work = Path(tempfile.mkdtemp(prefix='audio-output-', dir=parent))
    success = False
    try:
        fixture(work)
        observations = []
        with x11(work, os.environ.copy()) as name:
            display = xlib['Display'](name)
            try:
                for entry in ('play', 'preview'):
                    for backend in ('unavailable', 'open-failure'):
                        observations.append(screen_case(cli, barrier, route, work, display, name, entry, backend))
                    observations.append(screen_case(cli, barrier, route, work, display, name, entry, 'unavailable', True))
                observations += error_cases(cli, barrier, route, work, name)
            finally: display.x.XCloseDisplay(display.ptr)
        (work / 'observations.json').write_text(json.dumps(observations, indent=2) + '\n')
        print(f'PASS audio output: {len(observations)} real-backend cases; both entry points; all children settled', flush=True)
        success = True
    finally:
        if parent:
            shutil.copytree(work, Path(parent) / ('audio-output-evidence' if success else 'audio-output-failure-evidence'))
        shutil.rmtree(work)


if __name__ == '__main__': main()
