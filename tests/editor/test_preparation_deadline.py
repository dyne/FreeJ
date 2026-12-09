"""Verify the real screen error boundary while an opaque picture call settles."""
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
from keynote_fixture import create
from test_play import playback_environment, x11
from test_progress_rendering import Capture


def exercise(cli, barrier, route, work, display, json_output):
    label = 'json' if json_output else 'default'
    nr, nw = os.pipe()
    rr, rw = os.pipe()
    env = playback_environment(display, work / (label + '.raw'))
    env['XDG_CACHE_HOME'] = str(work / (label + '-cache'))
    if route == 'preload': env['LD_PRELOAD'] = str(barrier)
    env.update(FREEJ_TEST_PREPARATION_NOTIFY=str(nw), FREEJ_TEST_PREPARATION_RELEASE=str(rr))
    command = [str(barrier if route == 'inprocess' else cli), 'edit', 'play',
               str(work / 'fixture/opening.json'), '--pause-at', '00:00:00', '--timings']
    if json_output: command += ['--json']
    output = work / (label + '.stdout')
    capture = Capture(False)
    started = time.monotonic()
    events = {}
    released = False
    with output.open('wb') as stdout, subprocess.Popen(command, env=env, stdout=stdout,
            stderr=capture.writer, pass_fds=(nw, rr)) as process:
        os.close(nw); os.close(rr); os.close(capture.writer)
        try:
            for expected, name in ((b'W', 'window'), (b'D', 'opaque_picture_entered')):
                deadline = time.monotonic() + 15
                while not select.select([nr], [], [], .01)[0]:
                    capture.read(0)
                    assert process.poll() is None and time.monotonic() < deadline, capture.data.decode()
                assert os.read(nr, 1) == expected
                events[name] = time.monotonic() - started
            text = capture.until(lambda text: 'stall detected; settling admitted work' in text, process)
            events['expiry_diagnostic'] = time.monotonic() - started
            assert output.read_bytes() == b'' and 'first picture presented' not in text
            assert 'configured budget 5000ms' in text and 'stream 0' in text and 'keynote.mkv' in text
            assert 'last advance ' in text and 'request revision ' in text and '| elapsed ' in text
            before = len(capture.data)
            capture.until(lambda text: 'working' in text[before:] and 'settling admitted work' in text[before:], process)
            assert process.poll() is None, 'opaque call was abandoned before the release gate'
            release = time.monotonic()
            os.write(rw, b'G'); released = True
            while process.poll() is None:
                capture.read()
                assert time.monotonic() - release < 3, capture.data.decode()
            assert process.wait(timeout=1) == 3
            events['release_to_settle'] = time.monotonic() - release
            events['settled'] = time.monotonic() - started
        finally:
            if not released:
                try: os.write(rw, b'G')
                except OSError: pass
            os.close(rw); os.close(nr)
            if process.poll() is None:
                try: process.wait(timeout=3)
                except subprocess.TimeoutExpired: process.kill(); process.wait(timeout=3)
    text = capture.finish()
    (work / (label + '.stderr')).write_text(text)
    raw = output.read_text()
    expected = dict(ok=False, error=dict(code='internal_error', field='', message='composition preparation deadline exceeded'))
    if json_output: assert json.loads(raw) == expected, raw
    else:
        assert raw == ('error:\n  code: "internal_error"\n  field: ""\n'
                       '  message: "composition preparation deadline exceeded"\nok: false\n'), raw
    assert 'preparation settled ' in text and 'first picture presented' not in text
    assert events['window'] <= events['opaque_picture_entered'] < events['expiry_diagnostic'] < events['settled']
    events.update(command=command, exit=3, gate_released=True, surviving_children=0,
                  note='Opaque test wrapper returns only on release; no forced interruption claim')
    (work / (label + '.json')).write_text(json.dumps(events, indent=2) + '\n')
    print(f'PASS real play deadline {label}: early expiry diagnostic, held call retained, compatible error and bounded settlement after release')


def main():
    cli, barrier, route = sys.argv[1:]
    parent = os.environ.get('FREEJ_PREPARATION_EVIDENCE')
    with tempfile.TemporaryDirectory(prefix='preparation-deadline-', dir=parent) as temporary:
        work = Path(temporary)
        create(work / 'fixture')
        project = work / 'fixture/opening.json'
        document = json.loads(project.read_text())
        document['titles'] = []
        for clip in document['clips']: clip['at'] = dict(num=0, den=1)
        project.write_text(json.dumps(document))
        with x11(work, os.environ.copy()) as display:
            for mode in (False, True): exercise(Path(cli), Path(barrier), route, work, display, mode)
        if parent: shutil.copytree(work, Path(parent) / 'preparation-deadline-evidence')


if __name__ == '__main__': main()
