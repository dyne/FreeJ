"""Follow the installed skill using only its runtime and shipped media."""
import argparse
import datetime
import hashlib
import json
from pathlib import Path
import re
import struct
import subprocess


def check(runtime, evidence):
    runtime = Path(runtime).resolve()
    evidence = Path(evidence).resolve()
    evidence.mkdir(parents=True, exist_ok=True)
    home = evidence/'empty-home'; home.mkdir(exist_ok=True)
    env = dict(PATH='/no-external-tools', HOME=str(home), LANG='C',
               SDL_VIDEODRIVER='dummy', SDL_AUDIODRIVER='dummy', FREI0R_PATH='/no-external-modules')
    cli = runtime/'bin/freej'
    refs = runtime/'.agents/skills/freej-edit/references'
    work = runtime/'examples/transitions'
    commands = []

    def run(command, cwd=work, expected=0, marker=None):
        started = datetime.datetime.now(datetime.timezone.utc).isoformat()
        result = subprocess.run(command, cwd=cwd, env=env, capture_output=True, timeout=60)
        number = len(commands)+1
        stdout, stderr = evidence/f'{number:02d}.stdout', evidence/f'{number:02d}.stderr'
        stdout.write_bytes(result.stdout); stderr.write_bytes(result.stderr)
        commands.append(dict(command=list(map(str,command)),cwd=str(cwd),exit=result.returncode,
                             stdout=str(stdout),stderr=str(stderr),expected=expected,marker=marker,
                             startedAt=started,completedAt=datetime.datetime.now(datetime.timezone.utc).isoformat()))
        (evidence/'commands.json').write_text(json.dumps(commands,indent=2)+'\n')
        assert result.returncode == expected, (command,result.returncode,result.stdout[-1000:],result.stderr[-1000:])
        if marker: assert marker.encode() in result.stdout, (command,result.stdout,result.stderr)
        return result.stdout

    caps=json.loads(run([cli,'edit','capabilities','--json']))
    effects={row['id']:row for row in caps['effects']}
    assert 'builtin:sleid0r_wipe-left' in effects, 'walkthrough requires the bundled wipe'
    row=effects['builtin:sleid0r_wipe-left']
    assert row['plugin_type']=='mixer2' and row['parameters'][0]['id']=='p1'
    inventory=json.loads((refs/'frei0r-inventory.json').read_text())
    assert inventory['abi_inventory']==caps['frei0r_inventory']
    assert inventory['build']['executable_sha256']==hashlib.sha256(cli.read_bytes()).hexdigest()
    assert 'builtin:sleid0r_wipe-left' in (refs/'frei0r-reference.md').read_text()

    def recipe(file):
        block=re.findall(r'```sh\n(.*?)\n```',(refs/file).read_text(),re.S)[0]
        for line in block.splitlines():
            if line=='cd examples/transitions': continue
            run(['/bin/sh','-ec',line])
    recipe('timeline.md'); recipe('automation.md')
    midpoint=json.loads((work/'midpoint.json').read_text())
    assert midpoint['mixers'][0]['progress_value']==.5

    def bmp(path):
        data=path.read_bytes()
        offset=struct.unpack_from('<I',data,10)[0]
        w,h=struct.unpack_from('<ii',data,18); bpp=struct.unpack_from('<H',data,28)[0]
        assert data[:2]==b'BM' and (w,abs(h))==(32,16) and bpp in (24,32)
        stride=((w*bpp+31)//32)*4
        return [tuple(data[offset+(15-y if h>0 else y)*stride+x*(bpp//8):][:3][::-1]) for y in range(16) for x in range(32)]
    a,b=(192,32,16),(16,64,224)
    inverted=lambda p:tuple(255-v for v in p)
    split=lambda x,left,edge,right: left if x<16 else edge if x==16 else right
    cases=[('before-join',lambda x:a),('first-overlap',lambda x:a),
           ('midpoint',lambda x:split(x,a,(104,48,120),b)),('last-overlap',lambda x:b),
           ('after-join',lambda x:b),('treated-a',lambda x:split(x,inverted(a),(40,144,232),b)),
           ('treated-output',lambda x:split(x,inverted(a),(151,207,135),inverted(b)))]
    for folder,pixel in cases:
        actual=bmp(work/folder/'after.bmp')
        assert actual==[pixel(x) for y in range(16) for x in range(32)],folder
    # Read the point expectations from the shipped document, not a second table.
    documented = (refs/'timeline.md').read_text()
    rows=re.findall(r'\| `([^`]+)` / ([0-9, ]+) \| \(([0-9,]+)\) \| \(([0-9,]+)\) \|',documented)
    assert len(rows)==5
    folders={('join.json',12):'before-join',('join.json',13):'first-overlap',('join.json',15):'midpoint',
             ('join.json',17):'last-overlap',('join.json',18):'after-join',
             ('filter-a.json',15):'treated-a',('filter-output.json',15):'treated-output'}
    for project,frames,left,right in rows:
        for frame in map(int,frames.split(',')):
            actual=bmp(work/folders[project,frame]/'after.bmp')
            assert actual[8*32]==tuple(map(int,left.split(',')))
            assert actual[8*32+31]==tuple(map(int,right.split(',')))
    verified=json.loads((work/'verified.json').read_text())
    assert verified['ok'] and verified['video']['decoded_frames']==30
    rejected=json.loads(run([cli,'edit','validate','unknown-plugin.json','--json'],expected=2))
    assert rejected['error']['code']=='unavailable_effect' and rejected['error']['field']=='/transitions/0/plugin'
    for name,marker in [('fader','FADER_COMPLETE:25 frames A=0 B=1'),('dip','RECIPE_EXAMPLE_COMPLETE:dipToColor'),
                        ('backdrop','RECIPE_EXAMPLE_COMPLETE:softBackdrop'),('print','RECIPE_EXAMPLE_COMPLETE:duotonePrint')]:
        run([cli,'-c','-s','32x16','-j',name+'.js'],expected=1,marker=marker)
    from test_skill import check_skill_tree
    check_skill_tree(runtime/'.agents/skills/freej-edit',runtime)
    artifacts={str(p.relative_to(runtime)):dict(sha256=hashlib.sha256(p.read_bytes()).hexdigest(),bytes=p.stat().st_size)
               for p in sorted(work.rglob('*')) if p.is_file()}
    proof=dict(commands=len(commands),swatch_frames=7,pixels_compared=7*512,saved_projects=3,
               rendered_frames=90,live_shows=4,unknown_plugin_rejections=1,
               external_tools=False,external_modules=False,artifacts=artifacts)
    (evidence/'proof.json').write_text(json.dumps(proof,indent=2)+'\n')
    print('PASS installed walkthrough: 3 render/verifies, 7 exact swatches (3584 pixels), 4 live shows, unknown plugin')
    return proof


if __name__=='__main__':
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('runtime',type=Path); parser.add_argument('evidence',type=Path)
    args=parser.parse_args(); check(args.runtime,args.evidence)
