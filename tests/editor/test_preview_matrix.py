"""Independent FFmpeg PTS/RGB oracle through the real screen and all index tiers."""
import copy
import ctypes as C
from fractions import Fraction
import hashlib
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import time

sys.dont_write_bytecode = True
from test_play import await_title, key, playback_environment, x11, xlib
from test_play_startup import counters

WIDTH, HEIGHT, FPS = 320, 240, 25
FRAME_BYTES = WIDTH * HEIGHT * 3


def q(value):
    value = Fraction(value)
    return dict(num=value.numerator, den=value.denominator)


def tool(*command):
    env = dict(os.environ); env.pop('LD_LIBRARY_PATH', None)
    result = subprocess.run(list(map(str, command)), env=env, capture_output=True, timeout=30)
    assert result.returncode == 0, (command, result.stderr.decode(errors='replace'))
    return result.stdout


def crop_digest(rgb):
    # Leave space for a real title at the top and the normal reload status strip.
    return hashlib.sha256(b''.join(rgb[(y*WIDTH+20)*3:(y*WIDTH+300)*3]
                                   for y in range(100, 200))).hexdigest()


def screen_digest(display, window):
    geometry = xlib['WindowAttributes']()
    assert display.x.XGetWindowAttributes(display.ptr, window, C.byref(geometry))
    assert (geometry.width, geometry.height) == (WIDTH, HEIGHT + 40)
    image = display.x.XGetImage(display.ptr, window, 20, 100, 280, 100, C.c_ulong(-1).value, 2)
    assert image
    try:
        rgb = bytearray()
        for y in range(100):
            for x in range(280):
                pixel = display.x.XGetPixel(image, x, y)
                rgb.extend(((pixel >> 16) & 255, (pixel >> 8) & 255, pixel & 255))
        return hashlib.sha256(rgb).hexdigest()
    finally:
        display.x.XDestroyImage(image)


