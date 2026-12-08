"""Saved picture edits, dependency identities and actual render/verify replay."""
import argparse
import copy
from fractions import Fraction as F
import hashlib
import json
import os
from pathlib import Path
import subprocess
import tempfile

from native_design_patch_fixture import Transaction
from test_probe import run
from test_resolve import document_time as q


def check(cli,evidence,require_mixers):
    evidence.mkdir(parents=True,exist_ok=True)
    root=Path(tempfile.mkdtemp(prefix='picture-operations-',dir=evidence))
    env=dict(os.environ,PATH='/no-runtime-tools',HOME=str(root),SDL_VIDEODRIVER='freej-invalid-driver')
    count=0;observations={}
    def passed(name):
        nonlocal count
        count+=1;print('PASS',name,flush=True)
    def direct(*args,error=None):
        p=subprocess.run([str(cli),'edit',*map(str,args),'--json'],env=env,capture_output=True,timeout=60)
        value=json.loads(p.stdout)
        if error:assert p.returncode==2 and value['error']['code']==error,(args,value,p.stderr)
        else:assert p.returncode==0 and value['ok'],(args,value,p.stderr)
        return value
    installed=direct('capabilities');effects={e['id']:e for e in installed['effects']}
    assert installed['saved_picture_operations']['replay_frame_limit']==100000
    sequence=direct('schema','sequence')['schema'];patch=direct('schema','patch')['schema']
    assert {'transitions','composites','master_effects'}<=sequence['properties'].keys()
    names=set()
    for op in patch['properties']['operations']['items']['oneOf']:
        shape=op['properties']['op'];names.update(shape.get('enum',[shape.get('const')]))
    assert {'set_effect_chain','add_transition','update_transition','remove_transition','add_composite','remove_clip'}<=names
    passed('installed-schema-discovery-and-advertised-picture-limits')
    for which in range(2):
        raw=root/f'{which}.rgb'
        raw.write_bytes(b''.join(b''.join(bytes((40+n+x,30+y,60+which*80+n)) for y in range(16) for x in range(32)) for n in range(24)))
        run(['ffmpeg','-v','error','-f','rawvideo','-pixel_format','rgb24','-video_size','32x16','-framerate','25','-i',raw,
             '-c:v','rawvideo','-threads','1',root/f'{which}.mov'])
    def control(value):return dict(value=value,interpolation='hold',keys=[])
    def effect(name,plugin='builtin:brightness',value=.5):
        return dict(id=name,plugin=plugin,bypass=False,parameters=dict(p1=control(value)) if plugin=='builtin:brightness' else {})
    def clip(name,asset,start,end,at):
        return dict(id=name,asset=asset,track='video',stream=0,at=q(F(at,25)),range=dict(unit='frames',start=start,end=end),
                    fade_in=q(F(0)),fade_out=q(F(0)),transform=dict(fit='fill',rotation=0,crop=None))
    doc=dict(format='freej-edit',version=2,id='picture-project',revision=1,
             assets=[dict(id='a',path='0.mov'),dict(id='b',path='1.mov')],tracks=[dict(id='video',kind='video')],
             clips=[clip('out','a',2,12,0),clip('in','b',6,16,10)],cadence=q(F(25)),audio=dict(sample_rate=48000,channels=1),
             layouts=[dict(id='Wide',canvas=dict(width=32,height=16)),dict(id='Tall',canvas=dict(width=16,height=32))],default_layout='Wide')
    t=Transaction(cli,root,env,doc,'edit')
    for placement,target in [('clip','out'),('track','video'),('before_titles','master'),('after_titles','master')]:
        t.roundtrip([dict(op='set_effect_chain',id=target,placement=placement,value=[effect('temporary')])])
    assert 'master_effects' not in json.loads(t.project.read_text())
    passed('typed-placement-chain-apply-dry-run-undo-preserves-absent-containers')
    split=Transaction(cli,root,env,doc,'split')
    split_result=split.patch([dict(op='split',clip='out',time=q(F(5,25)),new_clip='out-right')])
    split.patch([dict(op='set_effect_chain',id='out-right',placement='clip',value=[effect('right-look')])])
    split.rejected(split_result['inverse']['operations'])
    passed('inverse-split-preserves-intervening-scoped-filter-edits')
    has_mixer='builtin:sleid0r_wipe-left' in effects
    assert has_mixer or not require_mixers,'shipping mixer required'
    join=dict(id='join',outgoing='out',incoming='in',inputs=['out','in'],plugin='builtin:sleid0r_wipe-left',parameters={},
              progress=dict(parameter='p1',**{'from':0,'to':1}),overlap=q(F(4,25)),easing='linear')
    if has_mixer:
        t.roundtrip([dict(op='add_transition',id='join',value=join)])
        t.patch([dict(op='add_transition',id='join',value=join)])
        reverse=dict(join,inputs=['in','out'])
        t.roundtrip([dict(op='update_transition',id='join',value=reverse)])
        t.roundtrip([dict(op='remove_transition',id='join')])
        for operation in [dict(op='move',clip='in',at=q(F(11,25))),
                          dict(op='trim',clip='out',range=dict(unit='frames',start=14,end=24)),
                          dict(op='remove_clip',id='in')]:t.rejected([operation])
        t.roundtrip([dict(op='remove_transition',id='join'),dict(op='remove_clip',id='in')])
        changed=copy.deepcopy(doc['clips'][0]);changed['range']=dict(unit='frames',start=3,end=13)
        t.roundtrip([dict(op='update_clip',id='out',value=changed)])
        passed('join-apply-undo-input-order-and-trim-move-delete-reference-integrity')
        composite_doc=copy.deepcopy(doc);composite_doc['clips'][1]['at']=q(F(0))
        composite=Transaction(cli,root,env,composite_doc,'composite')
        blend=dict(id='blend',inputs=['out','in'],plugin='builtin:sleid0r_wipe-left',parameters=dict(p1=control(.5)),at=q(F(0)),duration=q(F(10,25)))
        composite.roundtrip([dict(op='add_composite',id='blend',value=blend)])
        composite.patch([dict(op='add_composite',id='blend',value=blend)])
        composite.roundtrip([dict(op='update_composite',id='blend',value=dict(blend,inputs=['in','out']))])
        composite.roundtrip([dict(op='remove_composite',id='blend')])
        passed('arbitrary-composite-typed-add-update-remove-and-undo')
    t.patch([dict(op='set_effect_chain',id='out',placement='clip',value=[effect('out-grade')]),
             dict(op='set_effect_chain',id='video',placement='track',value=[effect('track-look','builtin:invert0r')]),
             dict(op='set_effect_chain',id='master',placement='before_titles',value=[effect('pre-grade')]),
             dict(op='set_effect_chain',id='master',placement='after_titles',value=[effect('post-grade')]),
             dict(op='add_effect',id='legacy-look',value=effect('legacy-look'))])
    baseline=json.loads(t.project.read_text());assert t.call('validate')['project']==baseline
    why=t.call('explain','--frame',9)
    assert {e['placement'] for e in why['scoped_effects']}=={'clip','track','before_titles','after_titles'}
    if has_mixer:assert why['mixers'][0]['progress_value']==float(F(1,3))
    status=t.call('review-status');assert all(v['status']=='pending' for v in status['layouts'])
    approvals=[dict(id=f'approval-{i+1}',sequence=baseline['id'],layout=v['layout'],revision=status['revision'],
                    watched_sha256=v['watched_sha256'],approved_at='2026-12-08T00:00:00Z') for i,v in enumerate(status['layouts'])]
    sidecar=t.project.with_name(t.project.name+'.notes.json')
    sidecar.write_text(json.dumps(dict(format='freej-review-notes',version=2,notes=[],approvals=approvals)))
    assert all(v['status']=='approved' for v in t.call('review-status')['layouts'])
    deliveries={}
    for layout,w,h in [('Wide',32,16),('Tall',16,32)]:
        output=root/f'{layout}.mkv';rendered=t.call('render','--layout',layout,'-o',output)
        verified=t.call('verify',output,'--layout',layout)
        assert verified['identity']==rendered['identity']
        ids={e['effect'] for e in rendered['identity']['effects']}
        assert ids=={'out-grade','track-look','pre-grade','post-grade','legacy-look'}|({'join'} if has_mixer else set())
        assert rendered['identity']['effects'][0]['effect']=='legacy-look'
        actual=run(['ffmpeg','-v','error','-i',output,'-pix_fmt','rgb24','-f','rawvideo','-']).stdout
        for frame in [11,8,10,9,7,12]:
            swatch=root/f'seek-{layout}-{frame}';t.call('swatch','--frame',frame,'--layout',layout,'-o',swatch)
            observed=run(['ffmpeg','-v','error','-i',swatch/'after.bmp','-pix_fmt','rgb24','-f','rawvideo','-']).stdout
            assert observed==actual[frame*w*h*3:(frame+1)*w*h*3],(layout,frame,'random access differs from sequential export')
        deliveries[layout]=rendered['identity'];observations[layout]=dict(identity=rendered['identity'],verification=verified,render_sha256=hashlib.sha256(output.read_bytes()).hexdigest())
    assert deliveries['Wide']!=deliveries['Tall']
    passed('save-reopen-two-layout-render-verify-dependency-builds-and-random-access-overlap-replay')
    for case in (['input-order'] if has_mixer else [])+['scoped-parameter']:
        changed=copy.deepcopy(baseline)
        if case=='input-order':changed['transitions'][0]['inputs'].reverse()
        else:changed['clips'][0]['effects'][0]['parameters']['p1']['value']=.75
        t.project.write_text(json.dumps(changed))
        revised=t.call('review-status')
        assert all(v['status']=='pending' and v['earlier_approval_ids'] for v in revised['layouts'])
        assert [v['watched_sha256'] for v in revised['layouts']]!=[v['watched_sha256'] for v in status['layouts']]
        for layout in deliveries:
            rejected=t.call('verify',root/f'{layout}.mkv','--layout',layout,error='verification_failed')
            assert rejected['error']['field']=='/output/project_identity'
        observations[case]=revised
    t.project.write_text(json.dumps(baseline));assert all(v['status']=='approved' for v in t.call('review-status')['layouts'])
    passed(('input-order-and-' if has_mixer else '')+'scoped-parameter-alone-invalidate-approvals-and-delivery-verification')
    before=t.project.read_bytes();output=root/'preserved.mkv';output.write_bytes(b'previous delivery')
    t.rejected([dict(op='set_effect_chain',id='out',placement='clip',value=[effect('broken','builtin:missing')])],error='unavailable_effect')
    assert t.project.read_bytes()==before and output.read_bytes()==b'previous delivery'
    invalid=copy.deepcopy(baseline);invalid['clips'][0]['effects'][0]['parameters']['p1']['value']=2
    t.project.write_text(json.dumps(invalid));t.call('render','-o',output,error='invalid_request')
    assert output.read_bytes()==b'previous delivery' and not list(root.glob('.preserved.mkv.freej-*'))
    t.project.write_bytes(before)
    passed('invalid-picture-edit-and-render-preserve-saved-project-and-prior-output')
    (evidence/'picture-operations.json').write_text(json.dumps(dict(root=str(root),groups=count,mixerCoverage=has_mixer,observations=observations),indent=2)+'\n')
    print(f'{count} saved picture contract groups passed; mixers={has_mixer}; artifacts: {evidence}',flush=True)


if __name__=='__main__':
    p=argparse.ArgumentParser(description=__doc__);p.add_argument('cli',type=Path);p.add_argument('evidence',type=Path);p.add_argument('--require-mixers',action='store_true');a=p.parse_args()
    check(a.cli.resolve(),a.evidence.resolve(),a.require_mixers)
