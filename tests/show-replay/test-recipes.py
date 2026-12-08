#!/usr/bin/env python3
"""Recipe graph laws, saved sequence replay, audio preservation and live examples."""
import argparse
import copy
import hashlib
import importlib.util
import json
import math
import os
from pathlib import Path
import shutil
import struct
import subprocess
import sys
import tempfile
import wave
from fractions import Fraction

HERE = Path(__file__).resolve().parent
sys.dont_write_bytecode = True
spec = importlib.util.spec_from_file_location('picture_test', HERE / 'test-picture.py')
picture = importlib.util.module_from_spec(spec); spec.loader.exec_module(picture)
W, H = 32, 16


def exercise(args, root):
    root.mkdir(parents=True, exist_ok=True)
    env = dict(os.environ, SDL_VIDEODRIVER='dummy', HOME=str(root / 'empty-home'))
    (root / 'empty-home').mkdir(exist_ok=True)
    def run(command): return picture.run(command, root, env)
    caps = json.loads(run([args.cli, 'edit', 'capabilities', '--json']))
    if not any(row['id'] == 'builtin:curves' for row in caps['effects']):
        print('SKIP shipping recipes: fixture provider lacks builtin:curves'); return 77
    a = bytes(v for y in range(H) for x in range(W) for v in ((220 if (x+y)%2 else 20), 30+y*3, 10+x*4, 255))
    b = bytes(v for y in range(H) for x in range(W) for v in (10+x, 70+y, 180+x, 255))
    ramp = bytes(v for y in range(H) for x in range(W) for v in (int(x*255/31),)*3 + (255,))
    foreground = bytes(v for y in range(H) for x in range(W) for v in
                       ((230,40,90,255) if 8<=x<24 and 4<=y<12 else (0,0,0,0)))
    for name, pixels in [('A',a),('B',b),('ramp',ramp),('foreground',foreground)]: picture.png(root/(name+'.png'),pixels)
    for name, pixels in [('a',a),('b',b),('ramp',ramp),('foreground',bytes((230,40,90,255))*(W*H))]:
        (root/(name+'.rgb')).write_bytes(picture.rgb(picture.bgra(pixels))*8)
        run(['ffmpeg','-y','-v','error','-f','rawvideo','-pixel_format','rgb24','-video_size','32x16',
             '-framerate','25','-i',name+'.rgb','-c:v','rawvideo','-threads','1',name+'.mov'])
    with wave.open(str(root/'sound.wav'),'wb') as sound:
        sound.setparams((1,2,48000,0,'NONE','not compressed'))
        sound.writeframes(b''.join(struct.pack('<h',int(2000*math.sin(n*2*math.pi*311/48000))) for n in range(9600)))
    q = lambda n: dict(num=n,den=25)
    def clip(ident, asset, audio=False):
        return dict(id=ident,asset='asset-'+asset,track='audio-track' if audio else 'video',stream=0,at=q(0),
                    range=dict(unit='time',start=q(0),end=q(5)),fade_in=q(0),fade_out=q(0),
                    transform=None if audio else dict(fit='fill',rotation=0,crop=None))
    doc = dict(format='freej-edit',version=2,id='project',revision=1,
               assets=[dict(id='asset-'+n,path=n+'.mov') for n in ['a','b','ramp','foreground']]+[dict(id='asset-sound',path='sound.wav')],
               tracks=[dict(id='video',kind='video'),dict(id='audio-track',kind='audio')],
               clips=[clip('a','a'),clip('b','b'),clip('audio','sound',True)],
               canvas=dict(width=W,height=H),cadence=dict(num=25,den=1),audio=dict(sample_rate=48000,channels=1))
    back = copy.deepcopy(doc);back['clips'][1]=clip('foreground','foreground')
    back['clips'][1]['transform']['controls']=dict(scale=dict(value=.5,interpolation='hold',keys=[]))
    printing=copy.deepcopy(doc);printing['clips']=[clip('ramp','ramp'),clip('audio','sound',True)]
    script=root/'recipe-test.js'
    script.write_text('try {\ninclude('+json.dumps(str(args.javascript/'lib/picture.js'))+');\ninclude('+
        json.dumps(str(args.javascript/'lib/recipes.js'))+');\nvar dipDocument='+json.dumps(doc)+';\nvar backdropDocument='+
        json.dumps(back)+';\nvar printDocument='+json.dumps(printing)+';\n'+(HERE/'recipes.js').read_text()+
        '\n} catch(e) {echo("RECIPE_ERROR:"+String(e));quit();}\n')
    process=subprocess.run([str(args.cli),'-c','-s','32x16','-j',str(script)],cwd=root,env=env,capture_output=True,timeout=90)
    (root/'live.stdout').write_bytes(process.stdout);(root/'live.stderr').write_bytes(process.stderr)
    lines=[line[8:] for line in process.stdout.splitlines() if line.startswith(b'RECIPES:')]
    assert process.returncode==1 and len(lines)==1,([x for x in process.stdout.splitlines() if x.startswith(b'RECIPE_ERROR:')],process.stderr[-1000:])
    evidence=json.loads(lines[0]);(root/'recipe-evidence.json').write_text(json.dumps(evidence))
    a,b=picture.bgra(a),picture.bgra(b);solid=bytes((153,102,51,255))*(W*H)
    def blend(x,y,p):
        f=int(255*p);return bytes((i*(255-f)+j*f)//255 for i,j in zip(x,y))
    expected=[]
    for entry in evidence['dips']:
        p=entry['p'];frame=blend(blend(a,solid,min(2*p,1)),b,max(2*p-1,0));expected.append(frame)
        assert picture.words(entry['frame'])==frame,('dip',p)
    assert expected[2]==solid and expected[0]==a and expected[-1]==b
    fractional=[]
    for n, frame in enumerate(evidence['fractionSamples']):
        pixels=blend(blend(a,solid,min(Fraction(n,3),1)),b,max(Fraction(n-3,3),0));fractional.append(pixels)
        assert picture.words(frame)==pixels,('fractional rational phase',n)
    assert fractional[3]==solid and picture.words(evidence['fractionFiltered'])==picture.invert(solid)
    fg=picture.bgra(foreground);actual=picture.words(evidence['backdrop']);background=picture.words(evidence['background'])
    for y in range(H):
        for x in range(W):
            i=(y*W+x)*4
            assert actual[i:i+4]==(fg[i:i+4] if 8<=x<24 and 4<=y<12 else background[i:i+4]),('foreground edge',x,y)
    assert background!=a, 'background must visibly blur/dim'
    for level, frame in enumerate(evidence['backdropEndpoints']):
        pixels=picture.words(frame)
        for y in range(H):
            for x in range(W):
                i=(y*W+x)*4
                expected_pixel=fg[i:i+4] if 8<=x<24 and 4<=y<12 else (a[i:i+4] if level==0 else bytes((0,0,0,255)))
                assert pixels[i:i+4]==expected_pixel,('backdrop control endpoint',level,x,y)
    printed=picture.words(evidence['print']);expected_print=bytearray()
    for y in range(H):
        for x in range(W):
            v=int(x*255/31)
            expected_print.extend((math.floor((.3+(.6-.3)*v/255)*255+.5),math.floor((.2+(.8-.2)*v/255)*255+.5),
                                   math.floor((.1+(.9-.1)*v/255)*255+.5),255))
    assert printed==bytes(expected_print),'grayscale-to-ink/paper mapping'
    expected_contrast=bytearray()
    for y in range(H):
        for x in range(W):
            v=int(x*255/31);v=max(0,min(255,v-((128-v)*128//256) if v<128 else v+((v-128)*128//256)))
            expected_contrast.extend((math.floor((.3+(.6-.3)*v/255)*255+.5),math.floor((.2+(.8-.2)*v/255)*255+.5),
                                      math.floor((.1+(.9-.1)*v/255)*255+.5),255))
    assert picture.words(evidence['contrast'])==bytes(expected_contrast),'print contrast control mapping'
    pcm=run(['ffmpeg','-v','error','-i','sound.wav','-f','f32le','-'])
    for name,sequence in evidence['saved'].items():
        path=root/(name+'.json');path.write_text(json.dumps(sequence));output=root/(name+'.mkv')
        run([args.cli,'edit','validate',path,'--json']);run([args.cli,'edit','render',path,'-o',output,'--json'])
        decoded=run(['ffmpeg','-v','error','-i',output,'-pix_fmt','rgb24','-f','rawvideo','-'])
        frames=fractional if name=='fractionalDip' else expected if name=='dip' else [actual if name=='backdrop' else printed]*5
        expected_video=(bytes(W*H*3) if name=='fractionalDip' else b'')+b''.join(picture.rgb(frame) for frame in frames)
        assert decoded==expected_video,('saved expansion parity',name)
        samples=run(['ffmpeg','-v','error','-i',output,'-map','0:a','-f','f32le','-'])
        assert samples[:len(pcm)]==pcm and (not any(samples[len(pcm):]) if name=='fractionalDip' else samples==pcm),('audio unchanged',name)
    if args.driver:
        capture=root/'presented.bgra';run([args.driver,script,capture]);assert capture.read_bytes()==printed
    # Execute every real live example with a bounded show and copied ordinary assets.
    (root/'lib').mkdir(exist_ok=True)
    for path in (args.javascript/'lib').glob('*.js'):shutil.copyfile(path,root/'lib'/path.name)
    examples=[]
    for file,name in [('dip-to-color.js','dipToColor'),('soft-backdrop.js','softBackdrop'),('duotone-print.js','duotonePrint')]:
        example=root/('example-'+file)
        example.write_text('try { var recipeExampleOptions={frames:4};\n'+(args.examples/file).read_text()+
                           '\n} catch(e) { echo("EXAMPLE_ERROR:"+String(e)); quit(); }\n')
        result=subprocess.run([str(args.cli),'-c','-s','32x16','-j',str(example)],cwd=root,env=env,capture_output=True,timeout=60)
        (root/(file+'.stdout')).write_bytes(result.stdout);(root/(file+'.stderr')).write_bytes(result.stderr)
        assert result.returncode==1 and ('RECIPE_EXAMPLE_COMPLETE:'+name).encode() in result.stdout,(file,result.stderr[-1000:])
        examples.append(file)
    proof=dict(core_dip_samples=5,fractional_dip_samples=7,fractional_cadence=[30000,1001],fractional_first_frame=1,saved_frames=23,recipes=3,live_examples=examples,missing_dependencies=evidence['dependencies'],
               foreground_edge_pixels=W*H,tonal_ramp_pixels=W*H,audio_frames=9600,driver_unload_reentry=bool(args.driver),
               javascript={str(path.relative_to(args.javascript)):hashlib.sha256(path.read_bytes()).hexdigest()
                           for path in [args.javascript/'lib/picture.js',args.javascript/'lib/recipes.js',args.javascript/'lib/recipe-show.js']})
    (root/'recipe-proof.json').write_text(json.dumps(proof,indent=2)+'\n')
    print('PASS recipes: exact dip midpoint/endpoints, fractional offset clock, 512 foreground/tonal pixels, 23 saved frames, unchanged PCM, 3 live examples')
    return 0


if __name__=='__main__':
    p=argparse.ArgumentParser();p.add_argument('cli',type=Path);p.add_argument('javascript',type=Path);p.add_argument('--examples',type=Path);p.add_argument('--driver',type=Path);p.add_argument('--output',type=Path)
    args=p.parse_args();args.cli=args.cli.resolve();args.javascript=args.javascript.resolve()
    args.examples=args.examples.resolve() if args.examples else args.javascript/'examples'
    if args.driver:args.driver=args.driver.resolve()
    if args.output:raise SystemExit(exercise(args,args.output.resolve()))
    with tempfile.TemporaryDirectory(prefix='freej-recipes-') as name:raise SystemExit(exercise(args,Path(name)))
