"""Reject a same-PTS rewrite of the pinned source after a verified disk hit."""
import hashlib
import json
import os
from pathlib import Path
import select
import shutil
import subprocess
import sys
import tempfile

sys.dont_write_bytecode = True
from keynote_fixture import create
from test_play import await_title, key, playback_environment, x11, xlib
from test_probe import run


def frame_source(path, color):
    source = path.with_suffix('.rgb')
    source.write_bytes(bytes(color) * 32 * 24 * 50)
    run(['ffmpeg', '-v', 'error', '-f', 'rawvideo', '-pixel_format', 'rgb24', '-video_size', '32x24',
         '-framerate', '25', '-i', source, '-c:v', 'rawvideo', '-threads:v', '1', path])
    probe = run(['ffprobe', '-v', 'error', '-show_frames', '-show_entries', 'frame=pts',
                 '-select_streams', 'v:0', '-of', 'json', path])
    rgb = run(['ffmpeg', '-v', 'error', '-i', path, '-frames:v', '1',
               '-f', 'rawvideo', '-pix_fmt', 'rgb24', '-']).stdout
    assert rgb == bytes(color) * 32 * 24
    return json.loads(probe.stdout)


def exercise(cli, barrier, route, work):
    fixture = work / 'fixture'
    create(fixture)
    project = fixture / 'opening.json'
    document = json.loads(project.read_text())
    document['titles'] = []
    watched = fixture / 'watched.nut'
    replacement = fixture / 'replacement.nut'
    timestamps = frame_source(watched, (180, 20, 40))
    assert len(timestamps['frames']) == 50 and timestamps == frame_source(replacement, (20, 180, 40))
    original = watched.stat()
    before_digest = hashlib.sha256(watched.read_bytes()).hexdigest()
    replacement_bytes = replacement.read_bytes()
    assert original.st_size == len(replacement_bytes)
    assert before_digest != hashlib.sha256(replacement_bytes).hexdigest()
    document['assets'].append(dict(id='watched', path=watched.name))
    video_track = next(track['id'] for track in document['tracks'] if track['kind'] == 'video')
    for clip in document['clips']:
        clip['at'] = dict(num=0, den=1)
        if clip['track'] == video_track:
            clip.update(asset='watched', stream=0, range=dict(unit='frames', start=0, end=50))
    project.write_text(json.dumps(document))
    with x11(work, os.environ.copy()) as name:
        display = xlib['Display'](name)
        try:
            env = playback_environment(name, work / 'seed.raw')
            env['XDG_CACHE_HOME'] = str(work / 'cache')
            seed = [str(cli), 'edit', 'play', str(project), '--pause-at', '00:00:00', '--timings']
            with (work / 'seed.stderr').open('wb') as stderr, subprocess.Popen(seed, env=env, stderr=stderr) as child:
                try:
                    window = await_title(display, child, 'Sequence 00:00:00.000', 'Paused')
                    key(display, window, ord('q'))
                    assert child.wait(timeout=5) == 0
                finally:
                    if child.poll() is None: child.kill(); child.wait(timeout=5)
            assert 'startup_index_builds=1' in (work / 'seed.stderr').read_text()

            nr, nw = os.pipe()
            rr, rw = os.pipe()
            trace = work / 'screen.ndjson'
            pcm = work / 'candidate.raw'
            env.update(FREEJ_TEST_PREPARATION_NOTIFY=str(nw), FREEJ_TEST_SCREEN_WINDOW_RELEASE=str(rr),
                       FREEJ_TEST_SCREEN_TRACE=str(trace), FREEJ_TEST_TRANSPORT_TRACE='1',
                       FREEJ_TEST_SCREEN_FRAME_LIMIT='0', FREEJ_TEST_SCREEN_WIDTH='360', FREEJ_TEST_SCREEN_HEIGHT='640',
                       FREEJ_TEST_SCREEN_TEXTURE=str(work / 'candidate.argb'), SDL_AUDIO_DISK_OUTPUT_FILE=str(pcm))
            if route == 'preload': env['LD_PRELOAD'] = str(barrier)
            command = [str(barrier if route == 'inprocess' else cli), 'edit', 'preview', str(project),
                       '--screen', '--timings', '--json']
            log = work / 'candidate.stderr'
            output = work / 'candidate.stdout'
            released = False
            with log.open('wb') as stderr, output.open('wb') as stdout, subprocess.Popen(
                    command, env=env, stdout=stdout, stderr=stderr, pass_fds=(nw, rr)) as child:
                os.close(nw); os.close(rr)
                try:
                    assert select.select([nr], [], [], 15)[0] and os.read(nr, 1) == b'W', log.read_text()
                    assert 'source fingerprint cache hit | watched.nut' in log.read_text()
                    assert 'video index cache hit | disk | watched.nut' in log.read_text()
                    assert 'first picture presented' not in log.read_text() and output.read_bytes() == b''
                    # Preserve inode, length, PTS and mtime while changing pixels.
                    with watched.open('r+b') as media:
                        assert media.write(replacement_bytes) == original.st_size
                        media.flush()
                    os.utime(watched, ns=(original.st_atime_ns, original.st_mtime_ns))
                    changed = watched.stat()
                    assert (changed.st_ino, changed.st_size, changed.st_mtime_ns) == (
                        original.st_ino, original.st_size, original.st_mtime_ns)
                    assert changed.st_ctime_ns != original.st_ctime_ns
                    os.write(rw, b'G'); released = True
                    assert child.wait(timeout=6) == 2, (log.read_text(), output.read_text())
                finally:
                    if not released:
                        try: os.write(rw, b'G')
                        except OSError: pass
                    if child.poll() is None:
                        try: child.wait(timeout=3)
                        except subprocess.TimeoutExpired: child.kill(); child.wait(timeout=3)
                    os.close(nr); os.close(rw)
        finally:
            display.x.XCloseDisplay(display.ptr)
    value = json.loads(output.read_text())
    assert not value['ok'] and value['error']['code'] == 'changed_review_input', value
    assert value['error']['field'] == str(watched) and 'changed while open' in value['error']['message'], value
    rows = [json.loads(row) for row in trace.read_text().splitlines()]
    assert any(row['event'] == 'audio_open' and row['opened'] for row in rows), rows
    assert not any(row['event'] == 'transport_present' for row in rows), rows
    assert not (work / 'candidate.argb').exists()
    assert 'first_picture_ms=' not in log.read_text() and 'first picture presented' not in log.read_text()
    assert not pcm.exists() or not any(pcm.read_bytes()), 'unexpected nonzero PCM reached the device'
    (work / 'result.json').write_text(json.dumps(dict(command=command, exit=2, verified_disk_hit=True,
        same_pts=True, same_inode=True, same_size=True, same_mtime=True, presented=False,
        held_gate_released=released, surviving_children=0, error=value['error']), indent=2) + '\n')
    print('PASS initial presentation rejects a same-PTS same-inode rewrite after a verified disk hit')


def main():
    cli, barrier, route = sys.argv[1:]
    parent = os.environ.get('FREEJ_PREPARATION_EVIDENCE')
    with tempfile.TemporaryDirectory(prefix='startup-continuity-', dir=parent) as temporary:
        work = Path(temporary)
        try: exercise(Path(cli), Path(barrier), route, work)
        finally:
            if parent: shutil.copytree(work, Path(parent) / 'startup-continuity-evidence')


if __name__ == '__main__': main()
