#!/usr/bin/env python3
"""Verify the actual versioned musl archive and run its offline editing workflow."""
import argparse
import datetime
import hashlib
import json
import os
from pathlib import Path, PurePosixPath
import re
import struct
import subprocess
import sys
import tarfile

sys.dont_write_bytecode = True
sys.path.insert(0, str(Path(__file__).resolve().parent/'editor'))
from test_transition_walkthrough import check


def sha(path):
    with path.open('rb') as stream:
        return hashlib.file_digest(stream, 'sha256').hexdigest()


def verify(archive, stage, build, evidence):
    evidence.mkdir(parents=True)  # Require a clean run, never reuse edited outputs.
    extracted=evidence/'extracted'; extracted.mkdir()
    members=[]
    with tarfile.open(archive) as source:
        names=set()
        for item in source:
            path=PurePosixPath(item.name)
            assert path.parts[0]=='freej' and not path.is_absolute() and '..' not in path.parts,item.name
            assert item.name not in names,item.name
            names.add(item.name)
            assert item.isfile() or item.isdir() or item.issym() or item.islnk(),item.name
            members.append(dict(path=item.name,bytes=item.size,type=item.type.decode(),link=item.linkname or None))
        source.extractall(extracted,filter='data')
    runtime=extracted/'freej'; binary=runtime/'bin/freej'
    binary_hash=sha(binary)
    assert binary_hash==sha(stage/'bin/freej')==sha(build/'src/freej'),'executable bytes differ'
    assert os.access(binary,os.X_OK)
    for path in runtime.rglob('*'):
        assert path.resolve().is_relative_to(runtime),str(path)
        if path.is_file(): assert path.suffix not in ('.a','.o','.so'),str(path)
    # Every packaged staged notice and provenance byte survives extraction.
    docs=stage/'share/doc/freej'
    parity=[]
    for source_dir,destination in [('frei0r/licenses','licenses'),('clay','licenses/clay'),
                                  ('mini-yaml','licenses/mini-yaml'),('btrack','licenses/btrack'),
                                  ('lunasvg','licenses/lunasvg'),
                                  ('pdf','licenses/pdf'),
                                  ('frei0r','provenance/frei0r'),('spidermonkey/provenance','provenance/spidermonkey'),
                                  ('scripts/javascript/lib','examples/lib'),('scripts/javascript/examples','examples/javascript'),
                                  ('editor/transitions','examples/transitions'),('editor/demo','examples/interview'),
                                  ('editor/layouts','examples/layouts'),('examples/svg','examples/svg'),
                                  ('skills/freej','.agents/skills/freej')]:
        for path in sorted((docs/source_dir).rglob('*')):
            if not path.is_file() or source_dir=='frei0r' and path.parent!=docs/source_dir:continue
            target=runtime/destination/path.relative_to(docs/source_dir)
            assert target.is_file() and sha(path)==sha(target),(path,target)
            parity.append(dict(member=str(target.relative_to(extracted)),sha256=sha(target),bytes=target.stat().st_size))
    for name in ['licenses/COPYING','licenses/frei0r/COPYING','licenses/spidermonkey/LICENSE',
                 'licenses/btrack/LICENSE.txt','licenses/btrack/NOTICE',
                 'licenses/spidermonkey/licenses.json','examples/transitions/LICENSE-CC0.txt',
                 'examples/interview/LICENSE-DejaVu.txt','examples/layouts/LICENSE-DejaVu.txt']:
        assert (runtime/name).is_file() and (runtime/name).stat().st_size>0,name
    pc=(stage/'lib/pkgconfig/freej.pc').read_text()
    capabilities=next(line.removeprefix('capabilities=') for line in pc.splitlines()
                      if line.startswith('capabilities=')).split()
    if 'lunasvg' in capabilities:
        for notice in ('LunaSVG-LICENSE','PlutoVG-LICENSE','FTL.TXT','NOTICE'):
            path=runtime/'licenses/lunasvg'/notice
            assert path.is_file() and path.stat().st_size>0,notice
    if 'pdf' in capabilities:
        assert archive.name == 'freej-linux-amd64-static-pdf.tar.gz'
        for notice in ('poppler-COPYING', 'poppler-COPYING3', 'jpeg-LICENSE.md',
                       'jpeg-README.ijg', 'pdf-musl.lock', 'manifest.json'):
            path = runtime / 'licenses/pdf' / notice
            assert path.is_file() and path.stat().st_size > 0, notice
    else:
        assert archive.name == 'freej-linux-amd64-static.tar.gz'
    pdf_example = runtime / 'examples/javascript/pdf-slides'
    pdf_command = [sys.executable, str(Path(__file__).parent / 'pdf/installed-show.py'),
                    '--prefix', str(runtime), '--example', str(pdf_example),
                    '--expect', 'on' if 'pdf' in capabilities else 'off',
                    '--evidence', str(evidence / 'pdf-example')]
    if 'pdf' not in capabilities:
        # Stock archive validation predates optional Landlock isolation and must
        # still run its other gates on kernels/containers without that facility.
        pdf_command.append('--allow-unavailable-isolation')
    pdf_result = subprocess.run(pdf_command)
    if pdf_result.returncode != 0 and not (pdf_result.returncode == 77 and 'pdf' not in capabilities):
        raise subprocess.CalledProcessError(pdf_result.returncode, pdf_command)
    pdf_example_proof = json.loads((evidence / 'pdf-example/proof.json').read_text())
    if pdf_result.returncode == 77:
        assert pdf_example_proof['status'] == 'skipped' and not pdf_example_proof['subcheckExecuted']
        assert pdf_example_proof['landlockProbe']['status'] == 'unavailable'
    assert 'blender' not in capabilities, 'GPU Blender backend must stay outside the static package'
    blender_example=runtime/'examples/javascript/blender-playback'
    blender_invocations=[]
    detect=evidence/'blender-detect.js'
    detect.write_text("if(typeof BlenderLayer!=='undefined') throw Error('Blender leaked into static');echo('BLENDER_STATIC_OFF');quit();\n")
    for label,script,marker in [('example',blender_example/'show.js',b'BlenderLayer unavailable:'),
                                ('capability',detect,b'BLENDER_STATIC_OFF')]:
        command=[str(binary),'-s','128x96','-j',str(script)]
        output=subprocess.run(command,cwd=blender_example,env=os.environ|{'SDL_VIDEODRIVER':'dummy'},capture_output=True,timeout=10)
        for stream in ['stdout','stderr']:(evidence/('blender-'+label+'.'+stream)).write_bytes(getattr(output,stream))
        assert output.returncode==1 and marker in output.stdout,(command,output.returncode,output.stdout,output.stderr)
        blender_invocations.append(dict(command=command,cwd=str(blender_example),exit=output.returncode,expectedExit=1,
            stdoutSha256=sha(evidence/('blender-'+label+'.stdout'))))
    # Engine notices include build-specific licenses and materialized source notices.
    for path in (docs/'spidermonkey').rglob('*'):
        relative=path.relative_to(docs/'spidermonkey')
        if not path.is_file() or relative.parts[0]=='provenance' or path.name in ('engine.lock','native-stack-static.patch','sourcestamp.txt'):continue
        assert sha(path)==sha(runtime/'licenses/spidermonkey'/relative),relative
    proof=json.loads((build/'musl-proof.json').read_text())
    assert proof['binary_sha256']==binary_hash and proof['map_sha256']==sha(build/'src/freej.map')
    assert proof['elf']==dict(x86_64=True,interpreter=False,needed=False)
    assert proof['sdk_engine_members']==0 and proof['bundle']['sdk_bundle_members']==0
    assert proof['bundle']['provenance_sha256']==sha(runtime/'provenance/frei0r/provenance.json')
    engine=json.loads((runtime/'provenance/spidermonkey/provenance.json').read_text())
    assert engine['archive_sha256']==proof['engine_sha256']
    for flag in ['-hW','-lW','-dW']:
        output=subprocess.check_output(['readelf',flag,binary],text=True)
        (evidence/('readelf'+flag+'.txt')).write_text(output)
        assert '(NEEDED)' not in output and not re.search(r'^\s*INTERP\s',output,re.M)
        if flag=='-hW':assert 'Advanced Micro Devices X86-64' in output
    env=dict(PATH='/no-external-tools',HOME=str(evidence/'empty-home'),LANG='C',
             SDL_VIDEODRIVER='dummy',SDL_AUDIODRIVER='dummy',FREI0R_PATH='/no-external-modules')
    (evidence/'empty-home').mkdir()
    version=subprocess.run([binary,'-v'],cwd=runtime,env=env,capture_output=True,timeout=15)
    assert version.returncode==0
    version_text=(runtime/'VERSION').read_text().strip()
    assert re.fullmatch(r'[0-9]+\.[0-9]+\.[0-9]+',version_text)
    assert f'freej version {version_text}   '.encode() in version.stdout+version.stderr
    svg_example = None
    if 'lunasvg' in capabilities:
        example = runtime/'examples/svg'
        command = [str(binary), '-c', '-s', '320x192', '-j', 'bolt-washer.js']
        output = subprocess.run(command, cwd=example, env=env, capture_output=True, timeout=30)
        (evidence/'svg-example.stdout').write_bytes(output.stdout)
        (evidence/'svg-example.stderr').write_bytes(output.stderr)
        # FreeJ uses exit 1 when the startup script calls quit().
        assert output.returncode == 1, (output.returncode, output.stdout, output.stderr)
        assert b'named group, anonymous child, bounds, picking and transparent hole verified' in output.stdout
        svg_example = dict(command=command, cwd=str(example), environment=env, exit=output.returncode)
    caps=subprocess.run([binary,'edit','capabilities','--json'],cwd=runtime,env=env,capture_output=True,timeout=60)
    assert caps.returncode==0
    (evidence/'capabilities.json').write_bytes(caps.stdout)
    capabilities=json.loads(caps.stdout)
    machine=json.loads((runtime/'.agents/skills/freej/references/frei0r-inventory.json').read_text())
    assert machine['abi_inventory']==capabilities['frei0r_inventory'] and machine['build']['executable_sha256']==binary_hash
    catalog=json.loads((runtime/'provenance/frei0r/plugins.json').read_text())
    assert {p['id'] for p in catalog['plugins']}=={p['canonical_id'] for p in machine['abi_inventory']['plugins']}
    for name in ['manifest','provenance','omissions']:
        assert json.loads((runtime/f'provenance/frei0r/{name}.json').read_text())==machine['abi_inventory']['bundle'][name]
    # Native runtime receives only extracted paths, shipped inputs, empty HOME,
    # no external modules and no executable search path. Python is the observer.
    walkthrough=check(runtime,evidence/'walkthrough')
    # Lower every shared recipe with only the archive's media and JS helpers.
    # The observer serializes documents; authoring, rendering and verification
    # are performed by the packaged executable, with no tool search path.
    work=runtime/'examples/transitions'
    template=json.loads((work/'join.json').read_text());template.pop('transitions')
    for clip in template['clips']:
        clip['at']=dict(num=0,den=1)
        clip['range']=dict(unit='time',start=dict(num=0,den=1),end=dict(num=5,den=25))
    script=work/'saved-recipes.js'
    script.write_text('include("../lib/picture.js"); include("../lib/recipes.js");\nvar template='+json.dumps(template)+';\n'+'''
var back=JSON.parse(JSON.stringify(template));
back.clips[1].transform.controls={scale:{value:.5,interpolation:"hold",keys:[]}};
var printing=JSON.parse(JSON.stringify(template)); printing.clips.pop();
var saved={
    dip:PictureRecipes.lower(PictureRecipes.expand("dipToColor",{color:[.2,.4,.6],progress:PictureRecipes.timedProgress(0,5,template.cadence)}),
        template,{A:"shot-a",B:"shot-b"},{id:"dip",frames:5}),
    backdrop:PictureRecipes.lower(PictureRecipes.expand("softBackdrop",{softness:.05,dim:.35}),
        back,{background:"shot-a",foreground:"shot-b"},{id:"backdrop",frames:5}),
    print:PictureRecipes.lower(PictureRecipes.expand("duotonePrint",{ink:[.08,.12,.2],paper:[.95,.9,.75],contrast:.5}),
        printing,{target:"shot-a"},{id:"print",frames:5})
};
echo("SAVED_RECIPES:"+JSON.stringify(saved));quit();
''')
    recipe_commands=[]
    def recipe_run(arguments,expected=0):
        command=[str(binary),*arguments];started=datetime.datetime.now(datetime.timezone.utc).isoformat()
        result=subprocess.run(command,cwd=work,env=env,capture_output=True,timeout=60)
        label=f'recipe-{len(recipe_commands)+1:02d}'
        (evidence/(label+'.stdout')).write_bytes(result.stdout)
        (evidence/(label+'.stderr')).write_bytes(result.stderr)
        recipe_commands.append(dict(command=command,cwd=str(work),environment=env,exit=result.returncode,expected=expected,
            startedAt=started,completedAt=datetime.datetime.now(datetime.timezone.utc).isoformat(),
            stdout=label+'.stdout',stderr=label+'.stderr'))
        (evidence/'recipe-commands.json').write_text(json.dumps(recipe_commands,indent=2)+'\n')
        assert result.returncode==expected,(arguments,result.stdout[-1000:],result.stderr[-1000:])
        return result.stdout
    output=recipe_run(['-c','-s','32x16','-j',script.name],expected=1)
    documents=[line[len(b'SAVED_RECIPES:'):] for line in output.splitlines() if line.startswith(b'SAVED_RECIPES:')]
    assert len(documents)==1,output
    saved=json.loads(documents[0]);assert set(saved)=={'dip','backdrop','print'}
    for name,document in saved.items():
        path=f'recipe-{name}.json';delivery=f'recipe-{name}.mkv'
        (work/path).write_text(json.dumps(document,indent=2)+'\n')
        for args in [['validate',path],['swatch',path,'--frame','2','-o',f'recipe-{name}-midpoint'],
                     ['render',path,'-o',delivery],['verify',path,delivery,'--target','technical']]:
            result=json.loads(recipe_run(['edit',*args,'--json']));assert result['ok']
        assert result['video']['decoded_frames']==5
    data=(work/'recipe-dip-midpoint/after.bmp').read_bytes()
    offset=struct.unpack_from('<I',data,10)[0];bpp=struct.unpack_from('<H',data,28)[0]
    assert bpp in (24,32)
    stride=((32*bpp+31)//32)*4
    for y in range(16):
        for x in range(32):
            start=offset+y*stride+x*(bpp//8)
            assert tuple(data[start:start+3][::-1])==(51,102,153)
    report=dict(observedAt=datetime.datetime.now(datetime.timezone.utc).isoformat(),version=version_text,
        archive=dict(path=str(archive),sha256=sha(archive),bytes=archive.stat().st_size),
        binary=dict(sha256=binary_hash,stage=str(stage/'bin/freej'),extracted=str(binary),build=str(build/'src/freej')),
        sourceInstalledExtractedBytesEqual=True,elf=dict(x86_64=True,interpreter=False,needed=False),
        inventory=dict(pluginCount=len(catalog['plugins']),abiMatches=True,producerMatches=True),
        linkProof=dict(path=str(build/'musl-proof.json'),sha256=sha(build/'musl-proof.json')),
        noticeProvenanceParity=parity,memberCount=len(members),svgExample=svg_example,pdfExample=pdf_example_proof,
        blenderExample=dict(constructorAbsent=True,explanation=True,invocations=blender_invocations),
        walkthrough={k:v for k,v in walkthrough.items() if k!='artifacts'},
        savedRecipes=dict(recipes=3,renderedFrames=15,swatches=3,exactDipPixels=512,commands=len(recipe_commands)))
    (evidence/'members.json').write_text(json.dumps(members,indent=2)+'\n')
    (evidence/'proof.json').write_text(json.dumps(report,indent=2)+'\n')
    print(f'PASS versioned static archive: {len(members)} members, {len(catalog["plugins"])} inventory entries, ELF/link provenance, notices, extracted editing workflow, 3 saved recipes/15 frames')


if __name__=='__main__':
    parser=argparse.ArgumentParser(description=__doc__)
    for name in ['archive','stage','build','evidence']:parser.add_argument(name,type=Path)
    args=parser.parse_args()
    verify(*(getattr(args,n).resolve() for n in ['archive','stage','build','evidence']))
