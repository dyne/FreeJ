#!/usr/bin/env python3
"""Conflicting musical/dialogue choices, legal proposals and decoded audition oracles."""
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

def rational(v):return F(v['num'],v['den'])
def main():
    build=Path(sys.argv[1]).resolve();ffmpeg=shutil.which('ffmpeg');assert ffmpeg
    evidence=build/'tests/edit-rank-evidence';evidence.mkdir(exist_ok=True)
    count=0;reports={}
    def passed(name):
        nonlocal count
        count+=1;print('PASS',name,flush=True)
    with workspace(build) as root:
        package=root/'package';run(['cmake','--install',build,'--prefix',package]);cli=package/'bin/freej'
        env=dict(os.environ,PATH='/no-runtime-tools',HOME=str(root),SDL_VIDEODRIVER='freej-invalid-driver',PIPEWIRE_REMOTE='absent-cut-ranking')
        for key in ['DISPLAY','WAYLAND_DISPLAY','PULSE_SERVER']:env.pop(key,None)
        rate=8000;seconds=10;fps=25;w=h=16;frames=seconds*fps
        movie=root/'picture.mov';dialogue=root/'dialogue.wav';music=root/'music.wav'
        raw=root/'picture.rgb';raw.write_bytes(b''.join(bytes([20+n%80,0,0])*w*h for n in range(frames)))
        run([ffmpeg,'-v','error','-f','rawvideo','-pixel_format','rgb24','-video_size','16x16','-framerate','25','-i',raw,
             '-c:v','rawvideo','-threads','1',movie])
        def wav(path,values):
            with wave.open(str(path),'wb') as out:
                out.setnchannels(1);out.setsampwidth(2);out.setframerate(rate);out.writeframes(struct.pack('<'+'h'*len(values),*values))
        speech=[]
        for n in range(rate*seconds):
            t=F(n,rate);amplitude=.002 if F(6,5)<=t<F(8,5) or t>=F(16,5) else .2
            speech.append(round(32767*amplitude*math.sin(2*math.pi*400*n/rate)))
        wav(dialogue,speech)
        hits=[F(i,2) for i in range(1,20)]+[F(13,10)]
        clicks=[0]*(rate*seconds)
        for hit in hits:
            for n in range(int(hit*rate),int(hit*rate)+16):clicks[n]=24000
        wav(music,clicks)
        def clip(id,asset,track,end,stream=0):
            return {'id':id,'asset':asset,'track':track,'stream':stream,'at':q(F(0)),
                'range':{'unit':'time','start':q(F(0)),'end':q(end)},'fade_in':q(F(0)),'fade_out':q(F(0)),
                'transform':None if track!='picture' else {'fit':'fit','rotation':0,'crop':None}}
        original={'format':'freej-edit','version':2,'id':'rank-fixture','revision':1,
            'assets':[{'id':'visual','path':movie.name},{'id':'speech','path':dialogue.name},{'id':'music','path':music.name}],
            'tracks':[{'id':'picture','kind':'video'},{'id':'dialogue','kind':'audio'},{'id':'score','kind':'audio'}],
            'clips':[clip('out','visual','picture',F(7,5)),clip('voice','speech','dialogue',F(seconds)),clip('song','music','score',F(seconds))],
            'canvas':{'width':w,'height':h},'cadence':q(F(25)),'audio':{'sample_rate':rate,'channels':1}}
        project=root/'project.json';project.write_text(json.dumps(original));request_file=root/'request.json';words_file=root/'words.json'
        words={'format':'freej-word-cues','version':1,'source_digest':hashlib.sha256(dialogue.read_bytes()).hexdigest(),'stream':0,
            'cues':[{'id':'word','text':'protected','begin':q(F(9,10)),'end':q(F(28,25))}]}
        words_file.write_text(json.dumps(words))
        request={'at':q(F(1)),'tolerance':q(F(7,20)),'intent':'on-beat','dialogue_clip':'voice','music_tap':'pre:score','protect_words':False,'limit':5}
        def call(command,*args,error=None,path=project):
            result=subprocess.run([str(cli),'edit',command,str(path),*map(str,args),'--json'],env=env,capture_output=True,timeout=90)
            assert result.stdout,(result.returncode,result.stderr);answer=json.loads(result.stdout)
            if error:assert result.returncode==2 and answer['error']['code']==error,answer
            else:assert result.returncode==0 and answer['ok'],(answer,result.stderr)
            return answer
        assets=[movie,dialogue,music];asset_hashes={p:hashlib.sha256(p.read_bytes()).hexdigest() for p in assets}
        def suggest(config,cues=words,error=None):
            before=project.read_bytes();request_file.write_text(json.dumps(config))
            args=['--clip','out','--request',request_file]
            if cues is not None:words_file.write_text(json.dumps(cues));args+=['--words',words_file]
            answer=call('suggest-cuts',*args,error=error)
            assert project.read_bytes()==before
            assert asset_hashes=={p:hashlib.sha256(p.read_bytes()).hexdigest() for p in assets}
            return answer
        music_first=suggest(request);assert not music_first['no_match']
        top=music_first['candidates'][0];music_time=rational(top['resolved_time'])
        assert abs(music_time-F(1))<=F(64,rate) and F(9,10)<music_time<F(28,25)
        assert top['scores']['music_beat']>0 and top['scores']['music_onset']>0
        assert not music_first['music_analysis']['beat']['abstained']
        assert rational(top['delta'])==music_time-F(1) and not music_first['applied']
        reports['music-first']=music_first;passed('independent-L5-musical-hit-first-inside-word-with-protection-off')
        dialogue_request=dict(request,intent='preserve-dialogue',protect_words=True)
        dialogue_first=suggest(dialogue_request);quiet=dialogue_first['candidates'][0]
        assert rational(quiet['resolved_time'])==F(6,5) and quiet['scores']['quiet']==1
        assert any(e['signal']=='quiet' and e['evidence']['origin']=='dialogue' for e in quiet['evidence'])
        reports['dialogue-first']=dialogue_first;passed('independent-dialogue-source-quiet-after-word-first-with-protection-on')
        for intent in ['on-beat','preserve-dialogue']:
            locked=suggest(dict(request,intent=intent,protect_words=False,protection_locked=True))
            assert locked['protect_words'] and locked['protection_locked'] and locked['rejected']['protected_word']>0
            assert all(not F(9,10)<rational(c['resolved_time'])<F(28,25) for c in locked['candidates'])
            assert not locked['no_match']
            expected=F(13,10) if intent=='on-beat' else F(6,5)
            assert abs(rational(locked['candidates'][0]['resolved_time'])-expected)<=F(64,rate)
            reports['locked-'+intent]=locked
        passed('locked-word-protection-honored-by-both-intents-even-when-disabled-in-request')
        acoustic=suggest(dialogue_request,None);assert rational(acoustic['candidates'][0]['resolved_time'])==F(6,5)
        assert any('not word endings' in text for text in acoustic['uncertainty'])
        suggest(dict(request,protection_locked=True),None,error='invalid_request')
        passed('no-transcription-assumption-and-locked-protection-requires-imported-cues')
        for config in [dict(request,at=q(F(87,10)),tolerance=q(F(1,100))),dict(request,handles={'before':q(F(2)),'after':q(F(0))}),
                       dict(request,locked_boundaries=[q(F(7,5))]),dict(request,locked_intervals=[{'begin':q(F(13,10)),'end':q(F(27,20))}])]:
            answer=suggest(config);assert answer['no_match'] and not answer['candidates']
            assert answer['window']=={'begin':q(max(F(0),rational(config['at'])-rational(config['tolerance']))),
                                      'end':q(rational(config['at'])+rational(config['tolerance'])),'inclusive':True}
        passed('no-match-handles-locked-boundary-swept-interval-and-no-search-window-relaxation')
        for original_end,new_end in [(F(1),F(13,10)),(F(13,10),F(11,10))]:
            locked_doc=copy.deepcopy(original);locked_doc['clips'][0]['range']['end']=q(original_end)
            project.write_text(json.dumps(locked_doc))
            endpoint=suggest({'at':q(new_end),'tolerance':q(F(0)),'intent':'nearest',
                'locked_intervals':[{'begin':q(F(13,10)),'end':q(F(27,20))}]},None)
            assert endpoint['no_match'] and endpoint['rejected']['locked']>0
        project.write_text(json.dumps(original))
        passed('half-open-lock-begin-protects-both-proposed-and-existing-boundary-points')
        handle=suggest(dict(request,handles={'before':q(F(0)),'after':q(F(9))}))
        assert not handle['no_match']
        assert all(rational(c['handles']['after'])>=F(9) for c in handle['candidates'])
        passed('requested-source-handles-preserved-independently-of-signal-preference')
        ties_words=copy.deepcopy(words);ties_words['cues'][0].update(begin=q(F(109,100)),end=q(F(111,100)))
        ties_request=dict(request,intent='nearest',at=q(F(11,10)),tolerance=q(F(1,20)),protect_words=True)
        ties=suggest(ties_request,ties_words);again=suggest(ties_request,ties_words)
        assert ties==again
        assert [rational(c['resolved_time']) for c in ties['candidates'][:2]]==[F(109,100),F(111,100)]
        assert [rational(c['delta']) for c in ties['candidates'][:2]]==[F(-1,100),F(1,100)]
        reports['ties']=ties;passed('deterministic-equal-score-ties-use-exact-distance-then-earlier-time-and-signed-deltas')
        fixed_time=F(101,100)
        fixed=suggest(dict(request,intent='nearest',at=q(fixed_time),tolerance=q(F(0)),protect_words=False))
        candidate=fixed['candidates'][0];assert rational(candidate['resolved_time'])==fixed_time and rational(candidate['delta'])==0
        assert candidate['patch']['operations'][0]['range']['end']==q(fixed_time)
        assert rational(candidate['source_frame_before']['begin'])<fixed_time<rational(candidate['source_frame_before']['end'])
        reports['fixed-exact']=fixed;passed('zero-tolerance-retains-fixed-exact-partial-picture-trim-without-snapping')
        # Audition a chosen proposal through L3, then compare its RGB and PCM
        # to a normal whole-project export of the dry-run document.
        patch_file=root/'chosen.patch.json';patch_file.write_text(json.dumps(quiet['patch']))
        before=project.read_bytes();dry=call('patch','--patch',patch_file,'--dry-run');assert project.read_bytes()==before
        assert dry['inverse']==quiet['inverse']
        bundle=root/'alternative';preview=call('preview','--around-end','out','--proposal',patch_file,'--context-frames',3,'-o',bundle)
        assert project.read_bytes()==before and not preview['proposal']['applied']
        assert preview['boundaries'][0]['time']==quiet['resolved_time'] and preview['boundaries'][0]['edge']=='end'
        proposed=root/'proposed.json';proposed.write_text(json.dumps(dry['project']))
        output=root/'whole.mkv';whole=call('render','-o',output,path=proposed)
        def decode(path,audio=False):
            return run([ffmpeg,'-v','error','-i',path,'-map','0:a' if audio else '0:v','-f','f32le' if audio else 'rawvideo',
                        *(['-acodec','pcm_f32le'] if audio else ['-pix_fmt','rgb24']),'-']).stdout
        pixels=decode(output);pcm=decode(output,True);preview_pixels=decode(bundle/'preview.mkv');preview_pcm=decode(bundle/'preview.mkv',True)
        start=preview['media']['first_frame'];end=preview['media']['end_frame'];stride=w*h*3
        assert preview_pixels==pixels[start*stride:end*stride]
        assert preview_pcm==pcm[preview['media']['first_sample']*4:preview['media']['end_sample']*4]
        expected=b''.join(bytes([20+n%80,0,0] if F(n,25)<F(6,5) else [0,0,0])*w*h for n in range(frames))
        assert pixels==expected
        # The audio did not change: calculate its raw mono sum independently.
        values=struct.unpack('<'+'f'*(len(pcm)//4),pcm)
        assert len(values)==rate*seconds
        assert max(abs(value-(a/32768+b/32768)) for value,a,b in zip(values,speech,clicks))<1e-7
        reports['audition']=preview
        for path in [output,proposed,patch_file]:shutil.copyfile(path,evidence/path.name)
        shutil.copytree(bundle,evidence/'alternative',dirs_exist_ok=True)
        (evidence/'expected.rgb').write_bytes(expected);(evidence/'decoded.rgb').write_bytes(pixels)
        (evidence/'decoded.f32le').write_bytes(pcm)
        passed('actual-L3-proposal-audition-equals-normal-render-and-independent-picture-PCM-oracles')
        # Execute both advertised audition recipes, including their exact patch
        # and contact-sheet filenames, before choosing whether to apply either.
        for label,choice in [('music',top),('dialogue',quiet)]:
            advertised=root/choice['preview']['patch_file'];advertised.write_text(json.dumps(choice['patch']))
            args=[str(cli),*choice['preview']['argv'][1:]]
            audition=subprocess.run(args,cwd=root,env=env,capture_output=True,timeout=60)
            answer=json.loads(audition.stdout);assert audition.returncode==0 and answer['ok'],answer
            assert (root/choice['preview']['contact_sheet']).is_file() and project.read_bytes()==before
            prediction=call('patch','--patch',advertised,'--dry-run')
            alternative=root/(label+'-project.json');alternative.write_text(json.dumps(prediction['project']))
            exported=root/(label+'-whole.mkv');call('render','-o',exported,path=alternative)
            exact=rational(choice['resolved_time'])
            oracle=b''.join(bytes([20+n%80,0,0] if F(n,25)<exact else [0,0,0])*w*h for n in range(frames))
            decoded=decode(exported);assert decoded==oracle and decode(exported,True)==pcm
            media=answer['media'];audition_path=root/(choice['id']+'.preview')
            assert decode(audition_path/'preview.mkv')==decoded[media['first_frame']*stride:media['end_frame']*stride]
            assert decode(audition_path/'preview.mkv',True)==pcm[media['first_sample']*4:media['end_sample']*4]
            shutil.copytree(audition_path,evidence/(label+'-advertised-preview'),dirs_exist_ok=True)
            for path in [advertised,alternative,exported]:shutil.copyfile(path,evidence/path.name)
        passed('both-returned-preview-argument-links-create-auditionable-alternatives-with-render-parity')
        applied=call('patch','--patch',patch_file);assert applied['applied']
        current=project.read_bytes();stale_output=root/'stale-preview'
        call('preview','--around-end','out','--proposal',patch_file,'-o',stale_output,error='stale_revision')
        assert project.read_bytes()==current and not stale_output.exists()
        patch_file.write_text(json.dumps(applied['inverse']));call('patch','--patch',patch_file)
        restored=json.loads(project.read_text());restored['revision']=1;assert restored==original
        project.write_bytes(before)
        assert asset_hashes=={p:hashlib.sha256(p.read_bytes()).hexdigest() for p in assets}
        passed('explicit-chosen-patch-only-and-inverse-restores-original-edit-assets-unchanged')
        # The start/end preview path also supports the last boundary at EOS.
        eos=copy.deepcopy(original);eos['clips']=eos['clips'][:1];eos['tracks']=eos['tracks'][:1];eos['audio']['channels']=1
        eos_path=root/'eos.json';eos_path.write_text(json.dumps(eos))
        eos_preview=call('preview','--around-end','out','-o',root/'eos-preview',path=eos_path)
        assert eos_preview['frames'][-1]['frame']==34
        passed('end-preview-at-EOS-reports-last-picture-without-inventing-following-frame')
        # Independent irregular display durations; fixed partial trim keeps its rational clock.
        ppm=[];durations=[F(1,25),F(2,25),F(1,25),F(3,25),F(1,25),F(2,25),F(1,25),F(2,25)]
        for n in range(8):
            path=root/f'vfr-{n}.ppm';path.write_bytes(b'P6\n16 16\n255\n'+bytes([20+n,0,0])*w*h);ppm.append(path)
        manifest=root/'vfr.txt';manifest.write_text(''.join(f"file '{p}'\nduration {float(d)}\n" for p,d in zip(ppm,durations)))
        vfr=root/'vfr.mov';run([ffmpeg,'-v','error','-f','concat','-safe','0','-i',manifest,'-fps_mode','vfr','-c:v','rawvideo','-threads','1',vfr])
        vfrdoc=copy.deepcopy(original);vfrdoc['assets'][0]['path']=vfr.name;vfrdoc['clips'][0]['range']['end']=q(F(2,5));project.write_text(json.dumps(vfrdoc))
        vfrrequest={'at':q(F(19,100)),'tolerance':q(F(0)),'intent':'nearest','protect_words':False}
        vfrreport=suggest(vfrrequest,None);vfrcut=vfrreport['candidates'][0]
        assert rational(vfrcut['resolved_time'])==F(19,100)
        assert rational(vfrcut['source_frame_before']['begin'])==F(4,25) and rational(vfrcut['source_frame_before']['end'])==F(7,25)
        assert vfrcut['patch']['operations'][0]['range']['end']==q(F(19,100));reports['VFR-exact']=vfrreport
        shutil.copyfile(vfr,evidence/vfr.name);passed('VFR-PTS-frame-identity-and-fixed-exact-trim-survive-ranking')
        project.write_text(json.dumps(original))
        fade=root/'fade.rgb';fade.write_bytes(b''.join(bytes([v])*3*w*h for v in [200]*20+[160,120,80,40,0]+[0]*7+[200]*8))
        fade_movie=root/'fade.mov';run([ffmpeg,'-v','error','-f','rawvideo','-pixel_format','rgb24','-video_size','16x16','-framerate','25','-i',fade,
                                      '-c:v','rawvideo','-threads','1',fade_movie])
        fade_doc=copy.deepcopy(original);fade_doc['assets'][0]['path']=fade_movie.name
        fade_doc['clips'][0]['range']['end']=q(F(9,10));project.write_text(json.dumps(fade_doc))
        fade_report=suggest({'at':q(F(1)),'tolerance':q(F(1,5)),'intent':'after-fade'},None)
        assert rational(fade_report['candidates'][0]['resolved_time'])==F(24,25)
        reports['after-fade']=fade_report;shutil.copyfile(fade_movie,evidence/fade_movie.name)
        assert rational(fade_report['candidates'][0]['delta_from_original'])==F(3,50)
        passed('after-fade-extends-source-handles-to-real-completion-not-current-trim-intersection')
        for name,tail in [('interrupted', [230]*6),('truncated', [])]:
            source=root/(name+'.rgb');source.write_bytes(b''.join(bytes([v])*3*w*h for v in [200]*5+[175,150,125,100]+tail))
            source_movie=root/(name+'.mov');run([ffmpeg,'-v','error','-f','rawvideo','-pixel_format','rgb24','-video_size','16x16','-framerate','25','-i',source,
                                               '-c:v','rawvideo','-threads','1',source_movie])
            incomplete_doc=copy.deepcopy(original);incomplete_doc['assets'][0]['path']=source_movie.name
            incomplete_doc['clips'][0]['range']['end']=q(F(8,25));project.write_text(json.dumps(incomplete_doc))
            incomplete=suggest({'at':q(F(8,25)),'tolerance':q(F(1,50)),'intent':'after-fade'},None)
            assert incomplete['no_match'] and not incomplete['candidates'] and any('incomplete fade_out' in u for u in incomplete['uncertainty'])
            reports['after-fade-'+name]=incomplete;shutil.copyfile(source_movie,evidence/source_movie.name)
        passed('after-fade-withholds-interrupted-and-source-truncated-ramp-endpoints')
        repeated=root/'repeated.rgb';repeated.write_bytes(b''.join(bytes([v])*3*w*h for v in [200,175,150,125,100,230]*105))
        repeated_movie=root/'repeated.mov';run([ffmpeg,'-v','error','-f','rawvideo','-pixel_format','rgb24','-video_size','16x16','-framerate','25','-i',repeated,
                                              '-c:v','rawvideo','-threads','1',repeated_movie])
        repeated_doc=copy.deepcopy(original);repeated_doc['assets'][0]['path']=repeated_movie.name
        repeated_doc['clips'][0]['range']['end']=q(F(4,25));project.write_text(json.dumps(repeated_doc))
        repeated_index=call('index-boundaries','--clip','out')
        events=[e for e in repeated_index['events'] if e['kind']=='fade_out']
        assert len(events)==105 and all(not e['evidence']['completed'] and e['evidence']['termination']=='hard_change' for e in events)
        repeated_request={'at':q(F(4,25)),'tolerance':q(F(1,50)),'intent':'after-fade'}
        repeated_report=suggest(repeated_request,None)
        assert repeated_report['no_match'] and not repeated_report['candidates']
        assert any('incomplete fade_out: hard_change (105 runs)'==u for u in repeated_report['uncertainty'])
        suggest(dict(repeated_request,unknown=1),None,error='invalid_request')
        reports['repeated-index']=repeated_index;reports['repeated-no-match']=repeated_report
        shutil.copyfile(repeated_movie,evidence/repeated_movie.name)
        passed('supported-repeated-incomplete-source-returns-structured-no-match-with-full-event-diagnostics')
        project.write_text(json.dumps(original))
        for config in [dict(request,tolerance=q(F(11))),dict(request,intent='unknown'),dict(request,limit=0),dict(request,unknown=1)]:
            suggest(config,error='invalid_request')
        legacy=json.loads((package/'share/doc/freej/editor/editor-example.json').read_text());legacy['assets'][0]['path']=movie.name
        legacy['clips'][0].update(audio_stream=None,range={'unit':'frames','start':0,'end':25});project.write_text(json.dumps(legacy))
        suggest(request,None,error='unavailable_capability');call('validate')
        passed('strict-request-validation-and-explicit-v1-proposal-capability-preserve-existing-extraction')
        for name,report in reports.items():(evidence/(name+'.json')).write_text(json.dumps(report,indent=2))
        (evidence/'original.json').write_text(json.dumps(original,indent=2));(evidence/'words.json').write_text(json.dumps(words,indent=2))
        for path in assets:shutil.copyfile(path,evidence/path.name)
        (evidence/'summary.json').write_text(json.dumps({'cases':count,'independent_hits':[str(v) for v in hits],
            'protected_word':['9/10','28/25'],'expected_dialogue_gap':'6/5',
            'expected_music_hit':'1 +/- 64/8000','observed_music_time':str(music_time),'observed_dialogue_time':str(rational(quiet['resolved_time'])),
            'misses':0,'false_alarms':0},indent=2))
    print('PASS edit-rank',count,'cases')
if __name__=='__main__':main()
