"""CC0 moving-bar FFV1 media; regenerate with Python 3 and FFmpeg."""
from pathlib import Path
import subprocess
import sys

output = Path(sys.argv[1])
frames = bytearray()
for frame in range(50):
    for y in range(96):
        for x in range(128):
            bar = (x - frame * 3) % 128 < 18
            frames.extend((40, 112, 144) if bar else (24, 48, 72))
subprocess.run(['ffmpeg', '-v', 'error', '-f', 'rawvideo', '-pix_fmt', 'rgb24',
    '-s', '128x96', '-r', '25', '-i', 'pipe:0', '-c:v', 'ffv1', '-pix_fmt', 'bgr0',
    '-map_metadata', '-1', '-fflags', '+bitexact', '-flags:v', '+bitexact', '-y', str(output)],
    input=frames, check=True)
