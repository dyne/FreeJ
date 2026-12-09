"""Compare real silent/disk transport, source taps, cues and transactional reload."""
from array import array
import copy
import hashlib
import json
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys
import tempfile
import time

sys.dont_write_bytecode = True
from geometry_fixture import create, q
from test_probe import run
from test_play import await_title, capture_window, key, playback_environment, x11, xlib
from test_audio_output import events
from test_play_startup import counters as timing_rows

WIDTH, HEIGHT, RATE, FPS = 320, 180, 48000, 25
FRAME_BYTES = WIDTH * HEIGHT * 3


def fixture(cli, work):
    project, document, _, _ = create(cli, work / 'fixture')
    folder = project.parent
    raw = folder / 'marker.rgb'
    raw.write_bytes(b''.join(bytes((20+n,60,120)) * WIDTH * HEIGHT for n in range(150)))
    sound = array('f', (0.0 if n < RATE*2 else (.125 if n < RATE*4 else .25) *
                       (1 if n % 200 < 100 else -1) for n in range(RATE*6)))
    audio = folder / 'marker.f32'; audio.write_bytes(sound.tobytes())
    movie = folder / 'markers.mkv'
    run(['ffmpeg','-v','error','-f','rawvideo','-pixel_format','rgb24','-video_size',f'{WIDTH}x{HEIGHT}',
         '-framerate',str(FPS),'-i',raw,'-f','f32le','-ar',str(RATE),'-ac','1','-i',audio,
         '-c:v','ffv1','-c:a','pcm_f32le','-threads','1',movie])
    document['assets'][0]['path'] = movie.name
    document['clips'][0]['range'] = dict(unit='frames', start=25, end=150)
    document['clips'][1]['range'] = dict(unit='time', start=q(1), end=q(6))
    document['cadence'] = q(FPS)
    document['geometry_cues'][0]['at'] = q(1,FPS)
    document['audio_reactions'] = [dict(id='source-pulse',target=dict(kind='clip',id='video-clip',parameter='opacity'),
        tap='source:audio-clip',feature='peak',analysis=dict(window=512,hop=64,channel_mix='mean'),
        gain=2,bias=.3,min=.3,max=1,attack=q(0),release=q(0))]
    document['analysis_cache'] = 'reaction-cache'
    project.write_text(json.dumps(document))
    reference = references(cli, project, folder / 'reference')
    # Independent system decoder confirms lossless source markers and trim PCM.
    source = run(['ffmpeg','-v','error','-i',movie,'-map','0:v','-f','rawvideo','-pix_fmt','rgb24','-']).stdout
    assert source == raw.read_bytes()
    assert reference['pcm'] == sound[RATE:RATE*6], 'offline trim changed the source PCM grid'
    assert reference['rgb'][25*FRAME_BYTES] > reference['rgb'][24*FRAME_BYTES] + 10
    plain = copy.deepcopy(document); plain.pop('audio_reactions'); plain.pop('geometry_cues')
    plain_path = folder / 'plain.json'; plain_path.write_text(json.dumps(plain))
    other = references(cli, plain_path, folder / 'plain-reference')
    assert other['pcm'] == reference['pcm']
    assert other['rgb'] != reference['rgb'], 'audio reaction/cue fixture is ineffective'
    assert reference['rgb'][0] < other['rgb'][0], 'source audio opacity mapping has no effect'
    assert any(reference['rgb'][n:n+3] != reference['rgb'][25*FRAME_BYTES:25*FRAME_BYTES+3]
               for n in range(25*FRAME_BYTES,26*FRAME_BYTES,3)), 'cue has no picture ink at its active phase'
    return project, document, reference


