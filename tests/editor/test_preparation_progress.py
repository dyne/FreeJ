"""Read live stderr while real inline/parallel preparations are held opaque."""
import json
import os
from pathlib import Path
import re
import select
import subprocess
import sys
import tempfile
import time


def run(driver, workers, fail, root):
    inputs = [os.pipe(), os.pipe()]
    nr, nw = os.pipe()
    start = time.monotonic()
    text = b''
    notices = b''
    seen = []
    times = {}
    released = set()
    command = [str(driver), str(workers), str(inputs[0][0]), str(inputs[1][0]), str(nw)]
    process = subprocess.Popen(command, stdout=subprocess.PIPE, stderr=subprocess.PIPE,
                               pass_fds=(inputs[0][0], inputs[1][0], nw))
    for reader, _ in inputs: os.close(reader)
    os.close(nw)

    def pump(timeout=.05):
        nonlocal text, notices
        ready, _, _ = select.select([process.stderr, nr], [], [], timeout)
        for fd in ready:
            data = os.read(fd if isinstance(fd, int) else fd.fileno(), 65536)
            if fd == nr:
                notices += data
                while b'\n' in notices:
                    line, notices = notices.split(b'\n', 1)
                    seen.append(line.decode())
                    times.setdefault(line.decode(), time.monotonic() - start)
            else: text += data

    def until(predicate, waiting=None):
        deadline = time.monotonic() + 6
        while not predicate():
            pump()
            if waiting: waiting()
            assert process.poll() is None, (seen, text.decode())
            assert time.monotonic() < deadline, (seen, text.decode())

    def send(index, value): os.write(inputs[index][1], value.encode())
    try:
        until(lambda: all(f'{i}E' in seen for i in range(workers)))
        # A heartbeat must be read while the operation cannot return, before any
        # decoded units. Completed resolve/reset work may be the retained prior
        # advance. This establishes the actual occupied worker-gate precondition.
        until(lambda: all(re.search(rf'controlled decode {i}[^\n]*\| working[^\n]*\| 0 frames[^\n]*last advance ', text.decode())
                          for i in range(workers)))
        times['first_heartbeat'] = time.monotonic() - start
        assert all(f'{i}R' not in seen for i in range(workers))
        send(0, 'a'); until(lambda: '0A1' in seen)
        if workers == 2:
            send(1, 'a'); until(lambda: '1A1' in seen)
        before = len(text)
        # Same count and a changed label cannot reset last-advance age. In the
        # parallel case source 1 really progresses while source 0 stays frozen.
        send(0, 'p'); until(lambda: '0P' in seen)
        if workers == 2:
            send(1, 'a'); until(lambda: '1A2' in seen)
        next_advance = time.monotonic() + .35

        def advance_sibling():
            nonlocal next_advance
            if workers == 2 and time.monotonic() >= next_advance:
                send(1, 'a')
                next_advance = time.monotonic() + .35

        until(lambda: re.search(r'controlled decode 0[^\n]*\| working[^\n]*last advance ([2-9][0-9]*\.[0-9])s ago',
                                text[before:].decode()) is not None, advance_sibling)
        ages = re.findall(r'controlled decode 0[^\n]*\| working[^\n]*last advance ([0-9.]+)s ago', text.decode())
        assert max(map(float, ages)) >= 2
        if workers == 2:
            assert re.search(r'controlled decode 1[^\n]*\| working[^\n]*last advance 0\.[0-9]s ago', text.decode())
            assert any(line.startswith('1A') and int(line[2:]) >= 4 for line in seen), seen
        assert 'request revision 7 epoch 9 frame 0' in text.decode()
        for i in range(workers):
            assert re.search(rf'worker-{i}.mov[^\n]*\| stream {i+2}', text.decode())
        assert 'advance monotonic ' in text.decode()
        if fail:
            send(0, 'f')
            until(lambda: '0F' in seen)
            before_settle = len(text)
            until(lambda: re.search(r'controlled decode 1[^\n]*\| working', text[before_settle:].decode()) is not None)
            assert process.poll() is None and '1R' not in seen, 'evaluate returned before opaque worker settled'
            send(1, 'r'); released.add(1)
        else:
            for i in range(workers): send(i, 'r'); released.add(i)
            until(lambda: 'PRESENTED' in seen)
            before_quiet = len(text)
            # Occupy the screen caller after presentation: no steady-state
            # heartbeat, duplicate presentation or observer shutdown traffic.
            quiet_until = time.monotonic() + 1.2
            while time.monotonic() < quiet_until: pump()
            assert len(text) == before_quiet, text[before_quiet:].decode()
            send(0, 'q')
        deadline = time.monotonic() + 4
        while process.poll() is None:
            pump()
            assert time.monotonic() < deadline, text.decode()
        pump(0)
        output = process.stdout.read()
        text += process.stderr.read()
        assert process.returncode == (3 if fail else 0), text.decode()
        if not fail: assert json.loads(output) == dict(ok=True, workers=workers)
        else: assert output == b''
        assert text.count(b'first picture presented') == (0 if fail else 1)
        lines = [line for line in text.decode().splitlines() if '| working |' in line and 'controlled decode' in line]
        assert 3*workers <= len(lines) <= 7*workers, lines
        assert all(line.startswith('Startup: ') for line in lines), lines
        if fail: assert b'injected opaque failure' in text and b'| failed |' in text
        for i in released: assert f'{i}R' in seen, seen
        times['settled'] = time.monotonic() - start
        result = dict(command=command, workers=workers, fail=fail, exit=process.returncode,
                      events=times, heartbeat_lines=len(lines), released=sorted(released),
                      surviving_jobs=0, cleanup='all descriptors closed; process waited')
        label = f'workers-{workers}-fail-{fail}'
        (root / (label + '.stderr')).write_bytes(text)
        (root / (label + '.stdout')).write_bytes(output)
        (root / (label + '.json')).write_text(json.dumps(result, indent=2) + '\n')
        print(f'PASS workers={workers} fail={fail}: live opaque heartbeats, unchanged-count age, exact pixels, joined cleanup')
        return result
    finally:
        # Every admitted gate has a release even on assertion failure. Killing
        # an injected test process is a last cleanup bound, never a product claim.
        for index, (_, writer) in enumerate(inputs):
            try: os.write(writer, b'rq')
            except OSError: pass
            os.close(writer)
        try: process.wait(timeout=3)
        except subprocess.TimeoutExpired: process.kill(); process.wait(timeout=3)
        os.close(nr)


def main():
    driver = Path(sys.argv[1]).resolve()
    parent = os.environ.get('FREEJ_PREPARATION_EVIDENCE')
    with tempfile.TemporaryDirectory(prefix='preparation-progress-', dir=parent) as temporary:
        root = Path(temporary)
        results = [run(driver, workers, fail, root) for workers, fail in ((1, False), (2, False), (2, True))]
        if parent:
            import shutil
            destination = Path(parent) / 'preparation-progress-evidence'
            shutil.copytree(root, destination)
            (destination / 'results.json').write_text(json.dumps(results, indent=2) + '\n')


if __name__ == '__main__': main()
