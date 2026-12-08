#!/usr/bin/env python3
"""Installed offline mix contract, with a source-PCM oracle independent of FreeJ."""
import copy
from fractions import Fraction as F
import json
import math
import os
from pathlib import Path
import shutil
import struct
import subprocess
import sys
import wave
sys.dont_write_bytecode = True
from test_probe import run
from test_resolve import workspace, document_time as q

def f32(n):
    return struct.unpack('<f', struct.pack('<f', n))[0]

def main():
    build = Path(sys.argv[1]).resolve()
    ffmpeg = shutil.which('ffmpeg')
    assert ffmpeg
    cases = 0
    def passed(name):
        nonlocal cases
        cases += 1
        print('PASS', name)
    with workspace(build) as root:
        package = root / 'package'
        run(['cmake', '--install', build, '--prefix', package])
        cli = package / 'bin/freej'
        env = os.environ.copy()
        env.update(PATH='/no-runtime-tools', HOME=str(root), SDL_VIDEODRIVER='freej-invalid-driver',
                   PIPEWIRE_REMOTE='absent-freej-offline-mix')
        for key in ['DISPLAY', 'WAYLAND_DISPLAY', 'PULSE_SERVER']:
            env.pop(key, None)
        dialogue = [(round(7000*math.sin(2*math.pi*400*n/48000)) if 2000 <= n < 12000 else 0,
                     round(11000*math.sin(2*math.pi*900*n/48000)) if 2000 <= n < 12000 else 0)
                    for n in range(48000)]
        dialogue[1234] = (24000, -12000)
        # Source positions straddle global 4096-sample mix-window edges after
        # the 6000-sample placement/delay. Include asymmetric transient signs.
        for boundary in (8192,12288,16384):
            for offset, value in ((-1,19000),(0,-23000),(1,27000)):
                dialogue[boundary-6000+offset] = (value,-value//2)
        music = [round(5000*math.sin(2*math.pi*100*n/32000))+n%31 for n in range(32000)]
        def wav(name, rate, channels, values):
            p = root / name
            with wave.open(str(p), 'wb') as out:
                out.setnchannels(channels); out.setsampwidth(2); out.setframerate(rate)
                out.writeframes(struct.pack('<'+'h'*len(values), *values))
            return p
        d = wav('dialogue.wav', 48000, 2, [v for pair in dialogue for v in pair])
        m = wav('music.wav', 32000, 1, music)
        rgb = root / 'picture.rgb'; rgb.write_bytes(bytes([20,40,60])*16*16*25)
        movie = root / 'interview.mov'
        run([ffmpeg,'-v','error','-f','rawvideo','-pixel_format','rgb24','-video_size','16x16',
             '-framerate','25','-i',rgb,'-i',d,'-map','0:v','-map','1:a','-c:v','rawvideo',
             '-c:a','pcm_s16le','-threads','1',movie])
        def clip(id, asset, track, audio=True, at=F(0), fade=F(0)):
            return {'id':id,'asset':asset,'track':track,'stream':1 if asset=='interview' and audio else 0,
                    'at':q(at),'range':{'unit':'time','start':q(F(0)),'end':q(F(1))},
                    'fade_in':q(fade),'fade_out':q(fade),
                    'transform':None if audio else {'fit':'fit','rotation':0,'crop':None}}
        doc = {'format':'freej-edit','version':2,'id':'mix-project','revision':1,
               'assets':[{'id':'interview','path':movie.name},{'id':'music-file','path':m.name}],
               'tracks':[{'id':'video','kind':'video'},
                         {'id':'dialogue','kind':'audio','mix':{'delay':q(F(1,40))}},
                         {'id':'music','kind':'audio','mix':{'gain':0.4,'duck':{
                             'tap':'pre:dialogue','threshold':0.05,'reduction':0.2,
                             'attack':q(F(1,100)),'release':q(F(1,20))}}}],
               'clips':[clip('picture','interview','video',False),
                        clip('speech','interview','dialogue',at=F(1,10)),
                        clip('song','music-file','music',fade=F(1,10))],
               'canvas':{'width':16,'height':16},'cadence':q(F(25)),
               'audio':{'sample_rate':48000,'channels':2,'master_gain':0.5}}
        original = copy.deepcopy(doc)
        from native_design_patch_fixture import mix as patch_mix
        patch_mix(cli,root,env,doc,passed)
        project = root / 'mix.json'; output = root / 'mix.mkv'
        def call(command, *args, error=None):
            project.write_text(json.dumps(doc))
            result = subprocess.run([str(cli),'edit',command,str(project),*map(str,args),'--json'],
                                    capture_output=True,env=env,timeout=60)
            assert result.stdout, (result.returncode,result.stderr)
            answer=json.loads(result.stdout)
            if error: assert result.returncode==2 and answer['error']['code']==error, answer
            else: assert result.returncode==0 and answer['ok'], (answer,result.stderr)
            return answer
        def render():
            answer = call('render','-o',output)
            raw=run([ffmpeg,'-v','error','-i',output,'-map','0:a','-f','f32le','-']).stdout
            return answer, struct.unpack('<'+'f'*(len(raw)//4),raw)
        count=54000
        speech=[(0.0,0.0)]*6000 + [(a/32768,b/32768) for a,b in dialogue]
        pre=[]
        for n in range(count):
            pos=F(n*2,3)
            i=pos.numerator//pos.denominator
            if i>=32000: pre.append(0.0);continue
            a=music[i]/32768; b=music[min(i+1,31999)]/32768
            value=f32(a+(b-a)*float(pos-i))
            fade=float(min(F(1),F(n,4800),F(48000-n,4800)))
            pre.append(f32(value*f32(fade)))
        expected=[]; envelope=1.0; ducked=[]
        for n in range(count):
            target=0.2 if max(map(abs,speech[n]))>0.05 else 1.0
            length=480 if target<envelope else 2400
            envelope+=(target-envelope)/length
            v=f32(pre[n]*f32(0.4*envelope)); ducked.append(v)
            expected.extend(f32(f32(s+v)*0.5) for s in speech[n])
        info=call('validate')
        assert info['resolved']['output_sample_count']==count
        assert set(info['resolved']['mix']['taps'])=={'source:speech','source:song','pre:dialogue',
                       'post:dialogue','pre:music','post:music','master'}
        answer,actual=render()
        assert answer['samples']==count and len(actual)==count*2
        worst=max(abs(a-b) for a,b in zip(actual,expected))
        assert worst<1e-7, worst
        if os.environ.get('FREEJ_EDIT_MIX_EVIDENCE'):
            evidence=Path(os.environ['FREEJ_EDIT_MIX_EVIDENCE']).resolve()
            evidence.mkdir(parents=True,exist_ok=True)
            for path in [movie,m,project,output]: shutil.copyfile(path,evidence/path.name)
            (evidence/'expected.f32le').write_bytes(struct.pack('<'+'f'*len(expected),*expected))
            (evidence/'decoded.f32le').write_bytes(struct.pack('<'+'f'*len(actual),*actual))
            (evidence/'oracle.json').write_text(json.dumps({'samples':count,'channels':2,
                'sample_rate':48000,'worst_absolute_error':worst,'result':answer},indent=2))
        passed('all-54000-stereo-samples-disparate-rate-linear-map-gain-fades-duck-release')
        impulse=6000+1234
        assert abs(actual[impulse*2]-expected[impulse*2])<1e-7
        # Stereo differences cancel the identical duplicated music exactly within float tolerance.
        assert abs((actual[impulse*2]-actual[impulse*2+1])-36000/65536)<1e-7
        passed('delayed-channel-specific-dialogue-and-offset-impulse')
        tap=call('audio-tap','--tap','post:music','--frame','9')
        first,end=tap['first_sample'],tap['end_sample']
        want=math.sqrt(sum(v*v for v in ducked[first:end])/(end-first))
        assert abs(tap['channels'][0]['rms']-want)<1e-8
        assert tap['channels'][0]==tap['channels'][1]
        passed('named-post-tap-declared-envelope-and-seek-independent-global-history')
        source=call('audio-tap','--tap','source:song','--frame','0')
        faded=call('audio-tap','--tap','pre:music','--frame','0')
        assert source['channels'][0]['rms']>2*faded['channels'][0]['rms']>0
        passed('source-tap-precedes-clip-fades-and-track-pre-tap')
        doc['tracks'][2]['mix']['mute']=True
        pre_tap=call('audio-tap','--tap','pre:music','--frame','5')
        post_tap=call('audio-tap','--tap','post:music','--frame','5')
        assert pre_tap['channels'][0]['rms']>0.05
        assert post_tap['channels'][0]['peak']==0
        _,actual=render()
        assert actual==tuple(f32(v*0.5) for pair in speech for v in pair)
        passed('audible-mute-retains-active-pre-fader-tap-without-pipewire')
        doc=copy.deepcopy(original)
        doc['tracks'][2]['mix']['replace']='dialogue'
        _,actual=render()
        assert max(abs(a-f32(ducked[n//2]*0.5)) for n,a in enumerate(actual))<1e-7
        assert call('audio-tap','--tap','pre:dialogue','--frame','5')['channels'][0]['peak']>0.1
        passed('external-file-replaces-embedded-master-route-retains-sidechain')
        driver=Path(sys.argv[2]) if len(sys.argv)>2 else build/'tests/editor-mix-window-test'
        for channels in (1,2):
            doc['audio']['channels']=channels
            doc['clips'][2]['range']['start']=q(F(1,64000))
            project.write_text(json.dumps(doc))
            subprocess.run([driver,project],check=True,env=env,timeout=60)
        passed('irregular-and-seeked-window-bit-parity-all-taps-mono-stereo-fractional-trim-replacement-and-sidechain')
        for name, options in [
                ('gap.mkv', ['-af', "aselect=not(between(t\\,0.25\\,0.45))", '-c:a', 'pcm_s16le']),
                ('primed.m4a', ['-c:a', 'aac'])]:
            run([ffmpeg,'-v','error','-i',m,*options,root/name])
            doc['assets'][1]['path']=name
            project.write_text(json.dumps(doc))
            subprocess.run([driver,project],check=True,env=env,timeout=60)
        passed('timestamp-gap-and-primed-AAC-window-parity-through-seeks')
        doc=copy.deepcopy(original)
        for tap in ['post:music','master','pre:missing','source:missing']:
            doc['tracks'][2]['mix']['duck']['tap']=tap
            call('validate',error='invalid_request')
        doc=copy.deepcopy(original)
        doc['tracks'][1]['mix']['duck']=dict(doc['tracks'][2]['mix']['duck'],tap='post:music')
        doc['tracks'][2]['mix']['duck']['tap']='post:dialogue'
        call('validate',error='invalid_request')
        doc=copy.deepcopy(original)
        doc['tracks'][1]['mix']['replace']='music';doc['tracks'][2]['mix']['replace']='dialogue'
        call('validate',error='invalid_request')
        passed('reject-invalid-taps-post-master-and-replacement-feedback')
        doc=copy.deepcopy(original)
        doc['tracks'][2]['mix']={'gain':16};doc['audio']['master_gain']=1
        _,actual=render()
        assert max(actual)>1 and min(actual)<-1
        passed('explicit-float-headroom-no-hidden-normalization-or-limiter')
        doc=copy.deepcopy(original)
        doc['audio']['channels']=1
        _,actual=render()
        # Mono dialogue is the arithmetic mean, not a sum; stereo sidechain is now mono too.
        envelope=1;want=[]
        for n in range(count):
            s=sum(speech[n])/2
            target=0.2 if abs(s)>0.05 else 1
            envelope+=(target-envelope)/(480 if target<envelope else 2400)
            want.append(f32(f32(s+f32(pre[n]*f32(0.4*envelope)))*0.5))
        assert len(actual)==count and max(abs(a-b) for a,b in zip(actual,want))<1e-7
        passed('stereo-to-mono-channel-average-before-sidechain')
    print('PASS edit-mix', cases, 'cases')

if __name__=='__main__': main()
