#!/usr/bin/env python3
"""Installed effect identity, controls, exact pixels and swatch contracts."""
from fractions import Fraction as F
import copy
import hashlib
import importlib.util
import json
import os
import select
from pathlib import Path
import shutil
import subprocess
import sys

sys.dont_write_bytecode = True
from test_probe import run
from test_resolve import workspace, document_time as q


def placement_oracles(cli,root,env,original,brightness,invert,pictures,catalog,evidence,passed):
    """Independent order/clock pixels at each saved picture boundary."""
    font=Path(__file__).parent/'fonts/DejaVuSans.ttf';shutil.copyfile(font,root/'placement-font.ttf')
    path=root/'placements.json';serial=0;observations=[]
    def control(value,keys=()):return dict(value=value,interpolation='linear',keys=[dict(at=q(F(n,25)),value=v) for n,v in keys])
    def effect(name,plugin,parameters=None,**extra):return dict(id=name,plugin=plugin['id'],bypass=False,parameters=parameters or {},**extra)
    doc=copy.deepcopy(original);doc.pop('canvas');doc['layouts']=[dict(id='Square',canvas=dict(width=32,height=32)),dict(id='Wide',canvas=dict(width=64,height=32))];doc['default_layout']='Square'
    a=doc['clips'][0];a['id']='shot-a';a['transform']['fit']='fill'
    b=copy.deepcopy(a);b['id']='shot-b';b['at']=q(F(5,25));doc['clips'].append(b)
    a['effects']=[effect('a-grade',brightness,dict(p1=control(.75))),effect('a-invert',invert)]
    b['effects']=[effect('b-grade',brightness,dict(p1=control(.5)))]
    base=copy.deepcopy(doc)
    def call(document,command,*args,error=False):
        path.write_text(json.dumps(document))
        result=subprocess.run([str(cli),'edit',command,str(path),*map(str,args),'--json'],env=env,capture_output=True,timeout=60)
        answer=json.loads(result.stdout)
        assert (result.returncode!=0)==error,(command,answer,result.stderr)
        return answer
    def decode(output):return run(['ffmpeg','-v','error','-i',output,'-pix_fmt','rgb24','-fps_mode','passthrough','-f','rawvideo','-']).stdout
    def render(document,layout='Square'):
        nonlocal serial
        serial+=1;output=root/f'placement-{serial}.mkv'
        call(document,'render','--layout',layout,'-o',output)
        return decode(output)
    def bright(picture,value=.75):
        offset=int((value-.5)*512)
        return bytes(min(255,p+((256-p)*offset)//256) for p in picture)
    def inv(picture):return bytes(255-p for p in picture)
    def fitted(picture,w,h,small=False):
        scale=max(F(w,16),F(h,16))*(F(1,2) if small else 1);left=F(w-16*scale,2)+(8 if small else 0);top=F(h-16*scale,2)
        result=bytearray(w*h*3);mask=[]
        for y in range(h):
            for x in range(w):
                sx=(F(2*x+1,2)-left)/scale;sy=(F(2*y+1,2)-top)/scale
                if 0<=sx<16 and 0<=sy<16:
                    i=(y*w+x)*3;j=(int(sy)*16+int(sx))*3;result[i:i+3]=picture[j:j+3];mask.append(i)
        return bytes(result),mask
    # Noncommuting order and bypass, with two occurrences of the same plugin.
    expected=[inv(bright(fitted(p,32,32)[0])) for p in pictures]+[fitted(p,32,32)[0] for p in pictures]
    assert render(doc)==b''.join(expected)
    doc['clips'][0]['effects'].reverse();assert render(doc)==b''.join([bright(inv(fitted(p,32,32)[0])) for p in pictures]+expected[5:])
    doc=copy.deepcopy(base);doc['clips'][0]['effects'][0]['bypass']=True
    assert render(doc)==b''.join([inv(fitted(p,32,32)[0]) for p in pictures]+expected[5:])
    passed('clip-filter-order-bypass-and-independent-occurrence-controls')
    translucent=copy.deepcopy(base);translucent['clips'][1]['at']=q(F(0));translucent['clips'][1]['range']['start']=1
    for c in translucent['clips']:
        c['effects']=[];c['transform']['controls']=dict(opacity=control(.5))
    translucent['tracks'][0]['effects']=[effect('transparent-track',invert)]
    alpha_expected=[]
    for n in range(5):
        a=fitted(pictures[n],32,32)[0]
        if n<4:
            b=fitted(pictures[n+1],32,32)[0]
            mixed=bytes((y*255+x*128+191)//383 for x,y in zip(a,b));alpha=192
        else:mixed=a;alpha=128
        alpha_expected.append(bytes(((255-v)*alpha+127)//255 for v in mixed))
    assert render(translucent)==b''.join(alpha_expected)
    translucent['tracks'][0]['effects'][0]['bypass']=True
    bypass_expected=[]
    for n in range(5):
        a=fitted(pictures[n],32,32)[0]
        if n<4:
            b=fitted(pictures[n+1],32,32)[0]
            bypass_expected.append(bytes((y+(x+1)//2+1)//2 for x,y in zip(a,b)))
        else:bypass_expected.append(bytes((v+1)//2 for v in a))
    assert render(translucent)==b''.join(bypass_expected),'bypassed track chain changed alpha rounding'
    passed('straight-alpha-overlapping-clips-through-a-composited-track-filter')
    # The second occurrence starts its local automation at zero despite its
    # nonzero placement; opting into project time changes the same pixels.
    doc=copy.deepcopy(base)
    for n,c in enumerate(doc['clips']):c['effects']=[effect(f'clock-{n}',brightness,dict(p1=control(.5,[(0,.5),(4,.75)])))]
    expected_clock=[bright(fitted(p,32,32)[0],.5+n/16) for n,p in enumerate(pictures)]
    assert render(doc)==b''.join(expected_clock*2)
    explanation=call(doc,'explain','--frame',5)['scoped_effects'];entry=next(x for x in explanation if x['target']=='shot-b')['effects'][0]
    assert entry['clock']=='local' and entry['time']==q(F(0)) and entry['parameters']['p1']==.5
    doc['clips'][1]['effects'][0]['clock']='project'
    assert render(doc)==b''.join(expected_clock+[bright(fitted(p,32,32)[0]) for p in pictures])
    passed('clip-local-and-project-automation-clocks-at-distinct-occurrences')
    # Track filters must finish before the ungraded upper track. Master
    # before-title processing protects the opaque title raster; later stages
    # process that raster too. Existing effects remain the final filter list.
    doc=copy.deepcopy(base);doc['tracks'][0]['effects']=[effect('track-invert',invert)]
    doc['tracks'].append(dict(id='overlay',kind='video'))
    overlay=copy.deepcopy(original['clips'][0]);overlay.update(id='overlay-shot',track='overlay')
    overlay['transform']=dict(fit='fill',rotation=0,crop=None,controls=dict(scale=control(.5),x=control(8)))
    doc['clips'].append(overlay)
    title=dict(id='title',text='I',begin=q(F(0)),end=q(F(10,25)),font=dict(path='placement-font.ttf',sha256=hashlib.sha256(font.read_bytes()).hexdigest()),
               size=8,wrap_width=16,align='left',padding=2,foreground='#ffffffff',background='#f02010ff',
               outline=dict(width=0,color='#00000000'),safe=dict(left=0,right=0,top=0,bottom=0),transform=dict(x=0,y=0,scale=q(F(1)),rotation=0))
    for layout,w,h in [('Square',32,32),('Wide',64,32)]:
        size=w*h*3
        reference=copy.deepcopy(doc);reference['tracks'][0].pop('effects')
        for c in reference['clips']:c.pop('effects',None)
        reference['titles']=[title];title_pixels=render(reference,layout)
        info=call(dict(reference,default_layout=layout),'validate')['resolved']['titles'][0]['painted_bounds']
        assert info and info['width']>0 and info['height']>0
        for titles_on in [False,True]:
            for stage in ['clip','track','pre','post','legacy']:
                candidate=copy.deepcopy(doc)
                if stage=='clip':candidate['tracks'][0].pop('effects')
                if titles_on:candidate['titles']=[title]
                if stage in ['pre','post','legacy']:candidate['master_effects']=dict(before_titles=[effect('master-pre',brightness,dict(p1=control(.75)))])
                if stage in ['post','legacy']:candidate['master_effects']['after_titles']=[effect('master-post',invert)]
                if stage=='legacy':candidate['effects']=[effect('legacy-last',brightness,dict(p1=control(.75)))]
                expected=[]
                for n in range(10):
                    raw=fitted(pictures[n%5],w,h)[0];picture=inv(bright(raw)) if n<5 else raw
                    if stage!='clip':picture=inv(picture)
                    picture=bytearray(picture)
                    if n<5:
                        pixels,mask=fitted(pictures[n],w,h,True)
                        for i in mask:picture[i:i+3]=pixels[i:i+3]
                    if stage in ['pre','post','legacy']:picture=bytearray(bright(picture))
                    if titles_on:
                        for y in range(info['y'],info['y']+info['height']):
                            for x in range(info['x'],info['x']+info['width']):
                                i=(y*w+x)*3;picture[i:i+3]=title_pixels[n*size+i:n*size+i+3]
                    if stage in ['post','legacy']:picture=bytearray(inv(picture))
                    if stage=='legacy':picture=bytearray(bright(picture))
                    expected.append(bytes(picture))
                actual=render(candidate,layout);assert actual==b''.join(expected),(layout,titles_on,stage,'placement order')
                swatch=root/f'placement-swatch-{layout}-{titles_on}-{stage}'
                call(candidate,'swatch','--layout',layout,'--frame',6,'-o',swatch)
                assert decode(swatch/'after.bmp')==expected[6],(layout,titles_on,stage,'swatch')
                if titles_on and stage=='legacy':
                    preview=root/f'placement-preview-{layout}'
                    report=call(candidate,'preview','--layout',layout,'--around','shot-b','--context-frames',2,'-o',preview)
                    span=report['media'];assert decode(preview/'preview.mkv')==actual[span['first_frame']*size:span['end_frame']*size]
                    if shutil.which('Xvfb'):
                        from test_play import await_title,capture_window,key,playback_environment,x11,xlib
                        with x11(root,os.environ.copy()) as name:
                            display=xlib['Display'](name)
                            player_env=playback_environment(name,os.devnull);player_env.update(HOME=env['HOME'],PATH='/no-runtime-tools')
                            for setting in ['FREEJ_EFFECT_TRACE','FREEJ_EFFECT_TRACE_SETS']:
                                if setting in env:player_env[setting]=env[setting]
                            command=[str(cli),'edit','play',str(path),'--layout',layout,'--start','00:00:00','--pause-at','00:00:00']
                            try:
                                with (root/f'placement-player-{layout}.log').open('wb') as log,subprocess.Popen(command,env=player_env,stdout=log,stderr=log) as player:
                                    try:
                                        window=await_title(display,player,layout,'Sequence 00:00:00.000','Paused')
                                        for step in range(1,7):
                                            key(display,window,0xff53)
                                            await_title(display,player,layout,f'Sequence 00:00:00.{step*40:03d}','Paused')
                                        screen,ww,hh=capture_window(display,window,root/f'placement-player-{layout}.png')
                                        # These tiny canvases fit at native pixel size above the 72px footer.
                                        left=(ww-w)//2;top=(hh-72-h)//2
                                        visible=b''.join(bytes(screen[((top+y)*ww+left)*3:((top+y)*ww+left+w)*3]) for y in range(h))
                                        assert visible==expected[6],(layout,'player differs from export')
                                        shutil.copyfile(root/f'placement-player-{layout}.png',evidence/f'placement-player-{layout}.png')
                                        key(display,window,ord('q'));assert player.wait(timeout=5)==0
                                    finally:
                                        if player.poll() is None:player.kill();player.wait(timeout=5)
                            finally:display.x.XCloseDisplay(display.ptr)
                        shutil.copyfile(root/f'placement-player-{layout}.log',evidence/f'placement-player-{layout}.log')
                observations.append(dict(layout=layout,titles=titles_on,stage=stage,frames=10,max_error=0))
    passed('clip-track-pre-title-post-title-and-legacy-order-exact-across-two-layouts-titles-swatch-player-preview-export')
    # A temporal plugin instance must not carry the first occurrence's history
    # into a later occurrence using the same stable plugin ID.
    history=next((e for e in catalog if e['id']=='builtin:delay0r'),None)
    if history:
        doc=copy.deepcopy(base);doc['clips'][1]['range']['start']=2
        for n,c in enumerate(doc['clips']):c['effects']=[effect(f'history-{n}',history,dict(p1=control(1)),clock='project')]
        actual=render(doc);expected=[fitted(pictures[0],32,32)[0]]*5+[fitted(pictures[2],32,32)[0]]*3
        assert actual==b''.join(expected)
        for n in [6,2,7]:
            swatch=root/f'placement-history-{n}';call(doc,'swatch','--frame',n,'-o',swatch);assert decode(swatch/'after.bmp')==expected[n]
        passed('separate-stateful-clip-instances-sharing-plugin-ID-and-seek-replay')
    invalid=copy.deepcopy(base);invalid['tracks'][0]['effects']=[effect('a-grade',invert)]
    assert call(invalid,'validate',error=True)['error']['code']=='invalid_request'
    invalid=copy.deepcopy(base);invalid['clips'][1]['effects'][0]['clock']='source'
    assert call(invalid,'validate',error=True)['error']['code']=='invalid_request'
    invalid=copy.deepcopy(base);invalid['clips'][1]['effects'][0]['parameters']['p1']=control(.5,[(6,.75)])
    assert call(invalid,'validate',error=True)['error']['code']=='invalid_request'
    invalid=copy.deepcopy(base);invalid['tracks'].append(dict(id='sound',kind='audio',effects=[effect('sound-grade',invert)]))
    assert call(invalid,'validate',error=True)['error']['code']=='invalid_request'
    passed('placement-ID-clock-duration-and-audio-track-errors-rejected')
    (evidence/'placement-oracles.json').write_text(json.dumps(observations,indent=2)+'\n')


def main():
    build,profile,compiler = Path(sys.argv[1]).resolve(),sys.argv[2],sys.argv[3]
    cache=dict(line.split('=',1) for line in (build/'CMakeCache.txt').read_text().splitlines() if '=' in line and not line.startswith(('#','//')))
    directory_backend=cache['FREEJ_FREI0R_BACKEND_RESOLVED:INTERNAL']=='DIRECTORY'
    ffmpeg=shutil.which('ffmpeg')
    evidence=build/'tests/edit-effects-evidence';evidence.mkdir(parents=True,exist_ok=True)
    count=0
    def passed(name):
        nonlocal count
        count+=1;print('PASS',name,flush=True)
    with workspace(build) as root:
        package=root/'package';run(['cmake','--install',build,'--prefix',package])
        assert list(package.rglob('editor-control.schema.json')), 'automation schema must be installed'
        cli=package/'bin/freej'
        home=root/'home';plugins=home/'.freej/plugins';plugins.mkdir(parents=True)
        env=dict(os.environ,HOME=str(home),PATH='/no-runtime-tools',SDL_VIDEODRIVER='freej-invalid-driver',
                 FREEJ_EFFECT_TRACE=str(root/'trace'))
        for key in ['DISPLAY','WAYLAND_DISPLAY','PULSE_SERVER','PIPEWIRE_REMOTE']:env.pop(key,None)
        if directory_backend:
            sdk=Path(cache['pkgcfg_lib_SDL_SDL3:FILEPATH']).parents[3]
            for name in ['invert0r','brightness','onecol0r']:
                shutil.copyfile(sdk/f'effects/modules/{name}.so',plugins/(name+'.so'))
            spec=importlib.util.spec_from_file_location('fixture_builder',Path(__file__).parents[1]/'show-replay/test-effects.py')
            fixture=importlib.util.module_from_spec(spec);spec.loader.exec_module(fixture)
            os.environ['CC']=compiler
            for name in ['typed-a','typed-b']:
                fixture.build_fixture(plugins,name,'Clock filter',0,1,['-DEDITOR_PARAMETERS'])
            fixture.build_fixture(plugins,'mixer','Clock mixer',2,2,[])
            fixture.build_fixture(plugins,'temporal','Temporal fixture',0,0,['-DTEMPORAL=1'])
        def direct(*args,error=None):
            result=subprocess.run([str(cli),'edit',*map(str,args),'--json'],capture_output=True,env=env,timeout=60)
            assert result.stdout,(result.returncode,result.stderr)
            answer=json.loads(result.stdout)
            if error is None:assert result.returncode==0 and answer['ok'],(answer,result.stderr)
            else:assert result.returncode!=0 and answer['error']['code']==error,answer
            return answer
        catalog=direct('capabilities')
        assert catalog['profile']==profile and len(catalog['executable_sha256'])==64
        assert catalog['clip_controls']['opacity']=={'min':0,'max':1,'default':1}
        effects=catalog['effects'];assert len({e['id'] for e in effects})==len(effects)
        def named(name):return next(e for e in effects if e['display_name'].lower()==name.lower())
        invert,brightness=named('invert0r'),named('brightness')
        assert brightness['parameters'][0]['id']=='p1' and brightness['parameters'][0]['type']=='number'
        assert brightness['parameters'][0]['default']==0.5 and brightness['parameters'][0]['domain']=={'min':0,'max':1,'components':1}
        assert brightness['parameters'][0]['interpolation']==['hold','linear','ease-in-out']
        for e in effects:
            assert len(e['build_sha256'])==64 and e['provider_id'] in ['frei0r.directory','frei0r.builtin']
            assert e['plugin_id'] and isinstance(e['parameters'],list)
            if e['provider_id']=='frei0r.directory':
                assert e['plugin_id']==e['build_sha256']==hashlib.sha256(Path(e['registration']).read_bytes()).hexdigest()
                assert e['id']=='directory:'+e['plugin_id']
            else:
                assert e['id']=='builtin:'+e['plugin_id'] and e['build_sha256']==catalog['executable_sha256']
        (evidence/'catalog.json').write_text(json.dumps(catalog,indent=2))
        provider_evidence=evidence/'providers';provider_evidence.mkdir(exist_ok=True)
        for module in plugins.glob('*.so'):shutil.copyfile(module,provider_evidence/module.name)
        passed('real-installed-catalog-stable-provider-plugin-parameter-IDs-defaults-domain-build')
        if directory_backend:
            duplicates=[e for e in effects if e['display_name']=='Clock filter']
            assert len(duplicates)==2 and duplicates[0]['id']!=duplicates[1]['id']
            assert [p['type'] for p in duplicates[0]['parameters']]==['boolean','number','color','position','string']
            assert duplicates[0]['parameters'][0]['default'] is True
            assert duplicates[0]['parameters'][4]['supported'] is True
            assert duplicates[0]['parameters'][4]['default'] == 'default text'
            assert duplicates[0]['parameters'][4]['interpolation'] == ['hold']
            assert named('Clock mixer')['plugin_type']=='mixer2' and named('Clock mixer')['render_supported'] is False
            assert duplicates[0]['evaluation']['repeatability']=='unverified'
            passed('duplicate-display-names-retained-by-content-ID-and-owned-string-defaults')
        else:
            assert {'builtin:brightness','builtin:invert0r','builtin:onecol0r'} <= {e['id'] for e in effects}
            passed('static-closed-builtin-catalog-no-directory-provider')
        movie=root/'base.mov';raw=root/'base.rgb'
        pictures=[b''.join(bytes([20+n*5+x*3,40+y*4,80+n*3]) for y in range(16) for x in range(16)) for n in range(5)]
        raw.write_bytes(b''.join(pictures))
        run([ffmpeg,'-v','error','-f','rawvideo','-pixel_format','rgb24','-video_size','16x16','-framerate','25','-i',raw,
             '-c:v','rawvideo','-threads','1',movie])
        source_digest=hashlib.sha256(movie.read_bytes()).hexdigest()
        def control(value,keys=(),interpolation='hold'):
            return {'value':value,'interpolation':interpolation,'keys':[{'at':q(F(frame,25)),'value':value} for frame,value in keys]}
        def effect(name,plugin,parameters=None,bypass=False):return {'id':name,'plugin':plugin['id'],'bypass':bypass,'parameters':parameters or {}}
        doc={'format':'freej-edit','version':2,'id':'project','revision':1,'assets':[{'id':'asset','path':movie.name}],
             'tracks':[{'id':'track','kind':'video'}],'clips':[{'id':'clip','asset':'asset','track':'track','stream':0,'at':q(F(0)),
              'range':{'unit':'frames','start':0,'end':5},'fade_in':q(F(0)),'fade_out':q(F(0)),
              'transform':{'fit':'fit','rotation':0,'crop':None}}],
             'canvas':{'width':16,'height':16},'cadence':q(F(25)),'audio':{'sample_rate':48000,'channels':2}}
        project,output=root/'project.json',root/'output.mkv'
        def call(command,*args,error=None):
            project.write_text(json.dumps(doc));return direct(command,project,*args,error=error)
        def render():
            answer=call('render','-o',output)
            assert answer['frames']==5
            return run([ffmpeg,'-v','error','-i',output,'-pix_fmt','rgb24','-fps_mode','passthrough','-f','rawvideo','-']).stdout
        placement_oracles(cli,root,env,doc,brightness,invert,pictures,effects,evidence,passed)
        numeric=control(0.5,[(0,0.5),(4,1)],'linear')
        from native_design_patch_fixture import effects as patch_effects
        patch_effects(cli,root,env,doc,brightness,invert,passed)
        doc['effects']=[effect('bright',brightness,{'p1':numeric}),effect('invert',invert)]
        assert call('validate')['project']==doc
        expected=[];explained=[]
        for n,picture in enumerate(pictures):
            value=0.5+n/8;offset=n*64
            expected.append(bytes(255-min(255,p+((256-p)*offset)//256) for p in picture))
            report=call('explain','--frame',n)
            explained.append(report)
            assert [e['id'] for e in report['effects']]==['bright','invert']
            assert report['effects'][0]['parameters']['p1']==value
            assert report['effects'][0]['time']==q(F(n,25))
        actual=render();assert actual==b''.join(expected)
        (evidence/'brightness-invert.rgb').write_bytes(actual)
        (evidence/'explain-frames.json').write_text(json.dumps(explained,indent=2))
        passed('linear-native-numeric-values-and-all-five-decoded-frames-exact')
        swatch=root/'swatch'
        call('swatch','--frame',3,'-o',swatch)
        before=run([ffmpeg,'-v','error','-i',swatch/'before.bmp','-pix_fmt','rgb24','-f','rawvideo','-']).stdout
        after=run([ffmpeg,'-v','error','-i',swatch/'after.bmp','-pix_fmt','rgb24','-f','rawvideo','-']).stdout
        assert before==pictures[3] and after==expected[3]
        snapshot=json.loads((swatch/'swatch.json').read_text())
        assert snapshot['frame']==3 and snapshot['time']==q(F(3,25))
        assert snapshot['explain']['effects'][0]['parameters']['p1']==0.875
        for p in swatch.iterdir():shutil.copyfile(p,evidence/p.name)
        call('swatch','--frame',3,'-o',swatch,error='invalid_request')
        passed('chosen-frame-before-after-swatch-uses-normal-timeline-and-preserves-existing-destination')
        doc["picture_fade_out"]=q(F(4,25))
        with_fade=render()
        for n,pixels in enumerate(expected):
            weight=min(F(1),F(5-n,4))
            oracle=bytes(int(v*weight+F(1,2)) for v in pixels)
            assert with_fade[n*len(pixels):(n+1)*len(pixels)]==oracle
        del doc["picture_fade_out"]
        passed("fade follows the complete ordered brightness and invert chain")
        doc['effects'].reverse()
        assert render()==b''.join(bytes(min(255,255-p+((1+p)*n*64)//256) for p in picture) for n,picture in enumerate(pictures))
        doc['effects']=[effect('bright',brightness,{'p1':numeric},True),effect('invert',invert)]
        assert render()==b''.join(bytes(255-p for p in picture) for picture in pictures)
        doc['effects'][0]['bypass']=False;doc['effects'][0]['parameters']['p1']['interpolation']='hold'
        assert render()==b''.join(bytes(255-p for p in picture) if n<4 else bytes(len(picture)) for n,picture in enumerate(pictures))
        passed('ordered-effects-bypass-and-numeric-hold')
        doc['effects']=[]
        controls={'opacity':control(0.5,[(0,0.5),(4,1)],'linear'),
                  'x':control(0,[(0,0),(4,2)],'linear'),'y':control(0,[(0,0),(4,-2)],'linear'),
                  'scale':control(0.5,[(0,0.5),(4,1)],'linear')}
        doc['clips'][0]['transform']['controls']=controls
        expected_controls=[];explained_controls=[]
        for n,picture in enumerate(pictures):
            scale=F(1,2)+F(n,8);opacity=scale;left=(16-16*scale)/2+F(n,2);top=(16-16*scale)/2-F(n,2)
            expected_frame=bytearray(16*16*3)
            for y in range(16):
                for x in range(16):
                    sx=(F(2*x+1,2)-left)/scale;sy=(F(2*y+1,2)-top)/scale
                    if 0<=sx<16 and 0<=sy<16:
                        for k in range(3):expected_frame[(y*16+x)*3+k]=int(picture[(int(sy)*16+int(sx))*3+k]*opacity+F(1,2))
            expected_controls.append(bytes(expected_frame))
            c=call('explain','--frame',n)['video'][0]['controls']
            explained_controls.append(c)
            assert c=={'opacity':float(opacity),'scale':float(scale),'x':n/2,'y':-n/2}
        assert render()==b''.join(expected_controls)
        (evidence/'clip-control-frames.json').write_text(json.dumps(explained_controls,indent=2))
        passed('safe-opacity-position-scale-keyframes-and-independent-nearest-center-pixels')
        del doc['clips'][0]['transform']['controls']
        if directory_backend:
            plugin=duplicates[0]
            doc['effects']=[effect('typed',plugin,{'p1':control(False,[(2,True),(4,False)]),
              'p2':control(0,[(0,0),(4,1)],'linear'),
              'p3':control([0,0,0],[(1,[1,0.5,0.25]),(3,[0,0.25,1])]),
              'p4':control([0,0],[(2,[0.25,0.75])]),
              'p5':control('',[(1,'abc'),(3,'replacement')])})]
            expected_typed=[]
            for n,picture in enumerate(pictures):
                frame=bytearray(picture);frame[:6]=bytes([int(n/4*255+0.5),255 if n in [2,3] else 0,
                    255 if n in [1,2] else 0,64 if n>=2 else 0,191 if n>=2 else 0,int(n/25*255+0.5)])
                frame[6]=0 if n==0 else 3 if n<3 else 11
                expected_typed.append(bytes(frame))
                params=call('explain','--frame',n)['effects'][0]['parameters']
                assert params['p1']==(n in [2,3]) and params['p2']==n/4
                assert params['p3']==([0,0,0] if n==0 else [1,0.5,0.25] if n<3 else [0,0.25,1])
                assert params['p4']==([0,0] if n<2 else [0.25,0.75])
                assert params['p5']==('' if n==0 else 'abc' if n<3 else 'replacement')
            actual=render();assert actual==b''.join(expected_typed)
            (evidence/'typed-controls.rgb').write_bytes(actual)
            passed('directory-fixture-all-five-types-string-hold-numeric-linear-and-presentation-time')
            doc['effects'][0]['parameters']['p1']['interpolation']='linear'
            call('validate',error='invalid_request')
            for value,interpolation in [('text','linear'),('text','ease-in-out'),(5,'hold'),('bad\0text','hold')]:
                doc['effects']=[effect('invalid',plugin,{'p5':control(value,interpolation=interpolation)})]
                call('validate',error='invalid_request')
            history=named('Temporal fixture')
            doc['effects']=[effect('history',history,{'p2':control(0,[(0,0),(4,1)],'linear'),
              'p5':control('a',[(2,'longer')])})]
            total=0;linear=[]
            for n in range(5):
                total+=int(n/4*100+0.5)+(1 if n<2 else 6)+1
                linear.append(bytes([total%256])*(16*16*3))
            assert render()==b''.join(linear)
            for n in [3,1,4,0]:
                destination=root/('temporal-swatch-'+str(n))
                call('swatch','--frame',n,'-o',destination)
                sought=run([ffmpeg,'-v','error','-i',destination/'after.bmp','-pix_fmt','rgb24','-f','rawvideo','-']).stdout
                assert sought==linear[n],n
            passed('temporal-linear-render-equals-rational-seek-replay-from-origin-with-typed-controls')
            doc['effects']=[effect('unsupported',named('Clock mixer'))]
            call('validate',error='unavailable_capability')
            passed('discrete-interpolation-wrong-string-types-NUL-and-saved-mixer-rejected')
        if directory_backend:
            doc['effects']=[effect('invert',invert)]
            dependency=Path(invert['registration']);before=dependency.read_bytes()
            call('render','-o',dependency,error='invalid_request')
            assert dependency.read_bytes()==before
            passed('effect-module-dependency-protected-against-output')
            clean=copy.deepcopy(doc);clean['effects']=[]
            for placement in ['clip','track','before_titles','after_titles','composite']:
                doc=copy.deepcopy(clean)
                if placement=='clip':doc['clips'][0]['effects']=[effect('scoped',invert)]
                elif placement=='track':doc['tracks'][0]['effects']=[effect('scoped',invert)]
                elif placement in ['before_titles','after_titles']:doc['master_effects']={placement:[effect('scoped',invert)]}
                else:
                    extra=copy.deepcopy(doc['clips'][0]);extra['id']='other';doc['clips'].append(extra)
                    mixer=named('Clock mixer')
                    doc['composites']=[dict(id='scoped',inputs=['clip','other'],plugin=mixer['id'],parameters={},at=q(F(0)),duration=q(F(5,25)))]
                entry=mixer if placement=='composite' else invert
                dependency=Path(entry['registration']);original_dependency=dependency.read_bytes()
                call('render','-o',dependency,error='invalid_request');assert dependency.read_bytes()==original_dependency
                doc['layouts']=[dict(id='Named',canvas=doc.pop('canvas'))];doc['default_layout']='Named'
                status=call('review-status');assert status['layouts'][0]['status']=='unverified'
                assert status['layouts'][0]['error']['code']=='unverified_review_input'
                snapshot=root/f'scoped-snapshot-{placement}.mkv';snapshot.write_bytes(b'previous delivery')
                driver=build/'tests/editor-delivery-snapshot-driver'
                process=subprocess.Popen([str(driver),str(project),'Named',str(snapshot)],env=env,
                                         stdin=subprocess.PIPE,stdout=subprocess.PIPE,stderr=subprocess.PIPE,text=True)
                try:
                    assert select.select([process.stdout],[],[],20)[0],placement
                    loaded=json.loads(process.stdout.readline());assert loaded.get('loaded'),loaded
                    replacement=root/'replacement-module.so';replacement.write_bytes(original_dependency+b'changed dependency after load');replacement.replace(dependency)
                    stdout,stderr=process.communicate('render\n',timeout=30)
                    assert stdout,(placement,process.returncode,stderr)
                    answer=json.loads(stdout)
                    assert process.returncode==2 and answer['error']['code']=='media_error',(placement,answer,stderr)
                    assert answer['error']['field']=='/effects' and snapshot.read_bytes()==b'previous delivery'
                    invalidated=call('validate',error='unavailable_effect')
                    (evidence/f'scoped-dependency-{placement}.json').write_text(json.dumps(dict(
                        placement=placement,loaded=loaded,publication=answer,reopened=invalidated,
                        original_module_sha256=hashlib.sha256(original_dependency).hexdigest(),
                        replacement_module_sha256=hashlib.sha256(dependency.read_bytes()).hexdigest(),
                        previous_output_preserved=True),indent=2)+'\n')
                finally:
                    if process.poll() is None:process.kill();process.communicate(timeout=5)
                    replacement=root/'restored-module.so';replacement.write_bytes(original_dependency);replacement.replace(dependency)
            doc=clean
            passed('all-scoped-directory-dependencies-protected-rechecked-after-load-and-unverified-for-approval')
        elif any(e['id']=='builtin:colortap' for e in effects):
            table=named('colortap')
            doc['effects']=[effect('table',table,{'p1':control('sepia')})]
            assert call('explain','--frame',2)['effects'][0]['parameters']['p1']=='sepia'
            sepia=render()
            doc['effects'][0]['parameters']['p1']=control('xray')
            assert render()!=sepia
            output.write_bytes(b'protected prior render')
            for name in ['filmgrain','glitch0r','rgbnoise','cluster','gateweave','tehroxx0r','water','nervous','delaygrab']:
                candidate=next(e for e in effects if e['id']=='builtin:'+name)
                assert candidate['evaluation']['repeatability']=='not-reproducible' and not candidate['render_supported']
                doc['effects']=[effect('random',candidate)]
                call('render','-o',output,error='unavailable_capability')
                assert output.read_bytes()==b'protected prior render'
            passed('shipping-colortap-owned-string-render-and-nine-confirmed-nonreproducible-filters-rejected-before-output')
        invalid=[([effect('missing',{'id':'builtin:missing'})],'unavailable_effect'),
                 ([effect('bad',brightness,{'amount':control(0.5)})],'invalid_request'),
                 ([effect('bad',brightness,{'p1':control(2)})],'invalid_request'),
                 ([effect('bad',brightness,{'p1':control(True)})],'invalid_request'),
                 ([effect('source',named('onecol0r'))],'unavailable_capability'),
                 ([effect('clip',invert)],'invalid_request'),
                 ([effect('bad',brightness,{'p1':control(0.5,[(2,0),(2,1)],'linear')})],'invalid_request')]
        output.write_bytes(b'previous output')
        for effects,error in invalid:
            doc['effects']=effects
            call('render','-o',output,error=error)
            assert output.read_bytes()==b'previous output'
        doc['effects']=[effect('invert',invert)];doc['canvas']['width']=17
        call('render','-o',output,error='unavailable_capability')
        doc['canvas']['width']=16;doc['effects']=[]
        for name,value in [('opacity',2),('scale',0),('x',32769),('y',-32769)]:
            doc['clips'][0]['transform']['controls']={name:control(value)}
            call('validate',error='invalid_request')
        assert hashlib.sha256(movie.read_bytes()).hexdigest()==source_digest and output.read_bytes()==b'previous output'
        passed('missing-plugin-bad-ID-type-domain-source-geometry-keyframes-and-controls-fail-before-output')
    print(f'{count} effect contract cases passed; artifacts: {evidence}')


if __name__=='__main__':main()
