#!/usr/bin/env python3
"""Independent PCM/DFT/envelope and decoded visual oracles for offline reactions."""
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
    cases=0
    def passed(name):
        nonlocal cases
        cases+=1;print('PASS',name,flush=True)
    with workspace(build) as root:
        package=root/'package';run(['cmake','--install',build,'--prefix',package]);cli=package/'bin/freej'
        assert (package/'share/doc/freej/editor/editor-analysis.schema.json').is_file()
        assert (package/'share/doc/freej/editor/editor-react.schema.json').is_file()
        env=dict(os.environ,PATH='/no-runtime-tools',HOME=str(root),SDL_VIDEODRIVER='freej-invalid-driver',PIPEWIRE_REMOTE='absent-offline-analysis')
        for key in ['DISPLAY','WAYLAND_DISPLAY','PULSE_SERVER']:env.pop(key,None)
        rate=8000;seconds=6;frames=150;width=128;height=64
        raw=root/'base.rgb';raw.write_bytes(bytes([20,40,60])*width*height*frames)
        movie=root/'base.mov';run([ffmpeg,'-v','error','-f','rawvideo','-pixel_format','rgb24',
            '-video_size',f'{width}x{height}','-framerate','25','-i',raw,'-c:v','rawvideo','-threads','1',movie])
        audio=root/'sound.wav';project=root/'project.json';settings_file=root/'analysis.json';cache=root/'cache'
        def write_audio(values):
            with wave.open(str(audio),'wb') as out:
                out.setnchannels(1);out.setsampwidth(2);out.setframerate(rate)
                out.writeframes(struct.pack('<'+'h'*len(values),*values))
        def clip(id,asset,track,audio=False):
            return {'id':id,'asset':asset,'track':track,'stream':0,'at':q(F(0)),
                'range':{'unit':'time','start':q(F(0)),'end':q(F(seconds))},'fade_in':q(F(0)),'fade_out':q(F(0)),
                'transform':None if audio else {'fit':'fit','rotation':0,'crop':None}}
        doc={'format':'freej-edit','version':2,'id':'react-project','revision':1,
             'assets':[{'id':'visual','path':movie.name},{'id':'sound','path':audio.name}],
             'tracks':[{'id':'picture','kind':'video'},{'id':'music','kind':'audio'}],
             'clips':[clip('image','visual','picture'),clip('song','sound','music',True)],
             'canvas':{'width':width,'height':height},'cadence':q(F(25)),
             'audio':{'sample_rate':rate,'channels':1}}
        original=copy.deepcopy(doc)
        settings={'window':256,'hop':64,'channel_mix':'mean'}
        def call(command,*args,error=None):
            project.write_text(json.dumps(doc));settings_file.write_text(json.dumps(settings))
            result=subprocess.run([str(cli),'edit',command,str(project),*map(str,args),'--json'],capture_output=True,env=env,timeout=60)
            assert result.stdout,(result.returncode,result.stderr)
            answer=json.loads(result.stdout)
            if error:assert result.returncode==2 and answer['error']['code']==error,answer
            else:assert result.returncode==0 and answer['ok'],(answer,result.stderr)
            return answer
        def analyze(use_cache=True):
            args=['--tap','pre:music','--settings',settings_file]
            if use_cache:args+=['--cache',cache]
            return call('analyze',*args)
        def without_cache(a):
            return {k:v for k,v in a.items() if k!='cache'}
        sine=[round(8192*math.sin(2*math.pi*1000*n/rate)) for n in range(rate*seconds)]
        write_audio(sine)
        cold=analyze();warm=analyze();uncached=analyze(False)
        assert not cold['cache']['hit'] and warm['cache']['hit'] and not uncached['cache']['hit']
        assert without_cache(cold)==without_cache(warm)==without_cache(uncached)
        point=cold['points'][125];center=point['sample'];window=settings['window']
        values=[sine[center-window//2+n]/32768 for n in range(window)]
        assert abs(point['rms']-math.sqrt(sum(v*v for v in values)/window))<1e-12
        assert point['peak']==max(map(abs,values))
        for k in [0,31,32,33,128]:
            real=sum(v*(.5-.5*math.cos(2*math.pi*n/window))*math.cos(2*math.pi*k*n/window) for n,v in enumerate(values))
            imag=sum(-v*(.5-.5*math.cos(2*math.pi*n/window))*math.sin(2*math.pi*k*n/window) for n,v in enumerate(values))
            magnitude=math.hypot(real,imag)/(window/2)*(1 if k in [0,window//2] else 2)
            assert abs(point['spectrum'][k]-magnitude)<1e-7,(k,point['spectrum'][k],magnitude)
        assert abs(point['spectrum'][32]-.25)<1e-5
        passed('independent-complex-DFT-RMS-peak-center-grid-and-cold-warm-uncached-parity')
        key=cold['cache']['key']
        write_audio([v//2 for v in sine]);changed=analyze()
        assert changed['cache']['key']!=key and not changed['cache']['hit']
        assert abs(changed['points'][125]['rms']-point['rms']/2)<2e-5
        settings['bands']=[{'name':'custom-low','low_hz':0,'high_hz':500},{'name':'custom-high','low_hz':500,'high_hz':4000}]
        settings_changed=analyze();assert settings_changed['cache']['key']!=changed['cache']['key']
        doc['tracks'][1]['mix']={'gain':0.5};dependency_changed=analyze()
        assert dependency_changed['cache']['key']!=settings_changed['cache']['key']
        passed('cache-invalidates-source-bytes-at-same-path-settings-and-tap-dependencies')
        # A partial/corrupt cache cannot change results and is not overwritten.
        cached_path=Path(dependency_changed['cache']['path']);cached_path.write_text('{partial')
        recovered=analyze();assert not recovered['cache']['hit'] and without_cache(recovered)==without_cache(dependency_changed)
        assert cached_path.read_text()=='{partial'
        passed('corrupt-cache-is-recomputed-without-overwriting-existing-bytes')
        doc=copy.deepcopy(original)
        sweep=[round(8000*math.sin(2*math.pi*(80*n/rate+(2000-80)*(n/rate)**2/(2*seconds)))) for n in range(rate*seconds)]
        write_audio(sweep);curve=analyze(False)
        for index in [50,200,400,650]:
            p=curve['points'][index];hz=80+(2000-80)*p['sample']/(rate*seconds)
            peak=max(range(len(p['spectrum'])),key=p['spectrum'].__getitem__)*rate/window
            assert abs(peak-hz)<2*rate/window,(peak,hz)
        assert curve['points'][50]['bands']['custom-low']>5*curve['points'][50]['bands']['custom-high']
        assert curve['points'][650]['bands']['custom-high']>5*curve['points'][650]['bands']['custom-low']
        passed('independent-linear-sine-sweep-frequency-and-user-Hz-bands')
        settings={'window':256,'hop':64,'channel_mix':'mean'}
        for tempo in [90,120]:
            values=[0]*(rate*seconds);positions=[]
            for n in range(20):
                at=round((.137+n*60/tempo)*rate)
                if at+4>=len(values):break
                positions.append(at);values[at:at+4]=[26000,-18000,12000,-6000]
            write_audio(values);result=analyze(False)
            assert len(result['onsets'])==len(positions)
            for onset,at in zip(result['onsets'],positions):
                assert 0<onset['sample']-at<=settings['hop']
                assert onset['time']==q(F(onset['sample'],rate)) and .9<onset['confidence']<=1
            assert not result['beat']['abstained'] and abs(result['beat']['bpm']-tempo)<1.5,result['beat']
            assert result['beat']['confidence']>.9 and len(result['beat']['events'])==len(positions)
        passed('offset-click-envelope-onsets-within-one-hop-and-confident-90-120-BPM')
        write_audio([0]*(rate*seconds));silence=analyze(False)
        assert silence['onsets']==[] and silence['beat']['abstained'] and silence['beat']['bpm'] is None
        assert silence['beat']['events']==[] and silence['beat']['reason']=='silence'
        assert all(p['rms']==p['peak']==0 and not any(p['spectrum']) for p in silence['points'])
        passed('silence-has-no-invented-onsets-beats-or-spectral-energy')
        tail=[0]*(rate*seconds);tail[-1]=26000;write_audio(tail);tail_result=analyze(False)
        assert len(tail_result['onsets'])==1 and 0<tail_result['onsets'][0]['sample']-(len(tail)-1)<=settings['hop']
        assert tail_result['beat']['abstained']
        passed('final-partial-hop-retains-offset-impulse-and-abstains-with-one-onset')
        # Title marker: impulse is on exact frame 5; centered peak windows first see it there.
        impulse=[0]*(rate*seconds);impulse[rate//5]=26000;write_audio(impulse)
        font=root/'font.ttf';shutil.copyfile(Path(__file__).parent/'fonts/DejaVuSans.ttf',font)
        doc['titles']=[{'id':'caption','text':'BASS','begin':q(F(0)),'end':q(F(seconds)),
            'font':{'path':font.name,'sha256':hashlib.sha256(font.read_bytes()).hexdigest()},
            'size':20,'wrap_width':100,'align':'left','padding':3,'foreground':'#ffffffff',
            'background':'#ff0000ff','outline':{'width':0,'color':'#00000000'},
            'safe':{'left':0,'top':0,'right':0,'bottom':0},'transform':{'x':10,'y':10,'scale':q(F(1)),'rotation':0}}]
        baseline=root/'baseline.mkv';call('render','-o',baseline)
        def decode(file):return run([ffmpeg,'-v','error','-i',file,'-map','0:v','-pix_fmt','rgb24','-f','rawvideo','-']).stdout
        base=decode(baseline)[:width*height*3]
        metadata=call('validate')['resolved']['titles'][0]
        settings={'window':512,'hop':64,'channel_mix':'mean'}
        mapping={'id':'pulse','target':{'kind':'title','id':'caption','parameter':'scale'},'tap':'source:song','feature':'peak',
            'analysis':settings,'gain':.1,'bias':1,'min':1,'max':1.04,'attack':q(F(0)),'release':q(F(0))}
        doc['audio_reactions']=[mapping];doc['analysis_cache']='reaction-cache'
        from native_design_patch_fixture import reactions as patch_reactions
        patch_reactions(cli,root,env,doc,mapping,passed)
        srt = b'1\n00:00:00,040 --> 00:00:00,080\nECBSA.\n'
        (root/'terms.srt').write_bytes(srt)
        doc['subtitle_attachments'] = [{'id':'terms','asset':'visual','stream':0,'path':'terms.srt',
                                        'sha256':hashlib.sha256(srt).hexdigest(),'source_time_base':q(F(1,1000))}]
        doc['caption_glossary'] = [{'replacement':'ECDSA','variants':['ECBSA']}]
        suggestion = call('suggest-captions','--attachment','terms')
        operation, = suggestion['suggestions']
        assert operation['after'] == 'ECDSA.'
        clip_patch = root/'caption-edit.json'
        clip_patch.write_text(json.dumps({'format':'freej-edit-patch','version':1,
                                         'expected_revision':suggestion['expected_revision'],
                                         'operations':[operation['operation']]}))
        before = project.read_bytes()
        dry = call('patch','--patch',clip_patch,'--dry-run')
        assert dry['dry_run'] and not dry['applied'] and project.read_bytes() == before
        assert not (root/'reaction-cache').exists() and not (root/'.project.json.freej-lock').exists()
        del doc['subtitle_attachments'], doc['caption_glossary']
        passed('caption-suggestions-and-patch-dry-run-create-no-analysis-cache-or-project-lock')

        report=call('validate');control=report['resolved']['audio_reactions'][0]['curve']
        expected=[]
        for n in range(frames):
            center=(n*320//64)*64
            peak=26000/32768 if center-256<=rate//5<center+256 else 0
            expected.append(min(1.04,1+.1*peak))
        assert [p['value'] for p in control]==expected
        assert next(n for n,v in enumerate(expected) if v>1)==5
        output=root/'reactive.mkv';call('render','-o',output);pixels=decode(output)
        marker_project=copy.deepcopy(doc)
        bounds=metadata['unclipped_painted_bounds'];tw,th=bounds['width'],bounds['height']
        oracle_pixels=bytearray()
        for n,scale in enumerate(expected):
            wanted=bytearray(bytes([20,40,60])*width*height)
            for y in range(math.ceil(th*scale)):
                for x in range(math.ceil(tw*scale)):
                    sx=min(tw-1,int((x+.5)/scale));sy=min(th-1,int((y+.5)/scale))
                    source=((10+sy)*width+10+sx)*3;target=((10+y)*width+10+x)*3
                    wanted[target:target+3]=base[source:source+3]
            assert pixels[n*width*height*3:(n+1)*width*height*3]==wanted,n
            oracle_pixels.extend(wanted)
        for n in [149,5,0,6,4,50,5]:
            why=call('explain','--frame',n)
            assert why['titles'][0]['audio_scale']==expected[n]
            assert why['audio_reactions'][0]['point']['value']==expected[n]
            swatch=root/f'seek-{n}-{len(list(root.glob("seek-*")))}'
            call('swatch','--frame',n,'-o',swatch)
            rgb=run([ffmpeg,'-v','error','-i',swatch/'after.bmp','-pix_fmt','rgb24','-f','rawvideo','-']).stdout
            assert rgb==pixels[n*width*height*3:(n+1)*width*height*3]
        del doc['analysis_cache'];uncached_output=root/'uncached.mkv';call('render','-o',uncached_output)
        assert decode(uncached_output)==pixels
        passed('bounded-title-scale-independent-pixel-marker-frame-5-and-cache-seek-export-parity')
        mapping['attack']=q(F(1,100));mapping['release']=q(F(1,20))
        report=call('validate');values=report['resolved']['audio_reactions'][0]['curve']
        smoothed=1;oracle=[]
        for sample in range((frames-1)*320+1):
            center=sample//64*64
            peak=26000/32768 if center-256<=1600<center+256 else 0
            target=min(1.04,1+.1*peak)
            smoothed+=(target-smoothed)/(400 if target<smoothed else 80)
            if sample%320==0:oracle.append(smoothed)
        assert max(abs(p['value']-v) for p,v in zip(values,oracle))<1e-12
        passed('chronological-sample-envelope-attack-release-independent-recurrence')
        doc['audio_reactions'][0]['target']={'kind':'clip','id':'image','parameter':'opacity'}
        doc['audio_reactions'][0].update(bias=0,min=0,max=1,gain=2)
        controls=call('explain','--frame',5)
        assert 0<controls['video'][0]['controls']['opacity']<=1
        for target in [{'kind':'audio','id':'song','parameter':'gain'}, {'kind':'title','id':'caption','parameter':'text'},
                       {'kind':'effect','id':'missing','parameter':'p1'}]:
            doc['audio_reactions'][0]['target']=target;call('validate',error='invalid_request')
        passed('permitted-numeric-clip-target-and-rejected-audio-feedback-text-unknown-targets')
        cmake_cache=dict(line.split('=',1) for line in (build/'CMakeCache.txt').read_text().splitlines() if '=' in line and not line.startswith(('#','//')))
        profile=cmake_cache['FREEJ_NATIVE_PROFILE:STRING']
        if profile=='compatibility':
            sdk=Path(cmake_cache['pkgcfg_lib_SDL_SDL3:FILEPATH']).parents[3]
            plugins=root/'.freej/plugins';plugins.mkdir(parents=True,exist_ok=True)
            shutil.copyfile(sdk/'effects/modules/brightness.so',plugins/'brightness.so')
        catalog=json.loads(subprocess.run([str(cli),'edit','capabilities','--json'],capture_output=True,env=env,check=True).stdout)
        brightness=next(e for e in catalog['effects'] if e['display_name'].lower()=='brightness')
        doc['effects']=[{'id':'grade','plugin':brightness['id'],'bypass':False,'parameters':{}}]
        doc['audio_reactions'][0]['target']={'kind':'effect','id':'grade','parameter':'p1'}
        doc['audio_reactions'][0].update(bias=.5,min=.5,max=.54,gain=.1,attack=q(F(0)),release=q(F(0)))
        effect=call('explain','--frame',5)
        assert abs(effect['effects'][0]['parameters']['p1']-.54)<.01
        assert effect['audio_reactions'][0]['point']['value']==.54
        passed('tap-driven-installed-numeric-effect-parameter-and-explanation')
        evidence=build/'tests/edit-react-evidence';evidence.mkdir(exist_ok=True)
        (evidence/'curve.json').write_text(json.dumps(report,indent=2))
        (evidence/'analysis.json').write_text(json.dumps(cold,indent=2))
        shutil.copyfile(output,evidence/'marker.mkv');shutil.copyfile(uncached_output,evidence/'marker-uncached.mkv')
        (evidence/'marker.rgb').write_bytes(pixels)
        (evidence/'marker-expected.rgb').write_bytes(oracle_pixels)
        (evidence/'baseline-title.rgb').write_bytes(base)
        (evidence/'title-metadata.json').write_text(json.dumps(metadata,indent=2))
        (evidence/'marker-project.json').write_text(json.dumps(marker_project,indent=2))
        for path in [font,audio,movie]:shutil.copyfile(path,evidence/path.name)
    print('PASS edit-react',cases,'cases')

if __name__=='__main__':main()
