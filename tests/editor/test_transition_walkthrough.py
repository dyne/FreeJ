"""Follow the shipped editing tutorial with the packaged runtime and media."""
import argparse
import datetime
import hashlib
import json
from pathlib import Path
import re
import shutil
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
    guide = (runtime/'examples/editing-guide.md').read_text()
    assert guide == (refs.parent/'guide/editing-guide.md').read_text()
    work = runtime/'examples/transitions'
    commands = []
    env['FREEJ'] = str(cli)

    def run(command, cwd=work, expected=0, marker=None, shell_tools=None):
        started = datetime.datetime.now(datetime.timezone.utc).isoformat()
        command_env = env if shell_tools is None else env | {'PATH': str(shell_tools)}
        result = subprocess.run(command, cwd=cwd, env=command_env, capture_output=True, timeout=60)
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

    def recipes(section):
        chapter = guide.split(f'\n## {section}\n', 1)[1].split('\n## ', 1)[0]
        return re.findall(r'```sh\n(.*?)\n```', chapter, re.S)

    shell_tools = evidence/'shell-tools'
    shell_tools.mkdir(exist_ok=True)
    (shell_tools/'sed').symlink_to(shutil.which('sed'))
    for section in ('Read the saved wipe', 'Compare filter placement'):
        for block in recipes(section):
            if 'validate unknown-plugin.json' in block:
                rejected = run(['/bin/sh', '-ec', block + ' 2>&1'], expected=2)
                assert b'/transitions/0/plugin' in rejected and b'freej edit capabilities' in rejected
            else:
                result = run(['/bin/sh', '-ec', block], shell_tools=shell_tools)
                if 'schema sequence' in block:
                    schema = json.loads(result)['schema']
                    assert schema['properties']['format']['const'] == 'freej-edit'
                    assert schema['properties']['version']['const'] == 2
    midpoint=json.loads(run([cli,'edit','explain','join.json','--frame','15','--json']))
    assert midpoint['mixers'][0]['progress_value']==.5
    assert (work/'join-review/preview.mkv').stat().st_size>0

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
    rows=re.findall(r'\| `([^`]+)` / ([0-9, ]+) \| \(([0-9,]+)\) \| \(([0-9,]+)\) \|',guide)
    assert len(rows)==5
    folders={('join.json',12):'before-join',('join.json',13):'first-overlap',('join.json',15):'midpoint',
             ('join.json',17):'last-overlap',('join.json',18):'after-join',
             ('filter-a.json',15):'treated-a',('filter-output.json',15):'treated-output'}
    for project,frames,left,right in rows:
        for frame in map(int,frames.split(',')):
            actual=bmp(work/folders[project,frame]/'after.bmp')
            assert actual[8*32]==tuple(map(int,left.split(',')))
            assert actual[8*32+31]==tuple(map(int,right.split(',')))
    assert "decoded_frames: 30" in (work/'verified.yaml').read_text()
    verified=json.loads(run([cli,'edit','verify','my-wipe.yaml','my-wipe.mkv','--target','technical','--json']))
    assert verified['ok'] and verified['video']['decoded_frames']==30
    changed = json.loads(run([cli,'edit','validate','my-wipe.yaml','--json']))['project']
    assert changed['transitions'][0]['plugin'] == 'builtin:sleid0r_wipe-right'
    reversed_pixels = bmp(work/'my-midpoint/after.bmp')
    assert reversed_pixels[8*32] == b and reversed_pixels[8*32+31] == a
    shows = [('fader','FADER_COMPLETE:25 frames A=0 B=1'),('dip','RECIPE_EXAMPLE_COMPLETE:dipToColor'),
             ('backdrop','RECIPE_EXAMPLE_COMPLETE:softBackdrop'),('print','RECIPE_EXAMPLE_COMPLETE:duotonePrint')]
    live, = recipes('Play the live examples')
    for command, (name, marker) in zip(live.splitlines(), shows, strict=True):
        assert command.endswith(name + '.js'), command
        run(['/bin/sh', '-c', command], expected=1, marker=marker)
    bridge, = recipes('Use JavaScript to write a saved edit')
    run(['/bin/sh', '-ec', bridge], shell_tools=shell_tools)
    saved = json.loads((work/'saved-dip.json').read_text())
    assert saved['id']=='two-shot-dip' and len(saved['composites'])==2
    assert bmp(work/'dip-midpoint/after.bmp')==[(51,102,153)]*512
    starter, = recipes('Try a larger project')
    run(['/bin/sh', '-ec', starter])
    first_edit = json.loads(run([cli, 'edit', 'validate', 'first-edit.yaml', '--json']))['project']
    assert len(first_edit['assets']) == len(first_edit['clips']) == 1
    from test_skill import check_skill_tree
    check_skill_tree(runtime/'.agents/skills/freej-edit',runtime)
    artifacts={str(p.relative_to(runtime)):dict(sha256=hashlib.sha256(p.read_bytes()).hexdigest(),bytes=p.stat().st_size)
               for p in sorted(work.rglob('*')) if p.is_file()}
    proof=dict(commands=len(commands),swatch_frames=9,pixels_compared=8*512+2,saved_projects=4,
               rendered_frames=95,live_shows=4,unknown_plugin_rejections=1,
               external_tools=['sed'],external_modules=False,artifacts=artifacts)
    (evidence/'proof.json').write_text(json.dumps(proof,indent=2)+'\n')
    print('PASS installed tutorial: 4 render/verifies, 9 swatches, 4 live shows, schema, starter and invalid plugin')
    return proof


if __name__=='__main__':
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('runtime',type=Path); parser.add_argument('evidence',type=Path)
    args=parser.parse_args(); check(args.runtime,args.evidence)