def main():
    cli = Path(sys.argv[1])
    observations = []
    with tempfile.TemporaryDirectory(prefix='edit-preview-matrix-') as scratch:
        root = Path(scratch)
        raw = root / 'source.rgb'
        raw.write_bytes(b''.join(bytes((20+n*4, 60+x//40*8, 180-n*3))
                                for n in range(30) for y in range(HEIGHT) for x in range(WIDTH)))
        font = root / 'DejaVuSans.ttf'
        shutil.copyfile(Path(__file__).parent / 'fonts/DejaVuSans.ttf', font)
        title = dict(id='heading', text='First', begin=q(0), end=q(Fraction(1,2)),
            font=dict(path=font.name, sha256=hashlib.sha256(font.read_bytes()).hexdigest()),
            size=16, wrap_width=200, align='left', padding=0,
            foreground='#ffffffff', background='#00000000', outline=dict(width=0,color='#00000000'),
            safe=dict.fromkeys(('left','right','top','bottom'),0),
            transform=dict(x=1,y=1,scale=q(1),rotation=0))
        with x11(root, os.environ.copy()) as name:
            display = xlib['Display'](name)
            try:
                for kind in ('cfr', 'vfr', 'bframes', 'offset'):
                    movie = root / (kind+'.mov')
                    encode = ['ffmpeg','-v','error','-f','rawvideo','-pixel_format','rgb24',
                        '-video_size',f'{WIDTH}x{HEIGHT}','-framerate',str(FPS),'-i',raw]
                    if kind == 'vfr':
                        encode += ['-vf',"select='not(mod(n,3))+not(mod(n,5))'",'-fps_mode','vfr']
                    if kind in ('bframes','offset'):
                        encode += ['-c:v','libx264','-bf','3','-g','8','-x264-params','scenecut=0']
                    else:
                        encode += ['-c:v','rawvideo']
                    if kind == 'offset': encode += ['-output_ts_offset','3.25']
                    tool(*encode,'-threads','1',movie)
                    frames = json.loads(tool('ffprobe','-v','error','-select_streams','v:0',
                        '-show_frames','-show_entries','frame=best_effort_timestamp_time,pict_type,pkt_duration_time,duration_time',
                        '-of','json',movie))['frames']
                    pts = [Fraction(frame['best_effort_timestamp_time']) for frame in frames]
                    assert pts == sorted(set(pts))
                    if kind == 'vfr': assert len(set(b-a for a,b in zip(pts,pts[1:]))) > 1
                    if kind in ('bframes','offset'): assert any(f['pict_type']=='B' for f in frames)
                    if kind == 'offset': assert pts[0] > 0
                    decoded = tool('ffmpeg','-v','error','-i',movie,'-map','0:v:0','-fps_mode','passthrough',
                                   '-threads','1','-f','rawvideo','-pix_fmt','rgb24','-')
                    assert len(decoded) == len(frames)*FRAME_BYTES
                    digests = [crop_digest(decoded[n*FRAME_BYTES:(n+1)*FRAME_BYTES]) for n in range(len(frames))]
                    # Two adjacent timeline clips omit two source frames at the cut.
                    middle = len(frames)//2
                    spans = [(0,middle),(middle+2,len(frames))]
                    last_duration = frames[-1].get('duration_time',frames[-1].get('pkt_duration_time'))
                    assert last_duration is not None, 'FFprobe must identify the final duration'
                    ends = pts[1:] + [pts[-1]+Fraction(last_duration)]
                    at = Fraction(0); clips = []; expected = []
                    for part,(start,end) in enumerate(spans):
                        duration = ends[end-1]-pts[start]
                        clips.append(dict(id=f'picture-{part}',asset='source',track='video',stream=0,at=q(at),
                            range=dict(unit='frames',start=start,end=end),fade_in=q(0),fade_out=q(0),
                            transform=dict(fit='fit',rotation=0,crop=None)))
                        at += duration
                    for n in range(-(-at.numerator*FPS//at.denominator)):
                        when = Fraction(n,FPS)
                        for clip,(start,end) in zip(clips,spans):
                            begin = Fraction(clip['at']['num'],clip['at']['den'])
                            if begin <= when < begin+ends[end-1]-pts[start]:
                                source = pts[start]+when-begin
                                selected = max(i for i in range(start,end) if pts[i] <= source)
                                expected.append((selected,digests[selected])); break
                    document = dict(format='freej-edit',version=2,id='Matrix',revision=1,
                        assets=[dict(id='source',path=movie.name)],tracks=[dict(id='video',kind='video')],clips=clips,
                        canvas=dict(width=WIDTH,height=HEIGHT),cadence=q(FPS),audio=dict(sample_rate=48000,channels=1))
                    project = root / (kind+'.json')
                    for verb in (('preview','play') if kind == 'bframes' else ('preview',)):
                        cache = root / (kind+'-'+verb+'-cache')
                        doc = copy.deepcopy(document)
                        for fresh in (False,True):
                            project.write_text(json.dumps(doc))
                            label = f'{kind}-{verb}-'+('disk' if fresh else 'scan')
                            log = root / (label+'.stderr')
                            env = dict(playback_environment(name,os.devnull),XDG_CACHE_HOME=str(cache))
                            command = [str(cli),'edit',verb,str(project)] + (['--screen'] if verb=='preview' else [])
                            command += ['--pause-at','00:00:00','--timings','--json']
                            with log.open('wb') as stderr, subprocess.Popen(command,env=env,stdout=subprocess.PIPE,stderr=stderr) as player:
                                try:
                                    window = await_title(display,player,'Sequence 00:00:00.000','Paused')
                                    def row(prefix):
                                        deadline = time.monotonic()+15
                                        while time.monotonic()<deadline:
                                            values = counters(log.read_text(),prefix)
                                            if values: return values[-1]
                                            assert player.poll() is None, log.read_text()
                                            time.sleep(.005)
                                        raise AssertionError(log.read_text())
                                    startup = row('first_picture_ms=')
                                    assert startup['startup_index_frames'] == (0 if fresh else len(frames)), startup
                                    assert startup['startup_index_disk_hits'] == int(fresh), startup
                                    assert startup['startup_index_memory_hits'] == 0
                                    def check(tier):
                                        samples = []
                                        for n,(selected,wanted) in enumerate(expected):
                                            if n: key(display,window,0xff53)
                                            milliseconds = n*40
                                            await_title(display,player,f'Sequence 00:00:{milliseconds//1000:02}.{milliseconds%1000:03}','Paused')
                                            actual = screen_digest(display,window)
                                            assert actual == wanted, (kind,verb,tier,n,selected,actual,wanted)
                                            samples.append(dict(timeline_frame=n,source_frame=selected,rgb_region_sha256=actual))
                                        # Clamp at the last frame, then seek backwards across the cut.
                                        key(display,window,0xff53)
                                        assert screen_digest(display,window) == expected[-1][1]
                                        key(display,window,0xff51)
                                        await_title(display,player,'Sequence 00:00:00.000','Paused')
                                        assert screen_digest(display,window) == expected[0][1]
                                        observations.append(dict(media=kind,entry=verb,tier=tier,frames=samples,
                                            source_sha256=hashlib.sha256(movie.read_bytes()).hexdigest()))
                                    check('disk' if fresh else 'scan')
                                    if not fresh:
                                        doc['revision'] = 2; doc['titles'] = [title]
                                        project.write_text(json.dumps(doc)); key(display,window,ord('r'))
                                        await_title(display,player,'Reloaded revision 2')
                                        reload = row('reload_index_result ')
                                        assert reload['memory_hits'] == 1 and reload['scan_frames'] == reload['disk_hits'] == 0, reload
                                        check('memory')
                                    key(display,window,ord('q'))
                                    assert player.wait(timeout=5) == 0
                                    assert not player.stdout.read(), 'screen command polluted stdout'
                                finally:
                                    if player.poll() is None: player.kill()
                                    player.wait(timeout=5)
                            print('PASS '+label+' independent PTS/RGB, cut, first/last, step/back-seek, title reload/fresh',flush=True)
            finally:
                display.x.XCloseDisplay(display.ptr)
    print('MATRIX_OBSERVATION '+json.dumps(observations,sort_keys=True),flush=True)
    print(f'{len(observations)} screen/cache tier cases passed',flush=True)


if __name__ == '__main__':
    main()
