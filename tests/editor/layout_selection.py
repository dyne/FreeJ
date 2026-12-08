"""One saved dual-layout revision across inspection, swatch and file output."""
import hashlib
import json
from pathlib import Path
import shutil
import subprocess

from geometry_fixture import create, save, q
from test_geometry_cues import command
from test_probe import run


def check_layout_selection(cli, root, driver, oracle):
    project, doc, _, _ = create(cli, root)
    # Six ticks end at an exact Matroska millisecond, retaining real source PCM.
    doc['clips'][0]['range']['end'] = 6
    doc['clips'][1]['range']['end'] = q(1, 4)
    doc['geometry_cues'][0]['range']['end'] = 3
    font = Path(__file__).parent / 'fonts/DejaVuSans.ttf'
    shutil.copyfile(font, root/'font.ttf')
    doc['titles'] = [dict(id='title', text='VIEW', begin=q(1,24), end=q(3,24),
        font=dict(path='font.ttf',sha256=hashlib.sha256(font.read_bytes()).hexdigest()),
        size=14,wrap_width=60,align='left',padding=2,foreground='#ffffffff',background='#ff0000ff',
        outline=dict(width=0,color='#00000000'),safe=dict(left=0,right=0,top=0,bottom=0),
        transform=dict(x=12,y=14,scale=q(1),rotation=0))]
    doc['layouts'][1]['title_placements'] = [dict(title='title',x=30,y=70)]
    save(project, doc)
    saved = project.read_bytes()
    pgm = run([oracle,root/'font.ttf','14','VIEW','60','0']).stdout
    _, geometry, _, _ = pgm.split(b'\n',3)
    rw,rh = map(int,geometry.split())
    pcm = []
    observations = []
    for layout,width,height,x,y in [('Landscape',320,180,12,14),('Portrait',180,320,30,70)]:
        view = dict(id=layout,width=width,height=height)
        explain = command(cli,root,'explain',project,'--layout',layout,'--frame',1)
        title, = explain['titles']
        bounds = dict(x=x,y=y,width=rw+4,height=rh+4)
        assert title['painted_bounds'] == bounds, (layout,title,bounds)
        assert explain['view'] == view and explain['layout'] == layout
        folder = root/layout
        folder.mkdir()
        subprocess.run([driver,project,layout,folder],input='0 1 2 3 4 5',text=True,check=True,timeout=30)
        expected = b''.join((folder/f'{n}.rgb').read_bytes() for n in range(6))
        decoded = []
        for operation in ['render','preview']:
            output=root/f'{layout}-{operation}.mkv'
            report=command(cli,root,operation,project,'--layout',layout,'-o',output)
            assert report['view'] == view and report['frames'] == 6
            pixels=run(['ffmpeg','-v','error','-i',output,'-map','0:v:0','-pix_fmt','rgb24',
                        '-f','rawvideo','-']).stdout
            assert pixels == expected, (layout,operation,'pre-display composition differs')
            sound=run(['ffmpeg','-v','error','-i',output,'-map','0:a:0','-f','f32le','-']).stdout
            pcm.append(sound)
            decoded.append(pixels)
        assert decoded[0] == decoded[1]
        swatch=root/(layout+'-swatch')
        report=command(cli,root,'swatch',project,'--layout',layout,'--frame',1,'-o',swatch)
        assert report['view'] == view and report['explain']['titles'][0]['painted_bounds'] == bounds
        # Swatches use a documented nearest-center reduction to a 256px edge.
        sw,sh=(256,144) if layout=='Landscape' else (144,256)
        frame=expected[width*height*3:width*height*6]
        reduced=bytearray()
        for yy in range(sh):
            for xx in range(sw):
                offset=((2*yy+1)*height//(2*sh)*width+(2*xx+1)*width//(2*sw))*3
                reduced.extend(frame[offset:offset+3])
        actual=run(['ffmpeg','-v','error','-i',swatch/'after.bmp','-pix_fmt','rgb24','-f','rawvideo','-']).stdout
        assert actual == reduced
        observations.append(dict(view=view,title_bounds=bounds,rgb_sha256=hashlib.sha256(expected).hexdigest(),
                                 pcm_sha256=hashlib.sha256(pcm[-1]).hexdigest()))
    assert pcm[0] and all(sound == pcm[0] for sound in pcm)
    default=command(cli,root,'explain',project,'--frame',1)
    explicit=command(cli,root,'explain',project,'--frame',1,'--layout','Landscape')
    assert default == explicit
    default_output=root/'default.mkv'
    command(cli,root,'render',project,'-o',default_output)
    assert default_output.read_bytes() == (root/'Landscape-render.mkv').read_bytes()
    for operation in ['explain','swatch','preview','render']:
        output=root/(operation+'-unknown')
        args=['--frame',1] if operation in ['explain','swatch'] else []
        if operation != 'explain': args += ['-o',output]
        report=command(cli,root,operation,project,'--layout','Missing',*args,error=True)
        assert report['error']['field'] == '/layout' and not output.exists()
        assert not list(root.glob('.'+output.name+'.freej-*'))
    assert project.read_bytes() == saved
    (root/'layout-observations.json').write_text(json.dumps(observations,indent=2)+'\n')
    print('PASS same saved dual-layout revision: exact title bounds, cue/player RGB, file preview, swatch, shared PCM, omitted default and unknown-layout no output')
