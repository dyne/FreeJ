#!/usr/bin/env python3
"""Installed title/SRT contract against independent SDL_ttf and RGB oracles."""
import copy
from fractions import Fraction as F
import hashlib
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys

sys.dont_write_bytecode = True
from keynote_fixture import add_caption_glossary
from test_probe import run
from test_resolve import workspace, document_time as q


def main():
    build, oracle = map(lambda p: Path(p).resolve(), sys.argv[1:3])
    replacement_helper=Path(sys.argv[3]).resolve();replacement_method=sys.argv[4]
    ffmpeg = shutil.which('ffmpeg')
    font = Path(__file__).parent / 'fonts/DejaVuSans.ttf'
    digest = hashlib.sha256(font.read_bytes()).hexdigest()
    assert digest == '57f73e11f51999432bf7ab22ce55b6f945d5eca1bf824404cfa9ec2e3718c84e'
    evidence = build / 'tests/edit-text-evidence'
    evidence.mkdir(exist_ok=True)
    count = 0
    def passed(name):
        nonlocal count
        count += 1
        print('PASS', name, flush=True)
    with workspace(build) as root:
        package = root / 'package'
        run(['cmake', '--install', build, '--prefix', package])
        cli = package / 'bin/freej'
        from layout_selection import check_layout_selection
        check_layout_selection(cli,root/'layout-selection',build/'tests/editor-cue-driver',oracle)
        env = os.environ.copy()
        env.update(PATH='/no-runtime-tools', HOME=str(root), SDL_VIDEODRIVER='freej-invalid-driver')
        for key in ['DISPLAY', 'WAYLAND_DISPLAY', 'PIPEWIRE_REMOTE', 'PULSE_SERVER']:
            env.pop(key, None)
        shutil.copyfile(font, root / 'font.ttf')
        project, output = root / 'project.json', root / 'titles.mkv'
        def call(command, *args, error=None):
            project.write_text(json.dumps(doc))
            result = subprocess.run([str(cli), 'edit', command, str(project), *map(str,args), '--json'],
                                    capture_output=True, env=env, timeout=90)
            answer = json.loads(result.stdout)
            if error is None:
                assert result.returncode == 0 and answer['ok'], (answer, result.stderr)
            else:
                assert result.returncode != 0 and answer['error']['code'] == error, answer
            return answer
        def srt(data, error=None):
            source = root / 'captions.srt'
            source.write_bytes(data)
            result = subprocess.run([str(cli), 'edit', 'import-srt', str(source), '--json'], capture_output=True, env=env)
            answer = json.loads(result.stdout)
            assert (result.returncode == 0) == (error is None), answer
            if error:
                assert answer['error']['code'] == error, answer
            return answer
        original = '7\r\n00:00:00,040 --> 00:00:00,120\r\nÉté à Zürich\r\nÀ bientôt, garçon!\r\n'.encode()
        imported = srt(original)
        assert imported['cues'] == [{'id':'srt-7','begin':q(F(1,25)),'end':q(F(3,25)),
                                     'text':'Été à Zürich\nÀ bientôt, garçon!'}]
        for data in [original, original.replace(b'\r\n', b'\n'), b'\xef\xbb\xbf'+original]:
            answer = srt(data)
            assert answer['cues'] == imported['cues']
            assert answer['source_sha256'] == hashlib.sha256(data).hexdigest()
        passed('SRT-stable-IDs-CRLF-UTF8-exact-exclusive-milliseconds')
        for malformed in [b'1\n00:00:00.000 --> 00:00:00,100\nx',
                          b'1\n00:00:00,200 --> 00:00:00,100\nx',
                          b'1\n00:60:00,000 --> 00:60:01,000\nx',
                          b'1\n00:00:00,000 --> 00:00:00,100\n',
                          b'1\r00:00:00,000 --> 00:00:00,100\nx',
                          b'1\n00:00:00,000 --> 00:00:00,100 X1:0\nx',
                          b'1\n00:00:00,000 --> 00:00:00,100\nx\n\n1\n00:00:00,200 --> 00:00:00,300\ny']:
            srt(malformed, 'invalid_request')
        srt(b'1\n00:00:00,000 --> 00:00:00,100\n\xff', 'invalid_json')
        passed('SRT-malformed-clocks-empty-duplicate-and-invalid-UTF8')

        for width, height in [(1920,1080), (1080,1920)]:
            # Dark patterned footage ensures even alpha=1 white glyph edges change a pixel.
            rows = [bytes([20,30,40,40,20,30])*(width//2), bytes([40,20,30,20,30,40])*(width//2)]
            base = b''.join(rows[y%2] for y in range(height))
            raw, movie = root/'footage.rgb', root/'footage.mov'
            raw.write_bytes(base*4)
            run([ffmpeg,'-v','error','-y','-f','rawvideo','-pixel_format','rgb24','-video_size',f'{width}x{height}',
                 '-framerate','25','-i',raw,'-c:v','rawvideo','-threads','1',movie])
            title = dict(imported['cues'][0],font={'path':'font.ttf','sha256':digest},size=48,
                         wrap_width=600,align='center',padding=12,foreground='#ffff00ff',background='#00000000',
                         outline={'width':2,'color':'#ffffffff'},safe={'left':50,'right':50,'top':50,'bottom':50},
                         transform={'x':100,'y':height-250,'scale':q(F(1)),'rotation':0})
            doc = {'format':'freej-edit','version':2,'id':'project','revision':1,
                   'assets':[{'id':'asset','path':movie.name}], 'tracks':[{'id':'track','kind':'video'}],
                   'clips':[{'id':'clip','asset':'asset','track':'track','stream':0,'at':q(F(0)),
                             'range':{'unit':'frames','start':0,'end':4}, 'fade_in':q(F(0)), 'fade_out':q(F(0)),
                             'transform':{'fit':'fit','rotation':0,'crop':None}}],
                   'canvas':{'width':width,'height':height},'cadence':q(F(25)),
                   'audio':{'sample_rate':48000,'channels':2},'titles':[title]}
            pgm = run([oracle,root/'font.ttf','48',title['text'],'600','1']).stdout
            # Independently captured direct-SDL reference, identical in both pinned profiles.
            assert hashlib.sha256(pgm).hexdigest() == '352a5b99ecc57702c73278ad65adb36a3c2d660e10eb52674f7132b4b94876cb'
            _, geometry, _, alpha = pgm.split(b'\n',3)
            rw,rh = map(int,geometry.split())
            assert len(alpha) == rw*rh
            # Independent standard source-over oracle for two opaque inks over transparent padding.
            pw,ph = rw+28,rh+28
            def a(x,y):
                x-=14;y-=14
                return alpha[y*rw+x] if 0<=x<rw and 0<=y<rh else 0
            pixels = []
            for y in range(ph):
                for x in range(pw):
                    outline = max(a(x+dx,y+dy) for dx in range(-2,3) for dy in range(-2,3))
                    fg = a(x,y)
                    opacity = fg+(outline*(255-fg)+127)//255
                    # White outline under yellow foreground: R/G always 255.
                    blue = (outline*(255-fg)+opacity//2)//opacity if opacity else 0
                    pixels.append((255,255,blue,opacity))
            for variant in ['normal','clipped-rotated-scaled']:
                if variant != 'normal':
                    title['transform'] = {'x':-30,'y':40,'scale':q(F(3,2)),'rotation':90}
                info = call('validate')['resolved']['titles'][0]
                assert (info['raster_width'],info['raster_height']) == (rw,rh)
                transform = title['transform']
                scale = F(transform['scale']['num'],transform['scale']['den'])
                tw,th = (pw,ph) if variant=='normal' else (ph,pw)
                ow,oh = -(-tw*scale.numerator//scale.denominator),-(-th*scale.numerator//scale.denominator)
                expected = bytearray(base)
                touched = []
                for y in range(oh):
                    for x in range(ow):
                        u = min(tw-1,int(F(2*x+1,2)/scale)); v = min(th-1,int(F(2*y+1,2)/scale))
                        sx,sy = (u,v) if variant=='normal' else (pw-1-v,u)
                        red,green,blue,opacity = pixels[sy*pw+sx]
                        dx,dy = x+transform['x'],y+transform['y']
                        if not opacity or not(0<=dx<width and 0<=dy<height): continue
                        touched.append((dx,dy)); offset = (dy*width+dx)*3
                        for k,ink in enumerate((red,green,blue)):
                            expected[offset+k] = (ink*opacity+base[offset+k]*(255-opacity)+127)//255
                xs,ys = zip(*touched)
                bbox = {'x':min(xs),'y':min(ys),'width':max(xs)-min(xs)+1,'height':max(ys)-min(ys)+1}
                assert info['painted_bounds'] == bbox, (info,bbox)
                if variant=='normal':
                    assert info['safe_overflow_edges'] == [] and info['clipped_edges'] == []
                else:
                    assert 'left' in info['safe_overflow_edges'] and 'left' in info['clipped_edges']
                call('render','-o',output)
                decoded = run([ffmpeg,'-v','error','-i',output,'-pix_fmt','rgb24','-fps_mode','passthrough','-f','rawvideo','-']).stdout
                assert decoded == base+bytes(expected)*2+base, f'pixel/timing mismatch {width} {variant}'
                assert call('explain','--frame',0)['titles'] == []
                assert call('explain','--frame',1)['titles'][0] == info
                assert call('explain','--frame',3)['titles'] == []
                name = f'{width}x{height}-{variant}'
                (evidence/(name+'.ppm')).write_bytes(f'P6\n{width} {height}\n255\n'.encode()+decoded[width*height*3:width*height*6])
                (evidence/(name+'.json')).write_text(json.dumps(info,indent=2))
                passed(name+'-all-four-export-frames-exact-oracle-pixels-bounds-and-cue-end')
            # Safe guides report each edge and never silently shift a title.
            title['background'] = '#000000ff'
            title['safe'] = {'left':width//2,'right':width-width//2-1,
                             'top':height//2,'bottom':height-height//2-1}
            title['transform'] = {'x':width//2-20,'y':height//2-20,'scale':q(F(1)),'rotation':0}
            assert call('validate')['resolved']['titles'][0]['safe_overflow_edges'] == ['left','top','right','bottom']
            title['safe'] = {'left':50,'right':50,'top':50,'bottom':50}
            # Opaque backing and right-aligned wrapped long accented title.
            title['text'] = 'Été à Zürich, garçon! Une très longue légende à lire sans perdre les accents. '*3
            title['align'] = 'right'; title['background'] = '#000000ff';title['wrap_width'] = 450
            title['transform'] = {'x':80,'y':80,'scale':q(F(1)),'rotation':0}
            long_info = call('validate')['resolved']['titles'][0]
            assert long_info['raster_height'] > rh
            call('render','-o',output)
            decoded = run([ffmpeg,'-v','error','-i',output,'-pix_fmt','rgb24','-f','rawvideo','-']).stdout
            assert len(decoded)==width*height*12
            painted = decoded[width*height*3:width*height*6]
            lw,lh = long_info['raster_width']+28,long_info['raster_height']+28
            assert long_info['painted_bounds'] == {'x':80,'y':80,'width':min(lw,width-80),'height':min(lh,height-80)}
            # Opaque backing independently makes the entire clipped padded box painted.
            changed = [i for i in range(width*height) if painted[i*3:i*3+3] != base[i*3:i*3+3]]
            assert len(changed) == min(lw,width-80)*min(lh,height-80)
            assert min(i%width for i in changed) == 80 and min(i//width for i in changed) == 80
            assert max(i%width for i in changed) == min(80+lw,width)-1
            assert max(i//width for i in changed) == min(80+lh,height)-1
            (evidence/f'{width}x{height}-long.ppm').write_bytes(f'P6\n{width} {height}\n255\n'.encode()+decoded[width*height*3:width*height*6])
            (evidence/f'{width}x{height}-long.json').write_text(json.dumps(long_info,indent=2))
            passed(f'{width}x{height}-long-accented-wrapped-title-and-background')

        original = copy.deepcopy(title)
        cases = [('font/path','missing.ttf','missing_font'),('font/sha256','0'*64,'font_digest_mismatch'),
                 ('text','\U0010ffff','missing_glyph'),('text','x'*16385,'text_overflow'),
                 ('transform/scale',q(F(0)),'invalid_request'),('end',q(F(1)),'invalid_request')]
        for field,value,error in cases:
            doc['titles'][0] = copy.deepcopy(original)
            target = doc['titles'][0];keys=field.split('/')
            for key in keys[:-1]: target=target[key]
            target[keys[-1]]=value
            answer = call('validate',error=error)
            assert answer['error']['field'].startswith('/titles/0/')
            if error == 'missing_glyph':
                assert answer['error']['message'] == 'missing_glyph: U+10FFFF'
        passed('missing-font-digest-missing-glyph-overflow-scale-and-range-errors')
        doc['titles'][0] = original
        before = (root/'font.ttf').read_bytes()
        call('render','-o',root/'font.ttf',error='invalid_request')
        assert (root/'font.ttf').read_bytes() == before
        passed('font-asset-preserved-against-output')

        saved = copy.deepcopy(doc)
        captions = root/'captions.srt'
        captions.write_bytes(original_srt := (
            '7\r\n00:00:00,040 --> 00:00:00,120\r\nÉté à Zürich\r\nÀ bientôt, garçon!\r\n'.encode()))
        doc['titles'] = []
        doc['subtitle_attachments'] = [{
            'id': 'captions', 'asset': 'asset', 'stream': 0, 'path': captions.name,
            'sha256': hashlib.sha256(original_srt).hexdigest(), 'source_time_base': q(F(1,1000)),
        }]
        doc['layout_scene'] = 'caption-box.json'
        (root/doc['layout_scene']).write_text(json.dumps({
            'width': width, 'height': height, 'root': {'id': 'canvas', 'children': [{
                'id': 'caption', 'width': width, 'height': 350,
                'overlay': {'anchor': 'bottom-left', 'z': 1},
            }]},
        }))
        role = {k:v for k,v in original.items() if k not in ('id','text','begin','end')}
        role.update(size=54, align='center', background='#00000000', foreground='#ffffffff', anchor='top-center',
                    safe={'left':64,'right':64,'top':18,'bottom':70},
                    transform={'x':0,'y':0,'scale':q(F(1)),'rotation':0})
        doc['design'] = {'roles': {'caption': role}}
        doc['subtitle_style'] = {'visible': True,'box':'caption','role':'caption'}
        assert not call('explain','--frame',0)['subtitles']
        caption, = call('explain','--frame',1)['subtitles']
        assert caption['cue'] == imported['cues'][0] and caption['visible']
        assert not call('explain','--frame',3)['subtitles']
        call('render','-o',output)
        decoded = run([ffmpeg,'-v','error','-i',output,'-pix_fmt','rgb24','-fps_mode','passthrough',
                       '-f','rawvideo','-']).stdout
        stride = width*height*3
        frames = [decoded[i:i+stride] for i in range(0,len(decoded),stride)]
        assert frames[0] == frames[3] == base and frames[1] == frames[2] != base
        l,t,r,b = width,height,0,0
        for y in range(height):
            start = y*width*3
            if frames[1][start:start+width*3] == base[start:start+width*3]:
                continue
            for x in range(width):
                position = start+x*3
                if frames[1][position:position+3] != base[position:position+3]:
                    l,t,r,b = min(l,x),min(t,y),max(r,x+1),max(b,y+1)
        assert caption['painted_bounds'] == {'x':l,'y':t,'width':r-l,'height':b-t}
        assert 64 <= l < r <= width-64 and height-332 <= t < b <= height-70
        call('render','-o',root/'font.ttf',error='invalid_request')
        font_pin = role['font']
        role['font'] = dict(font_pin, sha256='0'*64)
        assert call('validate',error='font_digest_mismatch')['error']['field'] == '/subtitle_style/font/sha256'
        role['font'] = font_pin
        passed('source-subtitle-native-raster-safe-ink-exclusive-end-and-font-pin')

        caption_patch = root/'caption.patch.json'
        edit = {'op':'set_caption','attachment':'captions','sha256':hashlib.sha256(original_srt).hexdigest(),
                'cue':'srt-7','text':'Prêt à Zürich…','hidden':False}
        def patch_caption(op):
            caption_patch.write_text(json.dumps({'format':'freej-edit-patch','version':1,
                                                  'expected_revision':doc['revision'],'operations':[op]}))
            return call('patch','--patch',caption_patch)
        replaced = patch_caption(edit)
        doc = replaced['project']
        corrected, = call('explain','--frame',1)['subtitles']
        assert corrected['cue'] == caption['cue'] and corrected['visible']
        assert corrected['caption'] == {'text':edit['text'],'hidden':False}
        call('render','-o',output)
        decoded = run([ffmpeg,'-v','error','-i',output,'-pix_fmt','rgb24','-fps_mode','passthrough',
                       '-f','rawvideo','-']).stdout
        assert len(decoded) == 4*stride
        corrected_pixels = decoded[stride:2*stride]
        assert corrected_pixels != base and corrected_pixels != frames[1]
        hidden = patch_caption(dict(edit,hidden=True))
        doc = hidden['project']
        suppressed, = call('explain','--frame',1)['subtitles']
        assert suppressed['cue'] == caption['cue'] and suppressed['caption'] == {'text':edit['text'],'hidden':True}
        assert not suppressed['visible'] and suppressed['painted_bounds'] is None
        call('render','-o',output)
        assert run([ffmpeg,'-v','error','-i',output,'-pix_fmt','rgb24','-fps_mode','passthrough',
                    '-f','rawvideo','-']).stdout == base*4
        caption_patch.write_text(json.dumps(hidden['inverse']))
        doc = call('patch','--patch',caption_patch)['project']
        assert call('explain','--frame',1)['subtitles'] == [corrected]
        assert captions.read_bytes() == original_srt
        passed('caption-replace-hide-and-undo-use-native-raster-and-preserve-SRT')

        add_caption_glossary(root, doc)
        glossary_project, glossary_source = root/'glossary-layouts.json', root/'glossary.srt'
        original_glossary = glossary_project.read_bytes()
        original_glossary_source = glossary_source.read_bytes()
        glossary_doc = json.loads(original_glossary)
        files_before = set(root.iterdir())
        def glossary(command, *args, error=None):
            result = subprocess.run([str(cli),'edit',command,str(glossary_project),*args,'--json'],
                                    capture_output=True,env=env,timeout=30)
            answer = json.loads(result.stdout)
            if error is None:
                assert result.returncode == 0 and answer['ok'], (answer,result.stderr)
            else:
                assert result.returncode == 2 and answer['error']['field'] == error, answer
            return answer
        # This fixture reuses the attachment ID from the source project.
        report = glossary('suggest-captions','--attachment','captions')
        expected = {
            'srt-1':'BIP SHRINCS and BIP SHRINCS.',
            'srt-2':'BIP SHRINCS and BIP SHRINCS.',
            'srt-3':'BIP SHRINCS and BIP SHRINCS.',
            'srt-4':'BIP SHRINCS and BIP SHRINCS.',
            'srt-5':'SHRINCS, SHRINCS, ECDSA and ECDSA.',
            'srt-6':'SHA-256, SHA-256 and Blockstream Research.',
            'srt-7':'Blockstream Research, SLH-DSA, SLH-DSA and SLH-DSA.',
            'srt-10':'SHRINCS the diagram.',
            'srt-11':'À Zürich, use (ECDSA).',
        }
        assert report['dry_run'] and report['expected_revision'] == doc['revision']
        assert report['sha256'] == hashlib.sha256(original_glossary_source).hexdigest()
        assert {suggestion['cue']['id']:suggestion['after'] for suggestion in report['suggestions']} == expected
        for suggestion in report['suggestions']:
            assert suggestion['before'] == suggestion['cue']['text']
            assert suggestion['operation']['text'] == suggestion['after']
            assert suggestion['operation']['sha256'] == report['sha256']
        assert glossary_project.read_bytes() == original_glossary and glossary_source.read_bytes() == original_glossary_source
        assert set(root.iterdir()) == files_before
        glossary('suggest-captions','--attachment','unknown',error='/attachment')
        passed('caption-glossary-longest-phrases-case-boundaries-and-read-only-suggestions')

        selected = [s['operation'] for s in report['suggestions'] if s['cue']['id'] != 'srt-10']
        caption_patch.write_text(json.dumps({'format':'freej-edit-patch','version':1,
                                              'expected_revision':report['expected_revision'],'operations':selected}))
        draft = glossary('patch','--patch',str(caption_patch),'--dry-run')
        assert draft['dry_run'] and not draft['applied'] and set(root.iterdir()) == files_before
        assert glossary_project.read_bytes() == original_glossary and glossary_source.read_bytes() == original_glossary_source
        applied = glossary('patch','--patch',str(caption_patch))
        assert applied['applied'] and applied['project'] == draft['project']
        assert applied['revision'] == report['expected_revision']+1
        pending, = glossary('suggest-captions','--attachment','captions')['suggestions']
        assert pending['cue']['id'] == 'srt-10' and pending['before'] == 'Shrink the diagram.'
        assert glossary_source.read_bytes() == original_glossary_source
        passed('caption-glossary-accepted-fixture-terms-stay-correct-on-second-pass')

        for variants in [[], ['first\nword'], ['first_word'], ['a b c d e f g h i'], ['a'*81]]:
            invalid = dict(glossary_doc,caption_glossary=[{'replacement':'Term','variants':variants}])
            glossary_project.write_text(json.dumps(invalid))
            field = '/caption_glossary/0/variants' + ('/0' if variants else '')
            glossary('validate',error=field)
        conflicting = [{'replacement':'One','variants':['a-b']},{'replacement':'Two','variants':['A B']}]
        glossary_project.write_text(json.dumps(dict(glossary_doc,caption_glossary=conflicting)))
        glossary('validate',error='/caption_glossary/1/variants/0')
        passed('caption-glossary-rejects-unbounded-and-conflicting-phrases')
        doc = saved

        # Clipping must discard the extrema of glyphs that disappear entirely.
        black = root/'black.rgb'
        black.write_bytes(bytes(96*96*3))
        movie = root/'black.mov'
        run([ffmpeg,'-v','error','-y','-f','rawvideo','-pixel_format','rgb24','-video_size','96x96',
             '-framerate','25','-i',black,'-c:v','rawvideo','-threads','1',movie])
        doc['assets'][0]['path'] = movie.name
        doc['clips'][0]['range']['end'] = 1
        title = doc['titles'][0]
        title.update(begin=q(F(0)),end=q(F(1,25)),size=32,wrap_width=400,align='left',padding=0,
                     foreground='#ffffffff',background='#00000000',outline={'width':0,'color':'#00000000'},
                     safe={'left':0,'top':0,'right':0,'bottom':0})
        for name,content,height,y in [('clipped-away-line','A\nMMMMMM',96,0),
                                      ('concealed-lines-with-visible-empty-gap','A\n\nMMMMMM',32,-40)]:
            doc['canvas'] = {'width':96,'height':height}
            title['text'] = content
            title['transform'] = {'x':-30,'y':y,'scale':q(F(1)),'rotation':0}
            pgm = run([oracle,root/'font.ttf','32',content,'400','0']).stdout
            _,geometry,_,alpha = pgm.split(b'\n',3)
            rw,rh = map(int,geometry.split())
            expected = bytearray(96*height*3)
            occupied = []
            for sy in range(rh):
                for sx in range(rw):
                    a = alpha[sy*rw+sx]
                    dx,dy = sx-30,sy+y
                    if a and 0<=dx<96 and 0<=dy<height:
                        offset = (dy*96+dx)*3
                        expected[offset:offset+3] = bytes([a])*3
                        occupied.append((dx,dy))
            bounds = None
            if occupied:
                xs,ys = zip(*occupied)
                bounds = {'x':min(xs),'y':min(ys),'width':max(xs)-min(xs)+1,'height':max(ys)-min(ys)+1}
            assert bounds == ({'x':1,'y':45,'width':95,'height':23} if name=='clipped-away-line' else None)
            info = call('validate')['resolved']['titles'][0]
            assert info['painted_bounds'] == bounds, (name,info,bounds)
            assert info['unclipped_painted_bounds'] is not None
            assert 'left' in info['clipped_edges']
            if bounds is None:
                assert 'top' in info['clipped_edges'] and 'bottom' in info['clipped_edges']
            call('render','-o',output)
            decoded = run([ffmpeg,'-v','error','-i',output,'-pix_fmt','rgb24','-f','rawvideo','-']).stdout
            assert decoded == expected, name
            assert call('explain','--frame',0)['titles'][0]['painted_bounds'] == bounds
            (evidence/(name+'.ppm')).write_bytes(f'P6\n96 {height}\n255\n'.encode()+decoded)
            (evidence/(name+'.json')).write_text(json.dumps(info,indent=2))
            passed(name+'-visible-alpha-bounds-and-all-export-pixels')

        # A regular font replacement at the open boundary cannot change pinned pixels.
        mono=Path(__file__).parent/'fonts/DejaVuSansMono.ttf'
        mono_digest=hashlib.sha256(mono.read_bytes()).hexdigest()
        assert mono_digest=='54bf827eb99404e8f430c330ad30f063334f637eba0109b6a18d4f566a8e9dd8'
        target,incoming,marker=root/'snapshot.ttf',root/'incoming.ttf',root/'replacement.marker'
        shutil.copyfile(font,target);shutil.copyfile(mono,incoming)
        title.update(text='iiiiWWmm',font={'path':target.name,'sha256':digest},wrap_width=180,
                     transform={'x':0,'y':0,'scale':q(F(1)),'rotation':0})
        doc['canvas']={'width':192,'height':96}
        descriptor=call('validate')['resolved']['titles'][0]
        assert descriptor['font']['sha256']==digest
        call('render','-o',output)
        baseline=run([ffmpeg,'-v','error','-i',output,'-pix_fmt','rgb24','-f','rawvideo','-']).stdout
        primary_pgm=run([oracle,font,'32',title['text'],'180','0']).stdout
        other_pgm=run([oracle,mono,'32',title['text'],'180','0']).stdout
        assert primary_pgm!=other_pgm and any(baseline)
        mutation_env=dict(env,FREEJ_TEST_FONT_PATH=str(target),FREEJ_TEST_FONT_REPLACEMENT=str(incoming),
                          FREEJ_TEST_FONT_MARKER=str(marker))
        if replacement_method=='preload':
            mutation_env['LD_PRELOAD']=str(replacement_helper)
            args=[cli,'edit','render',project,'-o',output,'--json']
        else:
            assert replacement_method=='inprocess'
            args=[replacement_helper,project,output]
        result=subprocess.run(list(map(str,args)),capture_output=True,env=mutation_env,timeout=60)
        assert result.returncode==0 and json.loads(result.stdout)['ok'],(result.stdout,result.stderr)
        assert target.is_file() and hashlib.sha256(target.read_bytes()).hexdigest()==mono_digest and not incoming.exists()
        assert marker.is_file(), 'replacement must occur synchronously after digest read'
        mutated=run([ffmpeg,'-v','error','-i',output,'-pix_fmt','rgb24','-f','rawvideo','-']).stdout
        assert mutated==baseline, 'verified descriptor bytes and rendered font diverged after path replacement'
        assert marker.read_text()=='renamed before TTF_OpenFontIO\n'
        call('validate',error='font_digest_mismatch')
        (evidence/'font-snapshot.ppm').write_bytes(b'P6\n192 96\n255\n'+mutated)
        (evidence/'font-snapshot.json').write_text(json.dumps({'pinned_sha256':digest,'actual_path_sha256':mono_digest,
            'descriptor':descriptor,'marker':marker.read_text(),'rgb_sha256':hashlib.sha256(mutated).hexdigest()},indent=2))
        passed('digest-verified-font-bytes-survive-atomic-path-replacement')
    print(f'{count} text contract cases passed; stills: {evidence}')


if __name__ == '__main__': main()
