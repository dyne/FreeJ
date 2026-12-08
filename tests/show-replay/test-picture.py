#!/usr/bin/env python3
"""Installed JS graph replay against directional pixels and saved L4 placements."""
import argparse
import copy
import hashlib
import json
import os
from pathlib import Path
import struct
import subprocess
import tempfile
import zlib

HERE = Path(__file__).resolve().parent
WIDTH, HEIGHT = 32, 16


def run(command, cwd, env):
    result = subprocess.run(list(map(str, command)), cwd=cwd, env=env, capture_output=True, timeout=90)
    assert result.returncode == 0, (command, result.returncode, result.stdout[-3000:], result.stderr[-3000:])
    return result.stdout


def png(path, rgba):
    def chunk(kind, data):
        return struct.pack('>I', len(data)) + kind + data + struct.pack('>I', zlib.crc32(kind + data))
    scan = b''.join(b'\0' + rgba[y * WIDTH * 4:(y + 1) * WIDTH * 4] for y in range(HEIGHT))
    path.write_bytes(b'\x89PNG\r\n\x1a\n' + chunk(b'IHDR', struct.pack('>IIBBBBB', WIDTH, HEIGHT, 8, 6, 0, 0, 0)) +
                    chunk(b'IDAT', zlib.compress(scan)) + chunk(b'IEND', b''))


def words(frame):
    assert (frame['width'], frame['height']) == (WIDTH, HEIGHT)
    return b''.join(struct.pack('<I', word) for word in frame['pixels'])


def bgra(rgba):
    return b''.join(bytes((rgba[n + 2], rgba[n + 1], rgba[n], rgba[n + 3])) for n in range(0, len(rgba), 4))


def rgb(bgra):
    return b''.join(bytes((bgra[n + 2], bgra[n + 1], bgra[n])) for n in range(0, len(bgra), 4))


