"""Exercise actual decode-loop progress through pipes and pseudo-terminals."""
import errno
import json
import os
from pathlib import Path
import pty
import re
import select
import subprocess
import sys
import tempfile
import time

sys.dont_write_bytecode = True
from keynote_fixture import create
from test_play import await_title, key, playback_environment, x11, xlib
from test_play_startup import counters


class Capture:
    def __init__(self, terminal):
        self.reader, self.writer = pty.openpty() if terminal else os.pipe()
        self.data = b''
        self.closed = False
        os.set_blocking(self.reader, False)

    def read(self, timeout=.05):
        if self.closed or not select.select([self.reader], [], [], timeout)[0]: return
        try: chunk = os.read(self.reader, 65536)
        except OSError as error:
            if error.errno == errno.EIO: chunk = b''
            else: raise
        self.data += chunk
        if not chunk: self.closed = True

    def until(self, condition, process):
        deadline = time.monotonic() + 10
        while time.monotonic() < deadline:
            self.read()
            if condition(self.data.decode()): return self.data.decode()
            assert process.poll() is None, self.data.decode()
        raise AssertionError(self.data.decode())

    def finish(self):
        deadline = time.monotonic() + 5
        while not self.closed and time.monotonic() < deadline: self.read()
        assert self.closed, 'stderr writer remained open after child settlement'
        os.close(self.reader)
        return self.data.decode()


def controlled_driver(driver, terminal, work):
    capture = Capture(terminal)
    started = time.monotonic()
    with subprocess.Popen([str(driver)], stdout=subprocess.PIPE, stderr=capture.writer) as process:
        os.close(capture.writer)
        try:
            while process.poll() is None: capture.read()
            output = process.stdout.read()
            assert process.wait(timeout=5) == 0
        finally:
            if process.poll() is None: process.kill(); process.wait(timeout=5)
    text = capture.finish()
    elapsed = time.monotonic() - started
    assert json.loads(output) == {'ok': True, 'cases': 5}
    assert text.endswith('\n') and 'nan' not in text.lower()
    working = re.findall(r'trusted total[^\n]*?\| working[^\n]*?\| (\d+)/1000 bytes', text)
    assert 1 <= len(working) <= (6 if terminal else 2), (terminal, elapsed, working)
    assert list(map(int, working)) == sorted(set(map(int, working)))
    assert '1000/1000 bytes' in text and '2 frames | source 5762.200s' in text
    assert '4 frames | source 3.000s | total unavailable' in text
    assert '2 frames | source 3.000s | total unavailable' in text
    assert '0/0 bytes' in text
    if terminal:
        assert '\r\x1b[2K' in text and '100%' in text
        assert len(set(re.findall(r'\[([#-]{20})\]', text))) >= 2
    else:
        assert '\r' not in text and '\x1b' not in text and '%' not in text
    for label in ('unknown total', 'contradicted total', 'unfinished total'):
        final = next(row for row in text.split('\n') if label in row and '| done |' in row)
        assert '%' not in final and '/' not in final, final
    (work / f'controlled-{terminal}.stderr').write_text(text)
    (work / f'controlled-{terminal}.stdout').write_bytes(output)
    print(f'PASS controlled rendering terminal={terminal}, rate-limited updates={len(working)}, five total/short-work cases', flush=True)
    return dict(terminal=terminal, elapsed=elapsed, updates=len(working), cases=5)


