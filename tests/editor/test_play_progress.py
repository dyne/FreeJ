"""Observe interactive phase feedback while a real backend operation is held."""
import json
import os
from pathlib import Path
import select
import subprocess
import sys
import tempfile
import time

sys.dont_write_bytecode = True
from keynote_fixture import create
from test_play import await_title, key, playback_environment, x11, xlib


def wait_text(path, text, process):
    deadline = time.monotonic() + 15
    while time.monotonic() < deadline:
        value = path.read_text()
        if text in value:
            return value
        assert process.poll() is None, value
        time.sleep(.01)
    raise AssertionError((text, path.read_text()))


def exercise(cli, barrier, route, work):
    create(work / 'fixture')
    project = work / 'fixture/opening.json'
    original = json.loads(project.read_text())
    original['titles'] = []
    for clip in original['clips']:
        clip['at'] = {'num': 0, 'den': 1}
    project.write_text(json.dumps(original))
    patch = project.with_name('patch.json')
    patch.write_text(json.dumps({'format': 'freej-edit-patch', 'version': 1, 'expected_revision': 1,
                                'operations': [{'op': 'set_track_mix', 'track': 'sound', 'value': {'gain': .5}}]}))
    observations = []
    with x11(work, os.environ.copy()) as name:
        display = xlib['Display'](name)
        try:
            for verb, warm, failure, proposal in (
                    ('play', False, False, False), ('play', True, False, False),
                    ('preview', False, False, False), ('preview', True, False, False),
                    ('preview', False, True, True)):
                label = f'{verb}-{warm}-{failure}'
                command = [str(barrier if route == 'inprocess' else cli), 'edit', verb, str(project)]
                if verb == 'preview': command += ['--screen']
                if proposal: command += ['--proposal', str(patch)]
                command += ['--pause-at', '00:00:00', '--json']
                env = playback_environment(name, work / (label + '.raw'))
                env['XDG_CACHE_HOME'] = str(work / (verb + '-cache'))
                if route == 'preload': env['LD_PRELOAD'] = str(barrier)
                notify_r, notify_w = os.pipe()
                release_r, release_w = os.pipe()
                env.update(FREEJ_TEST_STARTUP_NOTIFY=str(notify_w), FREEJ_TEST_STARTUP_RELEASE=str(release_r))
                if failure: env['FREEJ_TEST_STARTUP_FAIL'] = '1'
                log, output = work / (label + '.stderr'), work / (label + '.stdout')
                released = False
                with log.open('wb') as err, output.open('wb') as out, subprocess.Popen(
                        command, env=env, stdout=out, stderr=err, pass_fds=(notify_w, release_r)) as process:
                    os.close(notify_w); os.close(release_r)
                    try:
                        assert select.select([notify_r], [], [], 15)[0], log.read_text()
                        assert os.read(notify_r, 1) == b'P'
                        held = wait_text(log, '| working | elapsed', process)
                        assert held.startswith('Startup: preparing proposal' if proposal else 'Startup: loading project'), held
                        assert 'probing media | keynote.mkv | starting' in held
                        assert 'first picture presented' not in held and output.read_bytes() == b''
                        assert '/proc/self/fd/' not in held
                        os.write(release_w, b'G'); released = True
                        if failure:
                            assert process.wait(timeout=10) == 2
                            report = json.loads(output.read_bytes())
                            assert not report['ok'] and report['error']['code'] == 'media_error', report
                            assert 'first picture presented' not in log.read_text()
                            assert '| failed | elapsed' in log.read_text()
                        else:
                            window = await_title(display, process, 'Sequence 00:00:00.000', 'Paused')
                            text = wait_text(log, 'Startup: first picture presented', process)
                            assert text.count('Startup: first picture presented') == 1
                            phase = ('building video index to playback position' if verb == 'preview'
                                     else 'building video index')
                            assert (f'{phase} | keynote.mkv | starting' in text) is not warm, text
                            assert ('video index cache hit | disk | keynote.mkv' in text) is warm, text
                            if verb == 'play':
                                assert 'preparing source audio | keynote.mkv' in text
                            elif warm:
                                assert 'Preview audio index cache hit | keynote.mkv' in text
                            else:
                                wait_text(log, 'Preview video index saved | keynote.mkv', process)
                                wait_text(log, 'Preview audio index saved | keynote.mkv', process)
                            assert 'opening output | starting' in text and 'preparing first picture | starting' in text
                            key(display, window, 0xff53)
                            await_title(display, process, 'Sequence 00:00:00.040', 'Paused')
                            project.write_text(json.dumps(dict(original, revision=2)))
                            key(display, window, ord('r'))
                            await_title(display, process, 'Reloaded revision 2')
                            text = wait_text(log, 'Startup: reload picture presented', process)
                            assert 'video index cache hit | memory | keynote.mkv | retained reload' in text
                            project.write_text('{')
                            key(display, window, ord('r'))
                            await_title(display, process, 'Reload failed:')
                            key(display, window, ord('q'))
                            assert process.wait(timeout=5) == 0
                            text = log.read_text()
                            assert text.count('Startup: first picture presented') == 1
                            assert text.count('Startup: reload picture presented') == 1
                            assert output.read_bytes() == b''
                    finally:
                        if not released and process.poll() is None:
                            try: os.write(release_w, b'G')
                            except BrokenPipeError: pass
                        if process.poll() is None: process.terminate()
                        try: process.wait(timeout=5)
                        except subprocess.TimeoutExpired: process.kill(); process.wait(timeout=5)
                        os.close(release_w); os.close(notify_r)
                project.write_text(json.dumps(original))
                observations.append(dict(label=label, command=command, released=released,
                                         settled=process.poll() is not None, exit=process.returncode))
                print('PASS phase feedback ' + label, flush=True)
        finally:
            display.x.XCloseDisplay(display.ptr)
    (work / 'observations.json').write_text(json.dumps(observations, indent=2) + '\n')
    print('PASS all owned gates released and processes settled', flush=True)


if __name__ == '__main__':
    cli, barrier = map(lambda value: Path(value).resolve(), sys.argv[1:3])
    route = sys.argv[3]
    with tempfile.TemporaryDirectory(prefix='edit-play-progress-') as scratch:
        work = Path(os.environ.get('FREEJ_PROGRESS_EVIDENCE_DIR', scratch))
        work.mkdir(parents=True, exist_ok=True)
        exercise(cli, barrier, route, work)