def wipe(a, b, progress):
    off = int(34 * progress + .5) - 2
    band, offset = 2, 0
    if off < 0:
        band += off
        off = 0
    elif WIDTH < off + band:
        band = WIDTH - off
        offset = 2 - band
    out = bytearray()
    for y in range(HEIGHT):
        for x in range(WIDTH):
            i = (y * WIDTH + x) * 4
            if x < WIDTH - off - band:
                out.extend(a[i:i + 4])
            elif x >= WIDTH - off:
                out.extend(b[i:i + 4])
            else:
                k = (0, 2)[x - (WIDTH - off - band) + offset]
                # sleid0r uses the same fixed-point arithmetic on alpha.
                out.extend((a[i + c] * (4 - k) + b[i + c] * k + 2) // 4 for c in range(4))
    return bytes(out)


def invert(frame):
    return bytes(255 - v if n % 4 < 3 else v for n, v in enumerate(frame))


def exercise(args, root):
    root.mkdir(parents=True, exist_ok=True)
    env = dict(os.environ, SDL_VIDEODRIVER='dummy', HOME=str(root / 'empty-home'))
    (root / 'empty-home').mkdir(exist_ok=True)
    caps = json.loads(run([args.cli, 'edit', 'capabilities', '--json'], root, env))
    if not any(row['id'] == 'builtin:sleid0r_wipe-left' for row in caps['effects']):
        print('SKIP shipping Picture graph: this provider has no builtin:sleid0r_wipe-left')
        return 77
    a = bytes(v for y in range(HEIGHT) for x in range(WIDTH) for v in (160 + x, 20 + y, 30 + x, 255))
    b = bytes(v for y in range(HEIGHT) for x in range(WIDTH) for v in (10 + x, 30 + y, 150 + x, 255))
    alpha = bytes(v for y in range(HEIGHT) for x in range(WIDTH) for v in (70 + x, 80 + y, 20 + x, 64 + x))
    for name, pixels in [('a', a), ('b', b), ('alpha', alpha)]:
        png(root / (name + '.png'), pixels)
    script = root / 'picture-show.js'
    script.write_text('try {\ninclude(' + json.dumps(str(args.helper.resolve())) + ');\n' +
                      (HERE / 'picture.js').read_text() +
                      '\n} catch (e) { echo("PICTURE_ERROR:" + String(e)); quit(); }\n')
    try:
        result = subprocess.run([str(args.cli), '-c', '-s', '32x16', '-j', str(script)], cwd=root, env=env,
                                capture_output=True, timeout=45)
    except subprocess.TimeoutExpired as e:
        (root / 'js.stdout').write_bytes(e.stdout or b'')
        (root / 'js.stderr').write_bytes(e.stderr or b'')
        raise
    (root / 'js.stdout').write_bytes(result.stdout)
    (root / 'js.stderr').write_bytes(result.stderr)
    # FreeJ's established status for a show calling quit() is 1.
    assert result.returncode == 1, (result.returncode, result.stderr[-3000:])
    lines = [line[8:] for line in result.stdout.splitlines() if line.startswith(b'PICTURE:')]
    assert len(lines) == 1, ([line for line in result.stdout.splitlines() if line.startswith(b'PICTURE_ERROR:')], result.stderr[-1000:])
    evidence = json.loads(lines[0])
    (root / 'js-evidence.json').write_text(json.dumps(evidence))
    a, b = bgra(a), bgra(b)
    assert words(evidence['emptySoft']) == bytes((255,255,255,0)) * (WIDTH * HEIGHT), 'fresh empty soft-screen source'
    partial=bytearray(WIDTH*HEIGHT*4);source=bgra(alpha)
    for y in range(4,HEIGHT):
        for x in range(8,WIDTH):
            i=(y*WIDTH+x)*4;j=((y-4)*WIDTH+x-8)*4;partial[i:i+4]=source[j:j+4]
    assert words(evidence['partialOrdinary']) == bytes(partial), 'ordinary partial-layer placement and alpha'
    assert words(evidence['partialSoft']) == invert(partial), 'fresh partial transparent soft-screen source'
    for sample in evidence['samples']:
        assert words(sample['frame']) == wipe(a, b, sample['p']), ('wipe geometry', sample['p'])
    assert words(evidence['reversed']) == wipe(b, a, .5)
    assert words(evidence['filtered']) == invert(wipe(a, b, .5))
    assert words(evidence['prefiltered']) == wipe(invert(a), b, .5)
    assert words(evidence['alpha']) == bgra(alpha), 'straight alpha and channel order'
    expected_rgb = bytearray()
    c = bgra(alpha)
    for i in range(0, len(a), 4):
        expected_rgb.extend((sum(c[i:i + 3]) // 3, sum(b[i:i + 3]) // 3, sum(a[i:i + 3]) // 3, 255))
    assert words(evidence['rgb']) == bytes(expected_rgb), 'ordered three-input channel composition'
    assert words(evidence['screen']) == invert(a), 'final screen target'
    assert len(evidence['errors']) == 11 and len(set(evidence['errors'])) == 11
    assert evidence['live_ticks'] == 4
    styles = {entry['style']: words(entry['frame']) for entry in evidence['styles']}
    assert styles['wipe-left'] == wipe(a, b, .5)
    fader = int(.5 * 255)
    assert styles['dissolve'] == bytes(((255 - fader) * x + fader * y) // 256 for x, y in zip(a, b)), 'native dissolve rounding'
    for entry in evidence['styles']:
        first, last = words(entry['first']), words(entry['last'])
        if entry['style'] == 'dissolve':
            assert first == bytes(v * 255 // 256 for v in a) and last == bytes(v * 255 // 256 for v in b)
        else:
            assert first == a and last == b, (entry['style'], 'endpoints')
    # L4's saved renderer receives the exact helper-produced placement records.
    for name, pixels in [('a', a), ('b', b)]:
        (root / (name + '.rgb')).write_bytes(rgb(pixels) * 24)
        run(['ffmpeg', '-v', 'error', '-f', 'rawvideo', '-pixel_format', 'rgb24', '-video_size', '32x16',
             '-framerate', '25', '-i', name + '.rgb', '-c:v', 'rawvideo', '-threads', '1', name + '.mov'], root, env)
    q = lambda n: dict(num=n, den=25)
    def clip(ident, asset, at, begin, end):
        return dict(id=ident, asset=asset, track='video', stream=0, at=q(at),
                    range=dict(unit='time', start=q(begin), end=q(end)), fade_in=q(0), fade_out=q(0),
                    transform=dict(fit='fit', rotation=0, crop=None))
    doc = dict(format='freej-edit', version=2, id='project', revision=1,
               assets=[dict(id='a', path='a.mov'), dict(id='b', path='b.mov')],
               tracks=[dict(id='video', kind='video')], clips=[clip('out', 'a', 0, 2, 12), clip('in', 'b', 10, 6, 16)],
               canvas=dict(width=WIDTH, height=HEIGHT), cadence=dict(num=25, den=1),
               audio=dict(sample_rate=48000, channels=1), transitions=[evidence['join']])
    saved = root / 'saved.json'
    frame_bytes = WIDTH * HEIGHT * 3
    def render(document, tag):
        saved.write_text(json.dumps(document))
        path = root / (tag + '.mkv')
        run([args.cli, 'edit', 'render', saved, '-o', path, '--json'], root, env)
        return run(['ffmpeg', '-v', 'error', '-i', path, '-pix_fmt', 'rgb24', '-f', 'rawvideo', '-'], root, env)
    decoded = render(doc, 'join')
    expected = [rgb(a)] * 8 + [rgb(wipe(a, b, p)) for p in (0, 1/3, 2/3, 1)] + [rgb(b)] * 8
    assert decoded == b''.join(expected), 'saved transition endpoints and intermediate geometry'
    for stage in ['clip', 'track', 'before_titles', 'after_titles']:
        candidate = copy.deepcopy(doc)
        placement = copy.deepcopy(evidence['placements'][1 if stage == 'clip' else 0])
        if stage == 'clip':
            candidate['clips'][0]['effects'] = [placement]
            expected = [rgb(invert(a))] * 8 + [rgb(wipe(invert(a), b, p)) for p in (0, 1/3, 2/3, 1)] + [rgb(b)] * 8
        else:
            expected = [rgb(invert(a))] * 8 + [rgb(invert(wipe(a, b, p))) for p in (0, 1/3, 2/3, 1)] + [rgb(invert(b))] * 8
            if stage == 'track': candidate['tracks'][0]['effects'] = [placement]
            else: candidate['master_effects'] = {stage: [placement]}
        assert render(candidate, stage) == b''.join(expected), ('saved placement parity', stage)
    if args.driver:
        captured = root / 'presented.bgra'
        run([args.driver, script, captured], root, env)
        assert captured.read_bytes() == invert(wipe(a, b, .5)), 'present after ordinary layer blits'
    summary = dict(groups=8, js_samples=len(evidence['samples']), native_failures_checked=len(evidence['errors']),
                   styles=len(styles), saved_frames_compared=100, placement_scopes=4,
                   installed_cli=str(args.cli), helper_sha256=hashlib.sha256(args.helper.read_bytes()).hexdigest(),
                   presentation_driver=bool(args.driver))
    (root / 'picture-proof.json').write_text(json.dumps(summary, indent=2) + '\n')
    print('PASS Picture replay: 13 frozen/reversed/back-to-back samples, 11 errors, 9 styles, 100 saved frames, 4 scopes')
    return 0


if __name__ == '__main__':
    p = argparse.ArgumentParser()
    p.add_argument('cli', type=Path)
    p.add_argument('helper', type=Path)
    p.add_argument('--driver', type=Path)
    p.add_argument('--output', type=Path)
    args = p.parse_args()
    args.cli = args.cli.resolve()
    if args.driver: args.driver = args.driver.resolve()
    if args.output: raise SystemExit(exercise(args, args.output.resolve()))
    with tempfile.TemporaryDirectory(prefix='freej-picture-') as name:
        raise SystemExit(exercise(args, Path(name)))
