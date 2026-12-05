#!/usr/bin/env python3
"""Labeled independent source-frame and source-sample boundary fixtures."""
import copy
from fractions import Fraction as F
import hashlib
import json
import math
import os
from pathlib import Path
import shutil
import struct
import subprocess
import sys
import wave
sys.dont_write_bytecode=True
from test_probe import run
from test_resolve import workspace, document_time as q

def main():
    build=Path(sys.argv[1]).resolve();ffmpeg=shutil.which('ffmpeg');assert ffmpeg
    evidence=build/'tests/edit-boundaries-evidence';evidence.mkdir(exist_ok=True)
    labels=[];reports={};cases=0
    def passed(name):
        nonlocal cases
        cases+=1;print('PASS',name,flush=True)
    with workspace(build) as root:
        package=root/'package';run(['cmake','--install',build,'--prefix',package]);cli=package/'bin/freej'
        env=dict(os.environ,PATH='/no-runtime-tools',HOME=str(root),SDL_VIDEODRIVER='freej-invalid-driver',PIPEWIRE_REMOTE='absent-boundaries')
        for key in ['DISPLAY','WAYLAND_DISPLAY','PULSE_SERVER']:env.pop(key,None)
        project=root/'project.json';movie=root/'fixture.mov';audio=root/'sound.wav';settings=root/'settings.json';words=root/'words.json'
        base=json.loads((package/'share/doc/freej/editor/editor-example.json').read_text())
        assert (package/'share/doc/freej/editor/editor-boundaries.schema.json').is_file()
        rate=8000;width=64;height=64;fps=25
        def doc(count,has_audio=False):
            d=copy.deepcopy(base);d['assets'][0]['path']=movie.name;d['canvas']={'width':width,'height':height}
            d['cadence']=q(F(fps));d['audio']['sample_rate']=rate
            d['clips'][0].update(audio_stream=1 if has_audio else None,range={'unit':'frames','start':0,'end':count})
            return d
        def write_movie(values,pcm=None,bars=False,extra=(),channels=1):
            raw=root/'source.rgb'
            raw.write_bytes(b''.join(b''.join(bytes([0 if bars and (y<20 or y>=44) else v])*3*width for y in range(height)) for v in values))
            args=[ffmpeg,'-y','-v','error','-f','rawvideo','-pixel_format','rgb24','-video_size',f'{width}x{height}',
                  '-framerate',str(fps),'-i',str(raw)]
            if pcm is not None:
                with wave.open(str(audio),'wb') as out:
                    out.setnchannels(channels);out.setsampwidth(2);out.setframerate(rate)
                    out.writeframes(struct.pack('<'+'h'*len(pcm),*pcm))
                args+=['-i',str(audio),'-c:a','pcm_s16le']
            args+=list(extra)+['-c:v','rawvideo','-threads','1',str(movie)]
            run(args);return doc(len(values),pcm is not None)
        def call(d,options=None,cues=None,error=None,map=True):
            project.write_text(json.dumps(d));args=[str(cli),'edit','index-boundaries',str(project),'--clip','answer','--json']
            if map:args+=['--map']
            if options is not None:settings.write_text(json.dumps(options));args+=['--settings',str(settings)]
            if cues is not None:words.write_text(json.dumps(cues));args+=['--words',str(words)]
            hashes={p:hashlib.sha256(p.read_bytes()).hexdigest() for p in [project,movie]}
            result=subprocess.run(args,capture_output=True,env=env,timeout=60);answer=json.loads(result.stdout)
            if error:assert result.returncode==2 and answer['error']['code']==error,answer
            else:
                assert result.returncode==0 and answer['ok'],(answer,result.stderr)
                if answer['video'] is not None:
                    reader=answer['video']['measurement_reader']
                    assert reader['decode_passes']==1 and reader['decoded_pictures']==len(answer['video']['points']) and reader['verified_pts_and_time_base']
            assert hashes=={p:hashlib.sha256(p.read_bytes()).hexdigest() for p in hashes}
            return answer
        def begin(event):return F(event['begin']['num'],event['begin']['den'])
        def end(event):return F(event['end']['num'],event['end']['den'])
        def labeled(name,report,kind,expected,tolerance,negative=False):
            actual=[begin(e) for e in report['events'] if e['kind']==kind and (e['recommendation'] or kind=='transient')]
            misses=[str(t) for t in expected if not any(abs(t-a)<=tolerance for a in actual)]
            false=[str(a) for a in actual if not any(abs(t-a)<=tolerance for t in expected)]
            labels.append({'fixture':name,'kind':kind,'expected':[str(x) for x in expected],
                'tolerance':str(tolerance),'misses':misses,'false_alarms':false,'negative':negative})
            reports[name]=report
            shutil.copyfile(movie,evidence/(name+'.media'))
            shutil.copyfile(project,evidence/(name+'.project.json'))
            assert not misses and not false,(name,labels[-1],report['events'])
        d=write_movie([40]*10+[220]*15)
        report=call(d);labeled('hard-cut',report,'hard_cut',[F(10,25)],F(1,25));passed('persistent-hard-cut-source-PTS-within-one-picture')
        d['clips'][0]['range']={'unit':'time','start':q(F(6,25)+F(1,1000)),'end':q(F(20,25))}
        report=call(d);cut=next(e for e in report['events'] if e['kind']=='hard_cut')
        assert F(**{'numerator':cut['sequence']['begin']['num'],'denominator':cut['sequence']['begin']['den']})==F(10,25)-F(6,25)-F(1,1000)
        passed('exact-trim-source-to-sequence-map-with-handles-no-project-or-asset-mutation')
        d=write_movie([80]*10+[255]+[80]*14)
        report=call(d);labeled('flash-negative',report,'hard_cut',[],F(1,25),True);passed('single-flash-and-return-withhold-hard-cut')
        d=write_movie([8]*25,bars=True)
        report=call(d);labeled('letterboxed-dark-steady-negative',report,'hard_cut',[],F(1,25),True)
        assert not any(e['kind']=='black' for e in report['events'])
        assert report['video']['active_grid']['top']>=9
        assert abs(report['video']['points'][12]['luma']-8/255)<1e-8
        passed('letterbox-exclusion-keeps-dark-active-picture-above-black-threshold')
        d=write_movie([200]*8+[160,120,80,40,0]+[0]*5+[40,80,120,160,200]+[200]*8)
        report=call(d);labeled('fade-out',report,'fade_out',[F(7,25)],F(1,25));labeled('fade-in',report,'fade_in',[F(17,25)],F(1,25))
        black=next(e for e in report['events'] if e['kind']=='black')
        assert begin(black)==F(12,25) and end(black)==F(18,25)
        returning=next(e for e in report['events'] if e['kind']=='picture_return');assert begin(returning)==F(18,25)
        labeled('gradual-fade-not-hard-cut',report,'hard_cut',[],F(1,25),True)
        passed('fade-begin-dark-interval-first-returning-picture-endpoints')
        for name,tail,reason in [('interrupted-fade',[230]*6,'hard_change'),('truncated-fade',[],'source_end')]:
            d=write_movie([200]*5+[175,150,125,100]+tail);report=call(d)
            ramp=next(e for e in report['events'] if e['kind']=='fade_out')
            assert begin(ramp)==F(4,25) and end(ramp)==F(8,25)
            labeled(name,report,'fade_out',[],F(1,25),True)
            assert not ramp['evidence']['completed'] and ramp['evidence']['termination']==reason
            assert any('incomplete fade_out' in u for u in report['uncertainty'])
            if tail:labeled(name+'-hard-cut',report,'hard_cut',[F(9,25)],F(1,25))
        passed('interrupted-and-source-truncated-ramps-retain-incomplete-evidence-without-completion')
        d=write_movie([200]*5+[175,150,125,100]+[100]*5);report=call(d)
        ramp=next(e for e in report['events'] if e['kind']=='fade_out')
        labeled('gray-endpoint-hold',report,'fade_out',[F(4,25)],F(1,25))
        assert ramp['evidence']['completed'] and ramp['evidence']['hold_pictures']==3 and end(ramp)==F(8,25)
        passed('nonblack-persistent-endpoint-hold-confirms-completed-fade')
        d=write_movie([200,200,0,200,200])
        report=call(d);assert any(e['kind']=='brief_dark' and not e['recommendation'] for e in report['events'])
        assert report['uncertainty'];passed('insufficient-persistence-and-single-black-frame-abstention')
        d=write_movie([200,175,150,125,100,230]*105);report=call(d)
        incomplete=[e for e in report['events'] if e['kind']=='fade_out']
        assert len(incomplete)==105 and len(report['uncertainty'])<=10
        assert all(not e['recommendation'] and not e['evidence']['completed'] and e['evidence']['termination']=='hard_change' for e in incomplete)
        assert [begin(e) for e in incomplete]==[F(0)]+[F(6*n-1,25) for n in range(1,105)]
        assert any('incomplete fade_out: hard_change (105 runs)'==u for u in report['uncertainty'])
        labeled('repeated-incomplete-negative',report,'fade_out',[],F(1,25),True)
        passed('bounded-generated-uncertainty-preserves-all-repeated-incomplete-event-diagnostics')
        # A known packet-free PCM grid. Noise is 0.003, speech-like pulse 0.2,
        # clipped syllable lasts 40 ms, steady overlapping music is 0.08.
        pcm=[]
        for n in range(rate*2):
            t=F(n,rate);amplitude=.003 if t<F(1,2) or t>=F(6,5) else .2
            if F(4,5)<=t<F(21,25):amplitude=.9
            pcm.append(round(32767*amplitude*math.sin(2*math.pi*400*n/rate)))
        d=write_movie([120]*50,pcm)
        report=call(d);labeled('quiet-room-tone',report,'quiet',[F(0),F(6,5)],F(1,50))
        labeled('clipped-syllable-onsets',report,'transient',[F(1,2),F(4,5)],F(1,50))
        transients=[e for e in report['events'] if e['kind']=='transient']
        for expected in [F(1,2),F(4,5)]:assert any(abs(begin(e)-expected)<=F(1,50) for e in transients)
        assert not any(e['kind']=='quiet' and begin(e)<=F(4,5)<end(e) for e in report['events'])
        assert 'speech or word boundaries unknown' in next(e for e in report['events'] if e['kind']=='quiet')['evidence']['meaning']
        passed('adaptive-room-tone-quiet-spans-and-clipped-syllable-transient-within-hop')
        cues={'format':'freej-word-cues','version':1,'source_digest':report['source_digest'],'stream':1,
              'cues':[{'id':'word-1','text':'spoken','begin':q(F(3,4)),'end':q(F(9,10))}]}
        imported=call(d,cues=cues);assert imported['word_cues']==cues['cues']
        assert any(e['kind']=='protected_word' and not e['recommendation'] for e in imported['events'])
        cues['source_digest']='wrong';call(d,cues=cues,error='invalid_request')
        call(d,cues={},error='invalid_request')
        passed('user-word-cues-bind-source-digest-stream-and-half-open-source-clock')
        # A version 2 independent audio clip starts at sequence 3/2 and uses a
        # partial trim at source 1/5 and track delay 1/8: gap begins at 21/8.
        seq={'format':'freej-edit','version':2,'id':'sequence','revision':1,
             'assets':[{'id':'visual','path':movie.name},{'id':'acoustic','path':audio.name}],
             'tracks':[{'id':'picture','kind':'video'},{'id':'dialogue','kind':'audio','mix':{'delay':q(F(1,8))}}],
             'clips':[{'id':'image','asset':'visual','track':'picture','stream':0,'at':q(F(0)),
                       'range':{'unit':'frames','start':0,'end':50},'fade_in':q(F(0)),'fade_out':q(F(0)),
                       'transform':{'fit':'fit','rotation':0,'crop':None}},
                      {'id':'answer','asset':'acoustic','track':'dialogue','stream':0,'at':q(F(3,2)),
                       'range':{'unit':'time','start':q(F(1,5)),'end':q(F(9,5))},'fade_in':q(F(0)),'fade_out':q(F(0)),
                       'transform':None}],
             'canvas':{'width':width,'height':height},'cadence':q(F(25)),
             'audio':{'sample_rate':rate,'channels':1}}
        independent=call(seq);assert independent['video'] is None and independent['audio']['stream']==0
        gap=next(e for e in independent['events'] if e['kind']=='quiet' and begin(e)==F(6,5))
        assert gap['sequence']['begin']==q(F(21,8)) and independent['mapping']['track_delay']==q(F(1,8))
        assert independent['begin']==q(F(1,5)) and independent['end']==q(F(9,5))
        reports['separate-dialogue-stream']=independent
        shutil.copyfile(movie,evidence/'separate-dialogue-stream-video.media')
        shutil.copyfile(audio,evidence/'separate-dialogue-stream.wav')
        shutil.copyfile(project,evidence/'separate-dialogue-stream.project.json')
        passed('independent-dialogue-source-PCM-partial-trim-and-exact-sequence-placement')
        music=[round(32767*.08*math.sin(2*math.pi*250*n/rate)) for n in range(rate*2)]
        d=write_movie([120]*50,music);report=call(d);labeled('overlapping-music-negative',report,'quiet',[],F(1,50),True)
        passed('steady-overlapping-music-withholds-invented-dialogue-gap')
        stereo=[]
        for value in music:stereo.extend([value,-value])
        d=write_movie([120]*50,stereo,channels=2);report=call(d)
        labeled('anti-phase-stereo-negative',report,'quiet',[],F(1,50),True)
        assert report['audio']['points'][10]['rms_max_channel']>.05
        passed('maximum-channel-acoustic-evidence-prevents-phase-cancellation-false-quiet')
        # Independently encode the same limited/full-range YUV black and gray.
        for pixel_range,levels in [('tv',(16,126)),('pc',(0,128))]:
            raw=root/'source.yuv';raw.write_bytes(b''.join(bytes([y])*width*height+bytes([128])*(width*height//2) for y in [levels[0]]*8+[levels[1]]*8))
            run([ffmpeg,'-y','-v','error','-f','rawvideo','-pixel_format','yuv420p','-video_size',f'{width}x{height}',
                 '-framerate','25','-i',raw,'-color_range',pixel_range,'-colorspace','bt709','-c:v','ffv1','-threads','1','-f','matroska',movie])
            report=call(doc(16));values=report['video']['points'];assert values[0]['luma']<.01 and .48<values[-1]['luma']<.53
            assert not report['video']['metadata_changes'][0]['metadata']['range_assumed']
            reports['range-'+pixel_range]=report
            shutil.copyfile(movie,evidence/('range-'+pixel_range+'.media'))
        passed('limited-and-full-pixel-range-normalization-with-decoded-metadata')
        # Exact source PTS are independently specified in a concat manifest.
        pictures=[]
        for i,v in enumerate([20]*4+[220]*5):
            path=root/f'vfr-{i}.ppm';path.write_bytes(f'P6\n{width} {height}\n255\n'.encode()+bytes([v])*width*height*3);pictures.append(path)
        times=[F(1,25),F(2,25),F(1,25),F(3,25),F(1,25),F(2,25),F(1,25),F(2,25),F(1,25)]
        manifest=root/'vfr.txt';manifest.write_text(''.join(f"file '{p}'\nduration {float(t)}\n" for p,t in zip(pictures,times)))
        run([ffmpeg,'-y','-v','error','-f','concat','-safe','0','-i',manifest,'-fps_mode','vfr','-c:v','rawvideo','-threads','1',movie])
        report=call(doc(9));labeled('VFR-source-clock',report,'hard_cut',[sum(times[:4])],F(1,25));passed('VFR-source-presentation-clock-not-accumulated-nominal-cadence')
        d=write_movie([24+6*n for n in range(24)])
        reordered=root/'reordered.mov'
        run([ffmpeg,'-y','-v','error','-f','rawvideo','-pixel_format','rgb24','-video_size',f'{width}x{height}','-framerate','25',
             '-i',root/'source.rgb','-c:v','mpeg4','-bf','2','-g','12','-q:v','1','-colorspace','bt709','-color_range','tv','-threads','1',reordered])
        d['assets'][0]['path']=reordered.name;report=call(d)
        ffprobe=shutil.which('ffprobe');assert ffprobe
        oracle=json.loads(run([ffprobe,'-v','error','-select_streams','v:0','-show_entries','stream=time_base:frame=pts,pict_type','-of','json',reordered]).stdout)
        assert any(frame['pict_type']=='B' for frame in oracle['frames'])
        points=report['video']['points'];assert [p['pts'] for p in points]==[f['pts'] for f in oracle['frames']]
        assert all(F(p['time_base']['num'],p['time_base']['den'])==F(oracle['streams'][0]['time_base']) for p in points)
        decoded=run([ffmpeg,'-v','error','-i',reordered,'-pix_fmt','rgb24','-f','rawvideo','-']).stdout
        stride=width*height*3;assert len(decoded)==len(points)*stride
        for i,point in enumerate(points):
            rgb=decoded[i*stride:(i+1)*stride]
            expected=sum(.2126*rgb[n]+.7152*rgb[n+1]+.0722*rgb[n+2] for n in range(0,len(rgb),3))/(width*height*255)
            assert abs(point['luma']-expected)<=2/255+1e-12
        reports['B-frame-linear']=report;shutil.copyfile(reordered,evidence/'B-frame-linear.media')
        (evidence/'B-frame-oracle.json').write_text(json.dumps(oracle,indent=2));(evidence/'B-frame-oracle.rgb').write_bytes(decoded)
        passed('single-linear-measurement-pass-preserves-independent-B-frame-PTS-time-base-and-picture-values')
        call(doc(9),options={'active_picture':{'x':0,'y':0,'width':64,'height':64}})
        for options in [{'unknown':1},{'hop_ms':0},{'persistence':2.5},{'active_picture':{'x':63,'y':0,'width':2,'height':64}}]:
            call(doc(9),options=options,error='invalid_request')
        passed('strict-settings-domain-active-picture-and-unknown-field-validation')
        (evidence/'labels.json').write_text(json.dumps({'labels':labels,'misses':sum(len(l['misses']) for l in labels),
            'false_alarms':sum(len(l['false_alarms']) for l in labels),'cases':cases},indent=2))
        for name,report in reports.items():(evidence/(name+'.json')).write_text(json.dumps(report,indent=2))
    print('PASS edit-boundaries',cases,'cases; labeled misses=0 false_alarms=0')
if __name__=='__main__':main()
