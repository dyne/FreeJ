"""Observe an unapplied candidate and the same saved revision on real SDL devices."""
from array import array
import copy
import ctypes as C
import hashlib
import json
import os
from pathlib import Path
import shutil
import subprocess
import wave

from test_probe import run


def exercise(cli, root):
    from test_play import await_footer_focus, await_title, capture_window, key, owned, playback_environment, x11, xlib
    root = Path(os.environ.get('FREEJ_PROPOSAL_EVIDENCE_DIR',root))
    root.mkdir(parents=True,exist_ok=True)
    media = root/'inputs';media.mkdir()
    q = lambda n: {'num':n,'den':1}
    raw=media/'base.rgb';raw.write_bytes(bytes([32,64,96])*64*64*50)
    movie=media/'base.mov'
    run(['ffmpeg','-v','error','-f','rawvideo','-pixel_format','rgb24','-video_size','64x64',
         '-framerate','25','-i',raw,'-c:v','rawvideo','-threads','1',movie])
    tone=media/'bass.wav'
    with wave.open(str(tone),'wb') as stream:
        stream.setparams((2,2,48000,0,'NONE','not compressed'))
        stream.writeframes(array('h',[8192]*96000*2).tobytes())
    font=media/'font.ttf';shutil.copyfile(Path(__file__).parent/'fonts/DejaVuSans.ttf',font)
    title={'id':'heading','text':'BASS','begin':q(0),'end':q(2),
           'font':{'path':font.name,'sha256':hashlib.sha256(font.read_bytes()).hexdigest()},
           'size':90,'wrap_width':800,'align':'left','padding':0,'foreground':'#ffffffff',
           'background':'#00000000','outline':{'width':0,'color':'#00000000'},
           'safe':{'left':0,'top':0,'right':0,'bottom':0},
           'transform':{'x':60,'y':60,'scale':q(1),'rotation':0}}
    def clip(id,asset,track,audio):
        return {'id':id,'asset':asset,'track':track,'stream':0,'at':q(0),
                'range':{'unit':'time','start':q(0),'end':q(2)},'fade_in':q(0),'fade_out':q(0),
                'transform':None if audio else {'fit':'fit','rotation':0,'crop':None}}
    doc={'format':'freej-edit','version':2,'id':'proposal-fixture','revision':1,
         'assets':[{'id':'visual','path':movie.name},{'id':'tone','path':tone.name}],
         'tracks':[{'id':'picture','kind':'video'},{'id':'bass','kind':'audio'}],
         'clips':[clip('image','visual','picture',False),clip('sound','tone','bass',True)],
         'layouts':[{'id':'Landscape','canvas':{'width':1920,'height':1080}},
                    {'id':'Portrait','canvas':{'width':1080,'height':1920}}],
         'default_layout':'Landscape','titles':[title],'cadence':q(25),
         'audio':{'sample_rate':48000,'channels':2},'analysis_cache':'analysis-cache'}
    project=media/'project.json';project.write_text(json.dumps(doc))
    patch=media/'candidate.json'
    request={'format':'freej-edit-patch','version':1,'expected_revision':1,'operations':[
        {'op':'update_title','id':'heading','value':dict(title,transform=dict(title['transform'],x=160,y=160))},
        {'op':'set_track_mix','track':'bass','value':{'gain':.25}},
        {'op':'add_reaction','id':'pulse','value':{'id':'pulse','target':{'kind':'clip','id':'image','parameter':'opacity'},
         'tap':'source:sound','feature':'peak','analysis':{'window':512,'hop':64,'channel_mix':'mean'},
         'gain':.01,'bias':.8,'min':0,'max':1,'attack':q(0),'release':q(0)}}]}
    patch.write_text(json.dumps(request))
    def files():
        return {str(p.relative_to(media)):hashlib.sha256(p.read_bytes()).hexdigest()
                for p in media.rglob('*') if p.is_file()}
    def json_call(verb,*args,error=None):
        result=subprocess.run([str(cli),'edit',verb,str(project),*map(str,args),'--json'],
                              capture_output=True,timeout=30)
        report=json.loads(result.stdout)
        if error: assert result.returncode==2 and report['error']['code']==error,report
        else: assert result.returncode==0 and report['ok'],(report,result.stderr)
        return report
    def resize(display,window,w,area,footer):
        display.x.XResizeWindow.argtypes=(C.c_void_p,C.c_ulong,C.c_uint,C.c_uint)
        display.x.XResizeWindow.restype=C.c_int
        display.x.XResizeWindow(display.ptr,window,w,area+footer)
        display.x.XSync(C.c_void_p(display.ptr),0)
        # A transport event is acknowledged after the pending resize event.
        key(display,window,0xff53)
    def shot(display,window,process,case,w,area,proposed):
        resize(display,window,w,area,96 if proposed else 72)
        await_title(display,process,'Sequence 00:00:00.040','Paused')
        rgb,width,height=capture_window(display,window,root/(case+'.png'))
        assert (width,height)==(w,area+(96 if proposed else 72)),(width,height)
        if proposed:
            assert tuple(rgb[(area*w)*3:(area*w)*3+3])==(74,49,12)
            ink=sum(rgb[i:i+3]==b'\xff\xde\x9a' for i in range(area*w*3,(area+24)*w*3,3))
            assert ink>100,'proposal indicator text must be visible'
        picture=bytes(rgb[:area*w*3])
        assert picture.count(b'\xff\xff\xff')>20,'candidate title ink must be visible'
        return picture
    def pcm(case):
        values=array('f',(root/(case+'.raw')).read_bytes())
        first=next(i for i,v in enumerate(values) if v)
        last=len(values)-next(i for i,v in enumerate(reversed(values)) if v)
        heard=values[first:last]
        expected=array('f',[.0625])*96000*2
        assert heard==expected,(case,len(heard),len(expected),min(heard),max(heard))
        return hashlib.sha256(heard.tobytes()).hexdigest()
    observations=[];candidates={}
    # Establish real saved note and approval history before starting a trial.
    with x11(root,os.environ.copy()) as name:
        display=xlib['Display'](name)
        try:
            env=playback_environment(name,os.devnull)
            command=[cli,'edit','preview',project,'--screen','--layout','Landscape','--pause-at','00:00:00']
            with owned(command,root,env,'saved-history') as process:
                window=await_title(display,process,'Landscape','Paused')
                key(display,window,ord('n'));await_title(display,process,'Add note')
                for c in 'saved': key(display,window,ord(c))
                key(display,window,0xff0d);await_title(display,process,'Saved note-1')
                key(display,window,ord('a'));await_title(display,process,'Confirm approval')
                key(display,window,0xff0d);await_title(display,process,'Approved Landscape')
                key(display,window,ord('q'));assert process.wait(timeout=5)==0
        finally: display.x.XCloseDisplay(display.ptr)
    history=Path(str(project)+'.notes.json');saved_history=history.read_bytes()
    assert len(json.loads(saved_history)['notes'])==len(json.loads(saved_history)['approvals'])==1
    baseline=files();(root/'before-discard.json').write_text(json.dumps(baseline,indent=2))
    cases=[(screen,layout) for screen in ['1280x900x24','800x600x24'] for layout in ['Landscape','Portrait']]
    for index,(screen,layout) in enumerate(cases):
        case=screen+'-'+layout;work=root/case;work.mkdir()
        w,area=(1000,500) if screen.startswith('1280') and layout=='Landscape' else (500,650) if screen.startswith('1280') else (600,380) if layout=='Landscape' else (460,380)
        with x11(work,os.environ.copy(),screen=screen) as name:
            display=xlib['Display'](name)
            try:
                label=case+'-proposal'
                env=playback_environment(name,root/(label+'.raw'))
                env.update(PATH='/no-runtime-tools',HOME=str(root))
                command=[cli,'edit','preview',project,'--screen','--proposal',patch,'--layout',layout,
                         '--pause-at','00:00:00','--timings']
                with owned(command,root,env,label) as process:
                    window=await_title(display,process,'Proposal (not saved)',layout,'Paused')
                    for c in ['n','a']: key(display,window,ord(c))
                    key(display,window,0xff09);await_footer_focus(display,window,209,20)
                    key(display,window,0xff09);await_footer_focus(display,window,204,55)
                    # The next available control is Reload, skipping note/approval.
                    picture=shot(display,window,process,label,w,area,True)
                    await_title(display,process,layout,'Sequence 00:00:00.040','Paused')
                    key(display,window,ord('l'))
                    await_title(display,process,'Proposal (not saved)','Portrait' if layout=='Landscape' else 'Landscape')
                    key(display,window,ord('l'));await_title(display,process,'Proposal (not saved)',layout)
                    key(display,window,0xff51);await_title(display,process,'Sequence 00:00:00.000','Paused')
                    key(display,window,0x20);await_title(display,process,'Proposal (not saved)','End')
                    assert files()==baseline,'trial changed project, inputs, locks, caches or history'
                    if index==len(cases)-1:
                        # Explicit apply is the only project/history boundary crossed.
                        applied=json_call('patch','--patch',patch)
                        assert applied['revision']==2
                        key(display,window,ord('r'));await_title(display,process,'Reloaded revision 2')
                        assert 'Proposal' not in display.window_title(window)
                        saved_title=display.window_title(window).split(' | Reloaded revision 2',1)[0]
                        key(display,window,ord('a'));await_title(display,process,'Confirm approval')
                        key(display,window,0xff1b);await_title(display,process,saved_title,exact=True)
                        key(display,window,ord('n'));await_title(display,process,'Add note')
                        key(display,window,0xff1b);await_title(display,process,saved_title,exact=True)
                        assert history.read_bytes()==saved_history
                    key(display,window,ord('q') if index==len(cases)-1 else 0xff1b if index%2 else ord('q'))
                    assert process.wait(timeout=5)==0
                if index<len(cases)-1: assert files()==baseline
                assert 'encoder' not in (root/(label+'.log')).read_text().lower()
                digest=pcm(label);candidates[case]=(picture,digest,w,area)
                observations.append(dict(case=case,proposal=label+'.png',pcm=label+'.raw',activePcmSha256=digest))
            finally: display.x.XCloseDisplay(display.ptr)
    # The same saved candidate must present identical picture pixels and PCM.
    for screen,layout in cases:
        case=screen+'-'+layout;picture,digest,w,area=candidates[case]
        with x11(root/case,os.environ.copy(),screen=screen) as name:
            display=xlib['Display'](name)
            try:
                label=case+'-applied';env=playback_environment(name,root/(label+'.raw'))
                env.update(PATH='/no-runtime-tools',HOME=str(root))
                command=[cli,'edit','preview',project,'--screen','--layout',layout,'--pause-at','00:00:00']
                with owned(command,root,env,label) as process:
                    window=await_title(display,process,layout,'Paused')
                    assert 'Proposal' not in display.window_title(window)
                    assert shot(display,window,process,label,w,area,False)==picture
                    key(display,window,0xff51);await_title(display,process,'Sequence 00:00:00.000','Paused')
                    key(display,window,0x20);await_title(display,process,'End')
                    key(display,window,ord('q'));assert process.wait(timeout=5)==0
                assert pcm(label)==digest
                assert history.read_bytes()==saved_history
            finally: display.x.XCloseDisplay(display.ptr)
    before=files()
    # Staleness and incompatible grammar fail before opening any device.
    bad_env=dict(os.environ,SDL_VIDEO_DRIVER='freej-invalid-driver')
    for args,code in [(['preview',project,'--screen','--proposal',patch],'stale_revision'),
                      (['play',project,'--proposal',patch],'invalid_request'),
                      (['preview',project,'--screen','--proposal',patch,'--note','note-1'],'invalid_request'),
                      (['preview',project,'--screen','--proposal',patch,'--proposal',patch],'invalid_request')]:
        result=subprocess.run([str(cli),'edit',*map(str,args),'--json'],env=bad_env,capture_output=True,timeout=15)
        report=json.loads(result.stdout)
        assert result.returncode==2 and report['error']['code']==code,report
    assert files()==before
    (root/'proposal-observations.json').write_text(json.dumps(observations,indent=2)+'\n')
    (root/'after-saved-history.json').write_bytes(saved_history)
    print('PASS proposal indicator at 1280x900/800x600 in both layouts, candidate/applied picture and exact device PCM, discard bytes, saved review controls, apply/reload and stale grammar')
