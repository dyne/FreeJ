#!/usr/bin/env python3
"""Reproduce the installed demo assets. Requires FFmpeg, pycairo and Flite SLT."""
from array import array
import ctypes
import math
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import wave

import cairo


FPS, RATE, WIDTH, HEIGHT = 25, 48000, 640, 360
LINES = (
    (0.12, "I collect sounds before sunrise."),
    (3.08, "The river sets the rhythm."),
    (5.76, "Every ripple leaves a little room."),
)


def ffmpeg(*args):
    subprocess.run(["ffmpeg", "-nostdin", "-v", "error", "-y", *map(str, args)], check=True)


def put_wave(path, samples):
    with wave.open(str(path), "wb") as stream:
        stream.setparams((1, 2, RATE, 0, "NONE", "not compressed"))
        if sys.byteorder != "little":
            samples.byteswap()
        stream.writeframes(samples.tobytes())


def audio(scratch, out):
    flite = ctypes.CDLL("libflite.so.1", mode=ctypes.RTLD_GLOBAL)
    voice = ctypes.CDLL("libflite_cmu_us_slt.so.1")
    voice.register_cmu_us_slt.argtypes = [ctypes.c_char_p]
    voice.register_cmu_us_slt.restype = ctypes.c_void_p
    flite.flite_init()
    speaker = voice.register_cmu_us_slt(None)
    flite.flite_text_to_speech.argtypes = [ctypes.c_char_p, ctypes.c_void_p, ctypes.c_char_p]
    flite.flite_text_to_speech.restype = ctypes.c_float
    track = array("h", [0]) * (13*RATE)
    for i, (start, words) in enumerate(LINES):
        phonemes = scratch / f"speech-{i}.wav"
        flite.flite_text_to_speech(words.encode(), speaker, os.fsencode(phonemes))
        raw = scratch / f"pcm-{i}.raw"
        ffmpeg("-i", phonemes, "-ar", RATE, "-f", "s16le", raw)
        samples = array("h")
        samples.frombytes(raw.read_bytes())
        if sys.byteorder != "little":
            samples.byteswap()
        peak = max(map(abs, samples))
        begin = round(start*RATE)
        print(f"{start:.2f} {start+len(samples)/RATE:.3f} {words}")
        for n, value in enumerate(samples):
            track[begin+n] = round(value*22000/peak)
    put_wave(scratch / "dialogue.wav", track)
    bed = array("h")
    pulses = (0.36, 0.96, 1.56, 2.16, 2.89, 3.49, 4.09)
    for n in range(9*RATE):
        t = n/RATE
        edge = min(1, t/0.18, (9-t)/0.28)
        chord = (0.021*math.sin(2*math.pi*523.25*t) + 0.015*math.sin(2*math.pi*659.25*t)
                 + 0.010*math.sin(2*math.pi*783.99*t))
        bass = sum(0.13*math.sin(math.pi*(t-start)/0.41)**2*math.sin(2*math.pi*98*(t-start))
                   for start in pulses if 0 <= t-start < 0.41)
        bed.append(round(32767*edge*(chord+bass)))
    put_wave(out / "river-bed.wav", bed)


def picture(index, surface):
    ctx = cairo.Context(surface)
    t = index/FPS

    def color(value):
        rgb = tuple(int(value[i:i+2],16)/255 for i in (0,2,4))
        ctx.set_source_rgb(*rgb)

    def rectangle(x, y, w, h, ink):
        color(ink)
        ctx.rectangle(x,y,w,h)
        ctx.fill()

    def ellipse(x, y, w, h, ink):
        ctx.save()
        ctx.translate(x,y)
        ctx.scale(w,h)
        color(ink)
        ctx.arc(0,0,1,0,2*math.pi)
        ctx.fill()
        ctx.restore()

    def text(x, y, label, size, ink):
        ctx.select_font_face("DejaVu Sans Mono")
        ctx.set_font_size(size)
        color(ink)
        ctx.move_to(x,y)
        ctx.show_text(label)

    if index<9*FPS:
        rectangle(0,0,WIDTH,HEIGHT,"142936")
        rectangle(350,0,290,360,"1e3b46")
        rectangle(443,31,126,207,"254f58")
        ellipse(512,108,31,31,"d5a467")
        for n in range(7):
            rectangle(443,132+n*11,126,1,"477472")
        ellipse(384,382,124,111,"ad593c")
        ellipse(385,167,71,81,"27363d")
        ellipse(390,182,54,66,"aa6248")
        ellipse(399,178,42,63,"cc8864")
        ellipse(387,157,49,26,"27363d")
        ellipse(378,184,3,3,"142936")
        ellipse(415,184,3,3,"142936")
        mouth = 1.5+3*(math.sin(17*t)**2) if any(start<t<end for start,end in ((.12,2.2),(3.08,4.9),(5.76,8.35))) else 1.5
        ellipse(397,216,10,mouth,"78383b")
        rectangle(162,248,112,3,"e4b979")
        ellipse(275,245,16,7,"314047")
        text(38,54,"FIELD RECORDINGS",15,"abc8c0")
    else:
        rectangle(0,0,WIDTH,HEIGHT,"223746")
        ellipse(483,77,43,43,"e5b778")
        for n,ink in enumerate(("35565b","3b6668","56827c","73a494","95b29c")):
            color(ink)
            ctx.move_to(0,HEIGHT)
            for x in range(0,WIDTH+1,8):
                ctx.line_to(x,145+n*27+13*math.sin(x/61+t*0.8+n)+5*math.sin(x/34+t))
            ctx.line_to(WIDTH,HEIGHT)
            ctx.close_path()
            ctx.fill()
        text(38,54,"RIVER AT DAWN",15,"abc8c0")


def main():
    out = Path(sys.argv[1]).resolve()
    out.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(prefix="freej-assets-") as directory:
        scratch = Path(directory)
        audio(scratch,out)
        surface = cairo.ImageSurface(cairo.FORMAT_ARGB32,WIDTH,HEIGHT)
        for index in range(FPS*13):
            picture(index,surface)
            surface.write_to_png(str(scratch / f"frame-{index:04}.png"))
        ffmpeg("-framerate",FPS,"-i",scratch/"frame-%04d.png","-i",scratch/"dialogue.wav",
               "-c:v","libx264","-pix_fmt","yuv420p","-g",1,"-crf",15,
               "-vf","scale=out_color_matrix=bt709,setparams=range=limited:color_primaries=bt709:color_trc=bt709:colorspace=bt709",
               "-color_range","tv","-colorspace","bt709","-color_primaries","bt709","-color_trc","bt709",
               "-c:a","pcm_s16le","-movflags","+write_colr",out/"interview.mov")


if __name__ == "__main__":
    main()
