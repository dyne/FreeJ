"""Installed typed patch transactions, shared by the four domain fixtures."""
import copy
from fractions import Fraction as F
import hashlib
import json
from pathlib import Path
import shutil
import subprocess

from test_resolve import document_time as q


class Transaction:
    def __init__(self, cli, root, env, document, name):
        self.cli, self.env = cli, env
        self.project = root / (name+'.json')
        self.patch_file = root / (name+'-patch.json')
        self.project.write_text(json.dumps(document))

    def call(self, verb, *args, error=None):
        result = subprocess.run([str(self.cli),'edit',verb,str(self.project),*map(str,args),'--json'],
                                env=self.env,capture_output=True,timeout=60)
        report = json.loads(result.stdout)
        if error:
            assert result.returncode == 2 and report['error']['code'] == error, report
        else:
            assert result.returncode == 0 and report['ok'], (report,result.stderr)
        return report

    def patch(self, operations, *, dry=False, revision=None, error=None):
        doc = json.loads(self.project.read_text())
        return self.request({'format':'freej-edit-patch','version':1,
                             'expected_revision':doc['revision'] if revision is None else revision,
                             'operations':operations}, dry=dry, error=error)

    def request(self, request, *, dry=False, error=None):
        self.patch_file.write_text(json.dumps(request))
        return self.call('patch','--patch',self.patch_file,*(['--dry-run'] if dry else []),error=error)

    def roundtrip(self, operations, check=lambda report: None):
        before = self.project.read_bytes()
        dry = self.patch(operations,dry=True)
        assert self.project.read_bytes() == before and not dry['applied']
        result = self.patch(operations)
        assert result == dict(dry,applied=True,dry_run=False)
        check(result)
        saved = self.project.read_bytes()
        self.patch(operations,revision=json.loads(before)['revision'],error='stale_revision')
        assert self.project.read_bytes() == saved
        self.request(result['inverse'])
        restored, original = json.loads(self.project.read_text()), json.loads(before)
        restored.pop('revision'); original.pop('revision')
        assert restored == original, (restored,original)
        return result

    def rejected(self, operations, error='invalid_request'):
        before = self.project.read_bytes()
        for dry in [True,False]:
            self.patch(operations,dry=dry,error=error)
            assert self.project.read_bytes() == before


def design(cli, root, env, original, passed):
    doc = copy.deepcopy(original)
    del doc['canvas']
    doc['layouts'] = [{'id':'wide','canvas':{'width':128,'height':64}},
                      {'id':'tall','canvas':{'width':64,'height':128}}]
    doc['default_layout'] = 'wide'
    font = root/'patch-font.ttf'
    shutil.copyfile(Path(__file__).parent/'fonts/DejaVuSans.ttf',font)
    title = {'id':'heading','text':'BASS','begin':q(F(0)),'end':q(F(1)),
             'font':{'path':font.name,'sha256':hashlib.sha256(font.read_bytes()).hexdigest()},
             'size':8,'wrap_width':100,'align':'left','padding':0,'foreground':'#ffffffff',
             'background':'#00000000','outline':{'width':0,'color':'#00000000'},
             'safe':{'left':0,'top':0,'right':0,'bottom':0},
             'transform':{'x':10,'y':10,'scale':q(F(1)),'rotation':0}}
    doc['titles'] = [title]
    doc['layouts'][0]['title_placements'] = [{'title':'heading','x':10,'y':10}]
    t = Transaction(cli,root,env,doc,'typed-design')
    baseline = t.call('explain','--frame',0)
    ops = [{'op':'update_title_placement','layout':'wide','id':'heading',
            'value':{'title':'heading','x':17,'y':13}},
           {'op':'set_track_mix','track':'sound','value':{'gain_db':-6}}]
    def check(report):
        why = t.call('explain','--frame',0)
        a,b = baseline['titles'][0]['unclipped_painted_bounds'],why['titles'][0]['unclipped_painted_bounds']
        assert b['x'] == a['x']+7 and b['y'] == a['y']+3
        assert abs(why['mix']['dialogue']['sound']['amplitude']-10**(-6/20)) < 1e-12
        assert [o['op'] for o in report['inverse']['operations']] == ['set_track_mix','update_title_placement']
        assert report['project']['layouts'][1] == doc['layouts'][1]
    t.roundtrip(ops,check)
    for bad in [dict(ops[0],layout='missing'),dict(ops[0],id='missing'),
                dict(ops[0],value={'title':'heading','x':'17','y':13}),
                {'op':'set_track_mix','track':'sound','value':{'gain':17}},
                {'op':'set_track_mix','track':'picture','value':{}},
                {'op':'update_title','id':'heading','value':dict(title,id='renamed')},
                {'op':'remove_title','id':'heading'},
                {'op':'add_title','id':'heading','value':title},
                {'op':'add_clip_placement','id':'out','layout':'wide','value':{'clip':'out','box':'missing'}}]:
        t.rejected(ops+[bad])
    passed('typed-coordinated-title-placement-and-bass-gain-evaluated-inverse-late-failure-stale-byte-atomicity')
    extra = dict(title,id='second',text='SECOND')
    t.roundtrip([{'op':'add_title','id':'second','value':extra,'before':'heading'},
                 {'op':'update_title','id':'second','value':dict(extra,text='REVISED')},
                 {'op':'add_title_placement','layout':'tall','id':'second','value':{'title':'second','x':4,'y':5}},
                 {'op':'update_title_placement','layout':'tall','id':'second','value':{'title':'second','x':6,'y':7}},
                 {'op':'remove_title_placement','layout':'tall','id':'second'},
                 {'op':'remove_title','id':'second'}])
    t.roundtrip([{'op':'add_clip_placement','layout':'wide','id':'out','value':{'clip':'out','sampling':'lanczos'}},
                 {'op':'update_clip_placement','layout':'wide','id':'out','value':{'clip':'out','sampling':'nearest'}},
                 {'op':'remove_clip_placement','layout':'wide','id':'out'}])
    t.rejected([{'op':'add_title','id':'second','value':extra,'before':'missing'}])
    t.rejected([{'op':'remove_title','id':'heading','drop_empty':'yes'}])
    t.rejected([{'op':'update_title','id':'heading','value':dict(title,size=0)}])
    passed('typed-title-and-both-layout-placement-add-update-remove-order-and-absent-array-undo')


