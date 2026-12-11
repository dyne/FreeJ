#!/usr/bin/env python3
"""Compare recorded beat controls at the same transport time in native entry points."""
from array import array
import bisect
import copy
from fractions import Fraction as F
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

sys.dont_write_bytecode = True
from test_beat_index import clip, q
from test_probe import run

WIDTH, HEIGHT, RATE, SECONDS = 192, 96, 48000, 11


def yaml_lines(value, depth=0):
    # Use block YAML so this test takes the same parser path as a saved edit.
    for key, child in (value.items() if isinstance(value, dict) else enumerate(value)):
        prefix = " "*depth + (key+":" if isinstance(value, dict) else "-")
        if isinstance(child, (list, dict)) and child:
            yield prefix
            yield from yaml_lines(child, depth+2)
        else:
            yield prefix+" "+json.dumps(child)


class Fixture:
    def __init__(self, cli, root):
        self.cli, self.root, self.path = cli, root, root/"show.yaml"
        self.env = dict(os.environ, HOME=str(root), PATH="/no-runtime-tools", SDL_VIDEO_DRIVER="dummy",
                        PIPEWIRE_REMOTE="no-beat-capture")
        config = (cli.parent.parent/"CMakeCache.txt").read_text().splitlines()
        if "FREEJ_NATIVE_PROFILE:STRING=compatibility" in config:
            sdl = next(line.split("=",1)[1] for line in config if line.startswith("pkgcfg_lib_SDL_SDL3:FILEPATH="))
            plugins = root/".freej/plugins"
            plugins.mkdir(parents=True)
            shutil.copyfile(Path(sdl).parents[3]/"effects/modules/brightness.so", plugins/"brightness.so")
        catalog = self.command("capabilities")
        plugin = next(e["id"] for e in catalog["effects"] if e["display_name"].lower()=="brightness")
        # A constant picture makes every size and luma difference attributable
        # to a control. Audio is identical through every frame and seek test.
        run(["ffmpeg","-v","error","-f","rawvideo","-pixel_format","rgb24","-video_size","32x16",
                        "-framerate","1","-i","-","-c:v","ffv1","-threads","1","-pix_fmt","bgr0",root/"plate.mkv"],
                       input=bytes([96,72,48])*(32*16*SECONDS))
        self.pcm = bytearray(RATE*SECONDS*2)
        pulse = struct.pack("<hhhh",30000,-22500,15000,-7500)
        for i in range(16):
            first = (round(137/44100*RATE)+i*RATE//2)*2
            self.pcm[first:first+len(pulse)] = pulse
        with wave.open(str(root/"song.wav"),"wb") as w:
            w.setparams((1,2,RATE,0,"NONE","not compressed"))
            w.writeframes(self.pcm)

        picture = clip("plate","footage","picture",0,SECONDS,0)
        picture["transform"] = {"fit":"fit","rotation":0,"crop":None}
        self.doc = {"format":"freej-edit","version":2,"id":"beat-show","revision":1,
                    "assets":[{"id":"footage","path":"plate.mkv"},{"id":"sound","path":"song.wav"}],
                    "tracks":[{"id":"picture","kind":"video"},{"id":"music","kind":"audio"}],
                    "clips":[picture,clip("song","sound","music",0,SECONDS,0)],
                    "canvas":{"width":WIDTH,"height":HEIGHT},"cadence":q(24),"audio":{"sample_rate":RATE,"channels":1},
                    "effects":[{"id":"grade","plugin":plugin,"bypass":False,"parameters":{}}],
                    "analysis_cache":"cache"}
        self.save()
        config = root/"settings.json"
        config.write_text('{"detector":"btrack-v1"}')
        report = self.command("analyze", self.path, "--tap","pre:music","--settings",config)
        self.events = report["beat"]["events"]
        assert len(self.events)>8
        self.times = [F(e["sample"],RATE) for e in self.events]
        mappings=[]
        for name, kind, id_, parameter, gain, bias in [
            ("beat_pulse","clip","plate","scale",.5,.5), ("beat_phase","effect","grade","p1",.4,.4),
            ("beat_bpm","clip","plate","y",.025,0)]:
            mappings.append({"id":name.replace("_","-"),"tap":"pre:music","feature":name,
                             "analysis":{"detector":"btrack-v1"},"target":{"kind":kind,"id":id_,"parameter":parameter},
                             "gain":gain,"bias":bias,"min":bias,"max":4 if parameter=="y" else 1,
                             "attack":q(0),"release":q(0)})
        self.doc["audio_reactions"] = mappings
        self.counter = 0
        self.save()

    def save(self):
        self.path.write_text("\n".join(yaml_lines(self.doc))+"\n")

    def command(self, *args, error=False):
        result = subprocess.run([self.cli,"edit",*map(str,args),"--json"],env=self.env,capture_output=True,timeout=60)
        assert result.returncode==(2 if error else 0), (result.stdout[-1800:],result.stderr[-1800:])
        return json.loads(result.stdout)

    def raw(self, t, pulse=F(1,10)):
        i = bisect.bisect_right(self.times,t)-1
        if i<0: return (0,0,0)
        prev = self.times[i]
        bpm = self.events[i]["bpm"]
        period = F(round(60*RATE/bpm),RATE)
        joined = i+1<len(self.times) and self.times[i+1]-prev<=period*F(3,2)
        return (int(t-prev<pulse), float((t-prev)/(self.times[i+1]-prev)) if joined else 0,
                bpm if joined or t<prev+period else 0)

    def frame(self, t):
        self.counter+=1
        output=self.root/f"fraction-{self.counter}.rgba"
        meta=self.command("frame",self.path,"--time",f"{t.numerator}/{t.denominator}",
                          "--alpha","straight","-o",output)
        assert meta["time"]==q(t)
        return output.read_bytes()

    def render(self):
        self.counter+=1
        path=self.root/f"render-{self.counter}.mkv"
        self.command("render",self.path,"-o",path)
        def decode(*params):
            return run(["ffmpeg","-v","error","-i",path,*params,"-"]).stdout
        audio=decode("-map","0:a","-f","s16le")
        assert audio==self.pcm
        return decode("-map","0:v","-pix_fmt","rgb24","-f","rawvideo")


def offline(f):
    report=f.command("validate",f.path)["resolved"]["audio_reactions"]
    assert {r["event_count"] for r in report}=={len(f.times)}
    assert len({r["analysis_key"] for r in report})==1 and len(list((f.root/"cache").glob("*.json")))==1
    assert all("curve" not in r for r in report)
    picture=f.render()
    scale=WIDTH*HEIGHT*3
    for frame in [0,121,120,119,124,170,260,120]:
        t=F(frame,24); why=f.command("explain",f.path,"--frame",frame)
        expected=f.raw(t); points=[r["point"] for r in why["audio_reactions"]]
        for point,raw in zip(points,expected):
            assert point["time"]==q(t) and abs(point["raw"]-raw)<1e-10
        assert why["video"][0]["controls"]["scale"]==.5+.5*expected[0]
        assert abs(why["video"][0]["controls"]["y"]-.025*expected[2])<1e-10
        assert abs(why["effects"][0]["parameters"]["p1"]-(.4+.4*expected[1]))<.01
        rgba=f.frame(t)
        rendered=picture[frame*scale:(frame+1)*scale]
        visible=[i for i in range(WIDTH*HEIGHT) if rgba[4*i+3]==255]
        assert visible and all(rgba[4*i:4*i+3]==rendered[3*i:3*i+3] for i in visible)
    print("PASS native YAML clip scale, phase-driven filter and tempo control, decoded picture and exact soundtrack")

    beat=next(t for t in f.times if 3<t<7 and t*24!=int(t*24) and F(math.ceil(t*24),24)-t>F(1,1000))
    scale_map,phase_map,_=f.doc["audio_reactions"]
    scale_map["pulse_duration"]=q(F(1,1000))
    f.save()
    times=[F(int(beat*24),24),beat,beat+F(1,2000),beat+F(1,1000),F(math.ceil(beat*24),24)]
    images=[f.frame(t) for t in times]
    # The left edge is outside the resting half-sized plate and inside the pulse.
    def edge(pixels):return pixels[(HEIGHT//2*WIDTH+WIDTH//8)*4+3]
    assert [edge(x) for x in images]==[0,255,255,0,0]
    shared24=f.command("explain",f.path,"--frame",122)["audio_reactions"]
    f.doc["cadence"]=q(60);f.save()
    assert [f.frame(t) for t in times]==images
    shared60=f.command("explain",f.path,"--frame",305)["audio_reactions"]
    assert [r["point"] for r in shared24]==[r["point"] for r in shared60]
    print("PASS exact fractional pulse boundaries and missed 1 ms frame-grid pulse, identical RGBA at 24/60 fps")

    # Independent first-order step response at the first event, then release.
    f.doc["cadence"]=q(24)
    scale_map.update(pulse_duration=q(F(1,5)),attack=q(F(1,10)),release=q(F(1,4)))
    phase_map.update(attack=q(F(1,20)),release=q(F(1,10)))
    f.save()
    first=f.times[0]
    width=f.times[1]-first
    for frame in [math.ceil((first+F(1,4))*24),math.ceil((first+F(1,12))*24)]:
        elapsed=float(F(frame,24)-first)
        why=f.command("explain",f.path,"--frame",frame)
        value=why["audio_reactions"][0]["point"]["value"]
        peak=1-.5*math.exp(-min(elapsed,.2)/.1)
        expected=peak if elapsed<=.2 else .5+(peak-.5)*math.exp(-(elapsed-.2)/.25)
        assert abs(value-expected)<1e-10
        expected=.4+.4/float(width)*(elapsed-.05*(1-math.exp(-elapsed/.05)))
        assert abs(why["audio_reactions"][1]["point"]["value"]-expected)<1e-10
    # Clamp the rising ramp and cross it after a wrap. A fine-step numerical
    # integration is independent of the piecewise analytic implementation.
    phase_map.update(gain=1.5,bias=.35,min=.35,max=.85)
    f.save()
    frame=math.ceil((f.times[2]+F(1,8))*24)
    end=float(F(frame,24))
    step=.00001
    times=list(map(float,f.times))
    value=.35
    for n in range(math.ceil(end/step)):
        t=min(end,(n+.5)*step)
        i=bisect.bisect_right(times,t)-1
        raw=(t-times[i])/(times[i+1]-times[i]) if i>=0 else 0
        target=min(.85,.35+1.5*raw)
        dt=min(step,end-n*step)
        value+=(target-value)*(-math.expm1(-dt/(.05 if target>value else .1)))
    observed=f.command("explain",f.path,"--frame",frame)["audio_reactions"][1]["point"]["value"]
    assert abs(observed-value)<.00015,(observed,value)
    print("PASS independent continuous step, release and phase ramp envelopes after backward seek")
    original=copy.deepcopy(f.doc)
    for kind in ("duplicate","explicit","bounds","wrong-feature","detector"):
        f.doc=copy.deepcopy(original)
        if kind=="duplicate":
            duplicate=copy.deepcopy(f.doc["audio_reactions"][0]);duplicate["id"]="again"
            f.doc["audio_reactions"].append(duplicate)
        elif kind=="explicit":
            f.doc["clips"][0]["transform"]["controls"]={"scale":{"value":1,"interpolation":"hold","keys":[]}}
        elif kind=="bounds": f.doc["audio_reactions"][0]["pulse_duration"]=q(2)
        elif kind=="wrong-feature": f.doc["audio_reactions"][1]["pulse_duration"]=q(F(1,8))
        else: f.doc["audio_reactions"][0]["analysis"]={}
        f.save()
        assert f.command("validate",f.path,error=True)["error"]["code"]=="invalid_request"
    print("PASS duplicate and explicit target conflicts, feature, duration and detector validation")


def play(f):
    from test_play import await_title, capture_window, key, owned, playback_environment, x11, xlib
    assert f.raw(F(3))[0]==1 and f.raw(F(0))[0]==0
    reference=f.render()
    scale=WIDTH*HEIGHT*3
    device=f.root/"device.raw"
    with x11(f.root,os.environ.copy()) as name:
        display=xlib["Display"](name)
        try:
            env=playback_environment(name,device)
            env.update(HOME=str(f.root),PATH="/no-runtime-tools",PIPEWIRE_REMOTE="no-beat-capture")
            with owned([f.cli,"edit","play",f.path,"--start","00:00:02","--pause-at","00:00:03"],f.root,env,"play") as p:
                window=await_title(display,p,"Sequence 00:00:03.000","Paused")
                def compare(frame,tag):
                    pixels,w,h=capture_window(display,window,f.root/(tag+".png"))
                    assert (w,h)==(WIDTH,HEIGHT+40)
                    assert pixels[:scale]==reference[frame*scale:(frame+1)*scale], (frame,tag)
                compare(72,"played")
                key(display,window,0xff53);await_title(display,p,"Sequence 00:00:03.041","Paused")
                compare(73,"forward")
                key(display,window,0xff51);await_title(display,p,"Sequence 00:00:00.000","Paused")
                compare(0,"backward")
                for tick in range(1,73):
                    key(display,window,0xff53)
                    stamp=f"Sequence 00:00:{tick//24:02d}.{tick*1000//24%1000:03d}"
                    await_title(display,p,stamp,"Paused")
                compare(72,"repeated")
                key(display,window,ord("q"));assert p.wait(timeout=10)==0
        finally:
            display.x.XCloseDisplay(display.ptr)
    # SDL's disk device is stereo float. Require a recorded click on both channels.
    captured=array("f",device.read_bytes())
    mono=array("f",[v/32768 for v in (30000,-22500,15000,-7500)])
    assert captured[::2]==captured[1::2] and mono.tobytes() in captured[::2].tobytes()
    print("PASS real SDL playback through accent, backward/forward seeks and repeat, decoded-render pixel parity, disk-device PCM")


def main():
    cli=Path(sys.argv[1]).resolve()
    work=os.environ.get("FREEJ_BEAT_EVIDENCE")
    if work:
        root=Path(work)/("play" if "--play" in sys.argv else "offline")
        root.mkdir(parents=True)
        f=Fixture(cli,root)
        (play if "--play" in sys.argv else offline)(f)
    else:
        with tempfile.TemporaryDirectory() as work:
            f=Fixture(cli,Path(work))
            (play if "--play" in sys.argv else offline)(f)


if __name__=="__main__":
    main()