def references(cli, project, folder):
    folder.mkdir()
    output = folder / 'reference.mkv'
    result = run([cli,'edit','render',project,'-o',output,'--json'])
    assert json.loads(result.stdout)['ok']
    rgb = run(['ffmpeg','-v','error','-i',output,'-map','0:v','-f','rawvideo','-pix_fmt','rgb24','-']).stdout
    pcm = array('f', run(['ffmpeg','-v','error','-i',output,'-map','0:a','-ar',str(RATE),'-ac','1','-f','f32le','-']).stdout)
    assert len(rgb) == FRAME_BYTES*125 and len(pcm) == RATE*5
    (folder / 'reference.rgb').write_bytes(rgb); (folder / 'reference.f32').write_bytes(pcm.tobytes())
    return dict(rgb=rgb, pcm=pcm)


def position(title):
    match = re.search(r'Sequence (\d+):(\d+):(\d+)\.(\d+)', title)
    assert match, title
    h,m,s,ms = map(int, match.groups())
    return round(((h*3600+m*60+s)*1000+ms)*FPS/1000)


def exercise(cli, barrier, route, work, source_project, original, reference, display, name, entry, mode, tier):
    label = f'{entry}-{mode}-{tier}'
    case = work / label; case.mkdir()
    project = source_project.parent / (label+'.json')
    document = copy.deepcopy(original); project.write_text(json.dumps(document))
    pcm = case / ('absent/output.raw' if mode == 'silent' else 'output.raw')
    env = playback_environment(name, pcm)
    env.update(SDL_AUDIO_CHANNELS='2', SDL_AUDIO_FORMAT='F32LE', SDL_AUDIO_FREQUENCY=str(RATE),
        XDG_CACHE_HOME=str(work / f'{entry}-{mode}-cache'), FREEJ_TEST_SCREEN_TRACE=str(case / 'events.ndjson'),
        FREEJ_TEST_TRANSPORT_TRACE='1')
    if route == 'preload': env['LD_PRELOAD'] = str(barrier)
    executable = cli if route == 'preload' else barrier
    command = [executable,'edit',entry,project] + (['--screen','--json'] if entry == 'preview' else [])
    command += ['--start','00:00:01','--pause-at','00:00:01','--timings']
    snapshots = []; process = None
    def save(doc): project.write_text(json.dumps(doc))
    def shot(expected, tag):
        frame = position(display.window_title(window))
        rgb,w,h = capture_window(display,window,case / (tag+'.png'))
        assert w >= WIDTH and h == HEIGHT+72, (w,h)
        # Native picture is centered horizontally. Reload status overlays the
        # bottom strip, so compare a fixed unobscured region on every snapshot.
        left=(w-WIDTH)//2
        actual = b''.join(bytes(rgb[(y*w+left)*3:(y*w+left+WIDTH)*3]) for y in range(HEIGHT-40))
        wanted = expected['rgb'][frame*FRAME_BYTES:frame*FRAME_BYTES+(HEIGHT-40)*WIDTH*3]
        assert actual == wanted, (label,tag,frame,hashlib.sha256(actual).hexdigest(),hashlib.sha256(wanted).hexdigest())
        snapshots.append(dict(tag=tag,frame=frame,sha256=hashlib.sha256(actual).hexdigest(),
            observed_monotonic=time.monotonic()))
        return frame
    try:
        with (case/'stdout').open('wb') as stdout, (case/'stderr').open('wb') as stderr:
            process = subprocess.Popen(command,env=env,stdout=stdout,stderr=stderr,cwd=source_project.parent)
            window = await_title(display,process,'Sequence 00:00:01.000','Paused')
            shot(reference,'initial')
            title = display.window_title(window); time.sleep(.2)
            assert display.window_title(window) == title
            key(display,window,0xff53); await_title(display,process,'Sequence 00:00:01.040','Paused')
            shot(reference,'step')
            key(display,window,0xff51); await_title(display,process,'Sequence 00:00:00.000','Paused')
            shot(reference,'back')
            sync_offset = len(events(case/'events.ndjson'))
            sync_cut_bytes = pcm.stat().st_size if mode=='disk' else None
            key(display,window,0x20)
            await_title(display,process,'Sequence 00:00:01.2')
            key(display,window,0x20); await_title(display,process,'Paused')
            shot(reference,'resume')
            sync_rows = events(case/'events.ndjson')[sync_offset:]
            markers = [row for row in sync_rows if row['event']=='transport_present' and row['red']>=30]
            assert markers, (label,sync_rows)
            sync_marker = markers[0]
            title = display.window_title(window); time.sleep(.15); assert display.window_title(window) == title
            document['revision'] = 2; document['audio'] = dict(sample_rate=44100,channels=2); save(document)
            changed = references(cli, project, case/'format-reference')
            key(display,window,0x20); time.sleep(.15)
            before = position(display.window_title(window))
            key(display,window,ord('r')); await_title(display,process,'Reloaded revision 2')
            assert 'Paused' not in display.window_title(window)
            key(display,window,0x20); await_title(display,process,'Paused')
            after = shot(changed,'format-reload')
            assert before <= after <= before+3, (label,before,after)
            before=after
            # A staged real output success followed by invalid media must not
            # clear the active silent episode or replace the active device.
            invalid = copy.deepcopy(document); invalid['revision']=3; invalid['audio']['sample_rate']=32000
            invalid['assets'][0]['path']='absent-candidate.mkv'
            if mode=='silent': pcm.parent.mkdir()
            save(invalid); key(display,window,0x20)
            before=position(display.window_title(window))
            key(display,window,ord('r')); await_title(display,process,'Reload failed','Loaded revision 2')
            assert 'Paused' not in display.window_title(window)
            key(display,window,0x20); await_title(display,process,'Paused')
            after=shot(changed,'failed-reload')
            assert before <= after <= before+3, (label,before,after)
            before=after
            if mode=='silent': pcm.unlink(); pcm.parent.rmdir()
            document['revision']=3; document['audio']['sample_rate']=32000; save(document)
            current = references(cli, project, case/'retry-reference')
            key(display,window,ord('r')); await_title(display,process,'Reloaded revision 3','Paused')
            assert shot(current,'retry') == before
            recovery_cut=pcm.stat().st_size if mode=='disk' else None
            key(display,window,0x20); time.sleep(.2); key(display,window,0x20)
            await_title(display,process,'Paused'); assert shot(current,'after-failure-resume') > before
            recovery_end=pcm.stat().st_size if mode=='disk' else None
            key(display,window,0xff51); await_title(display,process,'Sequence 00:00:00.000','Paused')
            shot(current,'seek-reanchor')
            key(display,window,0x20); await_title(display,process,'Sequence 00:00:04.960','End',timeout=8)
            shot(current,'end')
            key(display,window,0x20); await_title(display,process,'Sequence 00:00:00.2')
            key(display,window,0x20); await_title(display,process,'Paused'); shot(current,'restart')
            key(display,window,ord('q')); assert process.wait(timeout=10)==0
        assert (case/'stdout').read_text()==''
        text=(case/'stderr').read_text()
        startup=timing_rows(text,'first_picture_ms=')
        assert len(startup)==1, text
        initial=startup[0]
        assert initial['startup_index_memory_hits']==0 and initial['startup_index_disk_hits']==int(tier=='disk'),initial
        assert initial['startup_index_frames']==(150 if tier=='scan' else 0),initial
        assert initial['startup_index_builds']==int(tier=='scan'),initial
        reloads=timing_rows(text,'reload_index_result ')
        assert [row['committed'] for row in reloads]==[1,0,1],reloads
        for row in reloads:
            if row['committed']:
                assert row['memory_hits']==1 and row['disk_hits']==row['scan_frames']==0,row
        counters={k:float(v) for k,v in re.findall(r'(\w+)=([\d.]+)', next(l for l in text.splitlines() if l.startswith('play_profile ')))}
        if mode=='silent':
            assert counters['device_mix_samples']==counters['device_queue_samples']==counters['device_clock_reads']==0, counters
            assert counters['monotonic_clock_reads']>0 and counters['first_mix_attempted']==0
            assert text.count('FreeJ warning:')==1, text
            assert not pcm.exists()
            sync=None
        else:
            assert counters['device_mix_samples']>0 and counters['device_queue_samples']>0 and counters['device_clock_reads']>0
            assert counters['monotonic_clock_reads']==0 and 'FreeJ warning:' not in text
            formats=re.findall(r'format=F32LE channels=(\d+) freq=(\d+)',text)
            assert formats and set(formats)=={('2',str(RATE))}, formats
            captured=array('f',pcm.read_bytes())
            assert captured[::2]==captured[1::2], 'mono source was not duplicated to stereo output'
            samples=captured[::2]
            onset=next(n for n,v in enumerate(samples) if abs(v)>.05)
            cut_sample=sync_cut_bytes//8
            assert abs(onset-cut_sample-RATE)<RATE*.12, (label,onset,cut_sample)
            assert samples[onset:onset+1024]==reference['pcm'][RATE:RATE+1024]
            recovery=samples[recovery_cut//8:recovery_end//8]
            assert len(recovery)>RATE*.15 and sum(abs(v)>.05 for v in recovery)>len(recovery)*.45
            recovery_rms=(sum(v*v for v in recovery)/len(recovery))**.5
            assert .08 < recovery_rms < .15, (label,recovery_rms)
            marker_sample=sync_marker['pcm_bytes']//8
            assert abs(marker_sample-onset)<RATE*.12, (label,marker_sample,onset)
            sync=dict(onset_sample=onset,picture_marker_sample=marker_sample,
                capture_cut_sample=cut_sample,observed_channels=2,observed_rate=RATE,
                recovery_pcm_samples=len(recovery),recovery_pcm_rms=recovery_rms,
                difference_seconds=(marker_sample-onset)/RATE,tolerance_seconds=.12,
                initial_pcm_sha256=hashlib.sha256(samples[onset:onset+1024].tobytes()).hexdigest())
        observed=dict(label=label,tier=tier,startup=initial,reload_tiers=reloads,
            command=list(map(str,command)),snapshots=snapshots,profile=counters,
            sync=sync,exit=process.returncode,warning_count=text.count('FreeJ warning:'),surviving_children=0,
            events=events(case/'events.ndjson'),source='real SDL disk output/failure; render hook observes only')
        (case/'observation.json').write_text(json.dumps(observed,indent=2)+'\n')
        print(f'PASS {label}: transport, taps/cues, staged reload, end/restart, sync={sync}',flush=True)
        return observed
    finally:
        if process and process.poll() is None:
            process.terminate()
            try: process.wait(timeout=5)
            except subprocess.TimeoutExpired: process.kill(); process.wait(timeout=5)


def main():
    cli,barrier,route=sys.argv[1:]; cli,barrier=Path(cli).resolve(),Path(barrier).resolve()
    parent=os.environ.get('FREEJ_PREPARATION_EVIDENCE')
    work=Path(tempfile.mkdtemp(prefix='audio-transport-',dir=parent)); success=False
    try:
        project,document,reference=fixture(cli,work)
        observations=[]
        with x11(work,os.environ.copy(),screen='800x600x24') as name:
            display=xlib['Display'](name)
            try:
                for entry in ('play','preview'):
                    for mode in ('silent','disk'):
                        for tier in ('scan','disk'):
                            observations.append(exercise(cli,barrier,route,work,project,document,reference,display,name,entry,mode,tier))
            finally: display.x.XCloseDisplay(display.ptr)
        fixed=('initial','step','back','seek-reanchor','end')
        for tag in fixed:
            hashes=[next(s['sha256'] for s in row['snapshots'] if s['tag']==tag) for row in observations]
            assert len(set(hashes))==1,(tag,hashes)
        (work/'observations.json').write_text(json.dumps(observations,indent=2)+'\n')
        print('PASS 8 real-backend transport cases; scan/disk opens and memory reloads; matched source/audio-reactive/cue pixels; all processes settled',flush=True)
        success=True
    finally:
        if parent: shutil.copytree(work,Path(parent)/('audio-transport-evidence' if success else 'audio-transport-failure-evidence'))
        shutil.rmtree(work)


if __name__=='__main__': main()