def effects(cli, root, env, document, brightness, invert, passed):
    doc = copy.deepcopy(document)
    bright = {'id':'patch-bright','plugin':brightness['id'],'bypass':False,'parameters':{}}
    inv = {'id':'patch-invert','plugin':invert['id'],'bypass':False,'parameters':{}}
    t = Transaction(cli,root,env,doc,'typed-effects')
    control = {'value':0.75,'interpolation':'hold','keys':[]}
    changed = dict(bright,parameters={'p1':control})
    def check(report):
        explained = t.call('explain','--frame',0)['effects']
        assert [e['id'] for e in explained] == ['patch-bright','patch-invert']
        assert explained[0]['parameters']['p1'] == .75
    t.roundtrip([{'op':'add_effect','id':inv['id'],'value':inv},
                 {'op':'add_effect','id':bright['id'],'value':bright,'before':inv['id']},
                 {'op':'update_effect','id':bright['id'],'value':changed}],check)
    t.roundtrip([{'op':'add_effect','id':bright['id'],'value':bright},
                 {'op':'remove_effect','id':bright['id']}])
    for value,error in [(dict(bright,plugin='builtin:missing'),'unavailable_effect'),
                        (dict(bright,id='clip'),'invalid_request'),
                        (dict(bright,parameters={'missing':control}),'invalid_request'),
                        (dict(bright,parameters={'p1':dict(control,value=True)}),'invalid_request'),
                        (dict(bright,parameters={'p1':dict(control,value=2)}),'invalid_request')]:
        t.rejected([{'op':'add_effect','id':value['id'],'value':value}],error)
    passed('typed-effect-order-evaluated-parameters-inverse-and-plugin-ID-type-domain-validation')


def mix(cli, root, env, document, passed):
    t = Transaction(cli,root,env,document,'typed-mix')
    t.roundtrip([{'op':'set_track_mix','track':'dialogue','value':{'gain_db':-3}},
                 {'op':'set_track_mix','track':'music','value':None}])
    for value in [{'gain':True},{'gain':-1},{'gain':1,'gain_db':0},{'replace':'missing'},
                  {'duck':{'tap':'post:music','threshold':.1,'reduction':.2,'attack':q(F(0)),'release':q(F(0))}}]:
        t.rejected([{'op':'set_track_mix','track':'music','value':value}])
    t.rejected([{'op':'set_track_mix','track':'missing','value':{}}])
    passed('typed-track-mix-set-remove-complete-inverse-and-type-domain-reference-feedback-validation')


def reactions(cli, root, env, document, mapping, passed):
    doc = copy.deepcopy(document)
    doc.pop('audio_reactions',None);doc.pop('analysis_cache',None)
    t = Transaction(cli,root,env,doc,'typed-reactions')
    changed = dict(mapping,gain=.01)
    def check(report):
        why = t.call('explain','--frame',5)
        assert abs(why['titles'][0]['audio_scale']-(1+.01*26000/32768)) < 1e-12
    t.roundtrip([{'op':'add_reaction','id':mapping['id'],'value':mapping},
                 {'op':'update_reaction','id':mapping['id'],'value':changed}],check)
    t.roundtrip([{'op':'add_reaction','id':mapping['id'],'value':mapping},
                 {'op':'remove_reaction','id':mapping['id']}])
    for value in [dict(mapping,tap='post:missing'),dict(mapping,min=2,max=1),dict(mapping,gain=True),
                  dict(mapping,target={'kind':'title','id':'missing','parameter':'scale'}),
                  dict(mapping,target={'kind':'audio','id':'song','parameter':'gain'}),
                  dict(mapping,target={'kind':'title','id':'caption','parameter':'text'})]:
        t.rejected([{'op':'add_reaction','id':mapping['id'],'value':value}])
    t.rejected([{'op':'add_reaction','id':mapping['id'],'value':mapping},
                {'op':'remove_title','id':'caption'}])
    passed('typed-reaction-evaluated-title-scale-add-update-remove-undo-and-tap-target-domain-validation')
