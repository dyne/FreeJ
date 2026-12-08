"""Versioned selected-layout identity and an actual pre-change delivery."""
import copy
import hashlib
import json
from pathlib import Path
import shutil

from geometry_fixture import create, save, q
from test_geometry_cues import command
from test_probe import run


def check_layout_identity(cli, root):
    project, doc, _, _ = create(cli, root)
    doc['clips'][0]['range']['end'] = 6
    doc['clips'][1]['range']['end'] = q(1,4)
    doc['geometry_cues'][0]['range']['end'] = 3
    for layout in doc['layouts']:
        scene=root/(layout['id']+'.json')
        save(scene,dict(**layout['canvas'],root=dict(id='paper',background='#00000000')))
        layout['layout_scene']=scene.name
    save(project,doc)
    notes=project.with_suffix('.json.notes.json')
    notes.write_bytes(b'{"format":"freej-review-notes","version":1,"notes":[],"approvals":[]}\n')
    saved, saved_notes=project.read_bytes(),notes.read_bytes()
    reports={}
    for layout,width,height in [('Landscape',320,180),('Portrait',180,320)]:
        output=root/(layout+'.mkv')
        rendered=command(cli,root,'render',project,'--layout',layout,'-o',output)
        report=command(cli,root,'verify',project,output,'--layout',layout)
        view=dict(id=layout,width=width,height=height)
        assert report['identity_version']==2 and report['view']==view
        assert report['identity']==rendered['identity'] and report['identity']['view']==view
        tags=json.loads(run(['ffprobe','-v','error','-show_format','-of','json',output]).stdout)['format']['tags']
        assert tags['FREEJ_DELIVERY_IDENTITY_VERSION']=='2'
        assert json.loads(tags['FREEJ_DELIVERY_VIEW'])==view
        reports[layout]=report
        opposite='Portrait' if layout=='Landscape' else 'Landscape'
        rejected=command(cli,root,'verify',project,output,'--layout',opposite,error=True)
        assert rejected['error']['field']=='/output/layout',rejected
    assert reports['Landscape']['identity'] != reports['Portrait']['identity']
    assert command(cli,root,'verify',project,root/'Landscape.mkv')['view']['id']=='Landscape'
    omitted=command(cli,root,'verify',project,root/'Portrait.mkv',error=True)
    assert omitted['error']['field']=='/output/layout'
    assert project.read_bytes()==saved and notes.read_bytes()==saved_notes
    # Even same-size views have distinct IDs; dimensions alone cannot select one.
    same=copy.deepcopy(doc)
    same['layouts'][1]['canvas']=dict(width=320,height=180)
    same['layouts'][1]['layout_scene']='Landscape.json'
    same_project=root/'same-raster.json';save(same_project,same)
    same_output=root/'same-raster.mkv'
    command(cli,root,'render',same_project,'--layout','Portrait','-o',same_output)
    rejected=command(cli,root,'verify',same_project,same_output,'--layout','Landscape',error=True)
    assert rejected['error']['field']=='/output/layout'
    # Media bytes invalidate identity even if the added bytes do not alter RGB.
    source=root/'source.mkv';original=source.read_bytes()
    source.write_bytes(original+b'changed asset')
    for layout in reports:
        rejected=command(cli,root,'verify',project,root/(layout+'.mkv'),'--layout',layout,error=True)
        assert rejected['error']['field']=='/output/project_identity',rejected
    source.write_bytes(original)
    artwork=root/'Portrait.json';original_art=artwork.read_bytes()
    changed=json.loads(original_art);changed['root']['background']='#00000001';save(artwork,changed)
    rejected=command(cli,root,'verify',project,root/'Portrait.mkv','--layout','Portrait',error=True)
    assert rejected['error']['field']=='/output/project_identity',rejected
    artwork.write_bytes(original_art)
    changed=copy.deepcopy(doc);changed['revision']+=1;save(project,changed)
    rejected=command(cli,root,'verify',project,root/'Landscape.mkv',error=True)
    assert rejected['error']['field']=='/output/project_identity'
    project.write_bytes(saved)
    fixture=Path(__file__).parent/'fixtures/legacy-layout'
    legacy=root/'legacy';shutil.copytree(fixture,legacy)
    for name,digest in dict(**{'default.mkv':'88fa98e42e5b684852b72524a479975bff711fed35e8a7d8ac7a7faf21e38293',
                              'project.json':'620159ee551bc70d4ae37ebac31bb76479ce26c913db382ba7129e1a55a7a2ab',
                              'source.mkv':'ff8088b83c6b8b0359ac680ced24a7b16c4134c173102b847a951e68475ad5b3'}).items():
        assert hashlib.sha256((legacy/name).read_bytes()).hexdigest()==digest
    for options in [[],['--layout','Landscape']]:
        report=command(cli,root,'verify',legacy/'project.json',legacy/'default.mkv',*options)
        assert report['identity_version']==1 and report['view']==dict(id='Landscape',width=64,height=32)
    legacy_report=report
    rejected=command(cli,root,'verify',legacy/'project.json',legacy/'default.mkv','--layout','Portrait',error=True)
    assert rejected['error']['field']=='/output/layout'
    untagged=legacy/'untagged.mkv'
    run(['ffmpeg','-v','error','-i',legacy/'default.mkv','-c','copy','-map_metadata','-1',untagged])
    rejected=command(cli,root,'verify',legacy/'project.json',untagged,error=True)
    assert rejected['error']['field']=='/output/preset'
    old_project=legacy/'project.json';old_bytes=old_project.read_bytes()
    revised=json.loads(old_bytes);revised['revision']+=1;save(old_project,revised)
    rejected=command(cli,root,'verify',old_project,legacy/'default.mkv',error=True)
    assert rejected['error']['field']=='/output/project_identity'
    old_project.write_bytes(old_bytes)
    old_source=legacy/'source.mkv';old_bytes=old_source.read_bytes()
    old_source.write_bytes(old_bytes+b'changed asset')
    rejected=command(cli,root,'verify',old_project,legacy/'default.mkv',error=True)
    assert rejected['error']['field']=='/output/project_identity'
    old_source.write_bytes(old_bytes)
    future=root/'future.mkv'
    run(['ffmpeg','-v','error','-i',root/'Landscape.mkv','-c','copy',
         '-metadata','FREEJ_DELIVERY_IDENTITY_VERSION=3',future])
    rejected=command(cli,root,'verify',project,future,error=True)
    assert rejected['error']['field']=='/output/identity_version'
    assert project.read_bytes()==saved and notes.read_bytes()==saved_notes
    (root/'identity-observations.json').write_text(json.dumps(dict(layouts=reports,legacy=legacy_report),indent=2)+'\n')
    print('PASS selected layout identity v2, wrong and same-size layout rejection, unchanged project/notes, changed media/artwork/revision, pre-change default identity and untagged failure')
