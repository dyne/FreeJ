"""Regenerate the original CC0 color cards (maintainer tools: Python and FFmpeg)."""
from pathlib import Path
import copy
import json
import struct
import subprocess
import zlib

root = Path(__file__).resolve().parent
def png(name, pixels):
    def chunk(kind, data):
        return struct.pack('>I', len(data)) + kind + data + struct.pack('>I', zlib.crc32(kind + data))
    rows = b''.join(b'\0' + pixels[y*128:(y+1)*128] for y in range(16))
    (root/name).write_bytes(b'\x89PNG\r\n\x1a\n' + chunk(b'IHDR', struct.pack('>IIBBBBB',32,16,8,6,0,0,0)) + chunk(b'IDAT',zlib.compress(rows)) + chunk(b'IEND',b''))

for name, color in [('A',(192,32,16)), ('B',(16,64,224))]:
    png(name+'.png',bytes((*color,255))*512)
    subprocess.run(['ffmpeg','-y','-v','error','-f','rawvideo','-pixel_format','rgb24',
                    '-video_size','32x16','-framerate','25','-i','pipe:0',
                    '-c:v','rawvideo','-threads','1',str(root/(name+'.mov'))],
                   input=bytes(color)*512*30,check=True)
png('foreground.png',b''.join(bytes((230,40,90,255) if 8<=x<24 and 4<=y<12 else (0,0,0,0)) for y in range(16) for x in range(32)))

q = lambda n: dict(num=n,den=25)
project = dict(format='freej-edit',version=2,id='two-shot-wipe',revision=1,
    assets=[dict(id=n,path=n+'.mov') for n in ('A','B')],
    tracks=[dict(id='video',kind='video')],
    clips=[dict(id=n,asset=a,track='video',stream=0,at=q(at),
                range=dict(unit='frames',start=5,end=20),fade_in=q(0),fade_out=q(0),
                transform=dict(fit='fill',rotation=0,crop=None)) for n,a,at in [('shot-a','A',0),('shot-b','B',15)]],
    canvas=dict(width=32,height=16),cadence=dict(num=25,den=1),audio=dict(sample_rate=48000,channels=1),
    transitions=[dict(id='wipe',outgoing='shot-a',incoming='shot-b',inputs=['shot-a','shot-b'],
        plugin='builtin:sleid0r_wipe-left',parameters={},progress=dict(parameter='p1',**{'from':0,'to':1}),
        overlap=q(5),easing='linear')])
effect=dict(id='invert-a',plugin='builtin:invert0r',bypass=False,parameters={})
before=copy.deepcopy(project); before['clips'][0]['effects']=[effect]
after=copy.deepcopy(project); after['tracks'][0]['effects']=[dict(effect,id='invert-finished')]
unknown=copy.deepcopy(project); unknown['transitions'][0]['plugin']='builtin:no-such-plugin'
for name,value in [('join',project),('filter-a',before),('filter-output',after),('unknown-plugin',unknown)]:
    (root/(name+'.json')).write_text(json.dumps(value,indent=2)+'\n')
