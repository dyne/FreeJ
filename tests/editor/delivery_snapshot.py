"""Replace consumed scene inputs after load, before the first identity read."""
import json
import os
from pathlib import Path
import select
import shutil
import subprocess

from test_geometry_cues import command
from test_probe import run


def check_delivery_snapshot(cli, driver, root):
    root.mkdir()
    colors={}
    for name,color in [('before','0x23a85c'),('after','0xce4a35')]:
        path=root/(name+'.png')
        run(['ffmpeg','-v','error','-f','lavfi','-i',f'color=c={color}:s=16x16',
             '-frames:v','1','-threads','1',path])
        colors[name]=path.read_bytes()
    observations={}
    for case in ['scene','image','symlink','unselected']:
        work=root/case
        shutil.copytree(Path(__file__).parent/'fixtures/legacy-layout',work)
        project=work/'project.json';doc=json.loads(project.read_bytes())
        for layout in doc['layouts']:
            name=layout['id']+'.json'
            (work/name).write_text(json.dumps(dict(**layout['canvas'],root=dict(id='paper',image='image.png'))))
            layout['layout_scene']=name
        project.write_text(json.dumps(doc))
        image=work/'image.png';image.write_bytes(colors['before'])
        replacement=work/'replacement.png';replacement.write_bytes(colors['after'])
        if case=='symlink':
            image.rename(work/'pinned.png')
            image.symlink_to('pinned.png')
        output=work/'candidate.mkv';output.write_bytes(b'previous delivery')
        child=subprocess.Popen([driver,project,'Landscape',output],stdin=subprocess.PIPE,stdout=subprocess.PIPE,
                               stderr=subprocess.PIPE,text=True)
        try:
            assert select.select([child.stdout],[],[],20)[0], 'driver did not finish load'
            loaded=json.loads(child.stdout.readline())
            assert loaded['loaded'] and loaded['view']['id']=='Landscape',loaded
            if case in ['scene','unselected']:
                path=work/('Landscape.json' if case=='scene' else 'Portrait.json')
                changed=json.loads(path.read_bytes());changed['root']=dict(id='paper',background='#ffffff00')
                incoming=work/'next.json';incoming.write_text(json.dumps(changed));incoming.replace(path)
            elif case=='image': replacement.replace(image)
            else:
                incoming=work/'next-link';incoming.symlink_to(replacement.name);incoming.replace(image)
            stdout,stderr=child.communicate('render\n',timeout=30)
            report=json.loads(stdout)
            if case=='unselected':
                assert child.returncode==0 and report['ok'],(report,stderr)
                assert output.read_bytes()!=b'previous delivery'
                assert command(cli,work,'verify',project,output,'--layout','Landscape')['ok']
            else:
                assert child.returncode==2 and report['error']['code']=='media_error',(case,report,stderr)
                assert report['error']['field']=='/layout',report
                assert output.read_bytes()==b'previous delivery'
                assert not list(work.glob('.candidate.mkv.freej-*'))
            observations[case]=report
        finally:
            if child.poll() is None:
                child.kill();child.communicate(timeout=5)
    (root/'snapshot-observations.json').write_text(json.dumps(observations,indent=2)+'\n')
    print('PASS deterministic post-load scene/image/symlink replacements preserve prior delivery; unselected input replacement remains valid')