def actual(cli, barrier, route, terminal, kind, work, display, name, project):
    label = f'actual-{terminal}-{kind}'
    env = playback_environment(name, work / (label + '.raw'))
    env['XDG_CACHE_HOME'] = str(work / (label + '-cache'))
    if route == 'preload': env['LD_PRELOAD'] = str(barrier)
    nr, nw = os.pipe()
    rr, rw = os.pipe()
    env.update(FREEJ_TEST_WORK_KIND=kind, FREEJ_TEST_WORK_NOTIFY=str(nw), FREEJ_TEST_WORK_RELEASE=str(rr))
    command = [str(barrier if route == 'inprocess' else cli), 'edit', 'play', str(project),
               '--pause-at', '00:00:00', '--timings', '--json']
    capture = Capture(terminal)
    output = work / (label + '.stdout')
    released = 0
    seen = []
    unit = {'video': 'frames', 'audio': 'decoded samples', 'hash': 'bytes'}[kind]
    phase = {'video': 'building video index', 'audio': 'preparing source audio', 'hash': 'hashing source'}[kind]
    pattern = re.compile(phase + r' \| keynote.mkv \| working[^\n]*?\| (\d+)(?:/\d+)? ' + unit)
    with output.open('wb') as stdout, subprocess.Popen(command, env=env, stdout=stdout,
            stderr=capture.writer, pass_fds=(nw, rr)) as process:
        os.close(nw); os.close(rr); os.close(capture.writer)
        try:
            for gate in (1, 2):
                deadline = time.monotonic() + 15
                while not select.select([nr], [], [], .01)[0]:
                    capture.read(0)
                    assert process.poll() is None and time.monotonic() < deadline, capture.data.decode()
                assert os.read(nr, 1) == str(gate).encode()
                before = len(capture.data)
                text = capture.until(lambda text: pattern.search(text[before:]) is not None, process)
                count = int(pattern.findall(text)[-1])
                assert count > (seen[-1] if seen else 0), (kind, seen, count)
                seen.append(count)
                assert 'Startup: first picture presented' not in text
                os.write(rw, b'G'); released += 1
            capture.until(lambda text: 'Startup: first picture presented' in text, process)
            window = await_title(display, process, 'Sequence 00:00:00.000', 'Paused')
            key(display, window, ord('q'))
            deadline = time.monotonic() + 5
            while process.poll() is None and time.monotonic() < deadline: capture.read()
            assert process.wait(timeout=5) == 0
        finally:
            if process.poll() is None:
                try: os.write(rw, b'G' * (2-released))
                except BrokenPipeError: pass
                process.terminate()
                try: process.wait(timeout=5)
                except subprocess.TimeoutExpired: process.kill(); process.wait(timeout=5)
            os.close(nr); os.close(rw)
    text = capture.finish()
    (work / (label + '.stderr')).write_text(text)
    assert output.read_bytes() == b'' and text.endswith('\n')
    assert '/proc/self/fd/' not in text and 'ETA' not in text
    assert 2 <= len(pattern.findall(text)) <= 12
    for row in text.split('\n'):
        if phase in row and kind != 'hash': assert '%' not in row, row
    size = project.with_name('keynote.mkv').stat().st_size
    assert f'{size}/{size} bytes' in text
    stats = counters(text.replace('\r\n', '\n'), 'play_profile ')[0]
    if kind == 'video': assert stats['index_frames'] > seen[-1]
    elif kind == 'audio': assert stats['audio_samples'] >= seen[-1]
    else:
        assert seen == [65536, 655360] and stats['hash_bytes'] >= size
        if terminal:
            assert len(set(re.findall(r'hashing source[^\n]*?\[([#-]{20})\]', text))) >= 2
    if kind == 'audio':
        # This 1.3-second trim still validates actual decoder work on the whole
        # twelve-second source; it must not claim trim samples as its total.
        assert stats['audio_samples'] > 48000 * 1.3
        assert 'source 5762.' in text
    if terminal: assert '\r\x1b[2K' in text
    else: assert '\r' not in text and '\x1b' not in text
    print(f'PASS actual {kind} loop terminal={terminal}, held counts={seen}, gates released/process settled', flush=True)
    return dict(terminal=terminal, kind=kind, command=command, counts=seen, gates_released=released,
                settled=process.poll() is not None, exit=process.returncode, stats=stats)


def main():
    cli, driver, barrier = map(lambda value: Path(value).resolve(), sys.argv[1:4])
    route = sys.argv[4]
    with tempfile.TemporaryDirectory(prefix='edit-progress-rendering-') as scratch:
        work = Path(os.environ.get('FREEJ_RENDERING_EVIDENCE_DIR', scratch))
        work.mkdir(parents=True, exist_ok=True)
        create(work / 'fixture')
        project = work / 'fixture/opening.json'
        doc = json.loads(project.read_text())
        doc['titles'] = []
        for clip in doc['clips']:
            clip['at'] = {'num': 0, 'den': 1}
            clip['range']['start'] = {'num': 28811, 'den': 5}
            clip['range']['end'] = {'num': 11527, 'den': 2}
        project.write_text(json.dumps(doc))
        observations = [controlled_driver(driver, terminal, work) for terminal in (False, True)]
        with x11(work, os.environ.copy()) as name:
            display = xlib['Display'](name)
            try:
                for terminal in (False, True):
                    for kind in ('hash', 'video', 'audio'):
                        observations.append(actual(cli, barrier, route, terminal, kind, work, display, name, project))
            finally: display.x.XCloseDisplay(display.ptr)
        (work / 'observations.json').write_text(json.dumps(observations, indent=2) + '\n')


if __name__ == '__main__': main()
