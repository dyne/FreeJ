"""Check the fade over the completed keynote raster in the inspector and live player."""
import argparse
import copy
import hashlib
from fractions import Fraction
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile

sys.dont_write_bytecode = True
from keynote_fixture import create, finish_keynote
from test_play import await_title, capture_window, key, playback_environment, run, x11, xlib

FRAMES = (45052, 45058, 45064)
WEIGHTS = (Fraction(1), Fraction(14, 25), Fraction(2, 25))


def table(weight):
    return bytes((v * weight.numerator + weight.denominator // 2) // weight.denominator for v in range(256))


def inspect(cli, project, frame, output):
    result = subprocess.run([cli, "edit", "swatch", project, "--frame", str(frame), "-o", output, "--json"],
                            check=True, capture_output=True, timeout=30)
    report = json.loads(result.stdout)
    picture = run(["ffmpeg","-v","error","-i",output / "after.bmp","-pix_fmt","rgb24","-f","rawvideo","-"]).stdout
    return picture, report


def capture(cli, project, work, display, name):
    command = [cli, "edit", "play", project, "--start","00:30:02","--pause-at","00:30:02","--layout","Landscape"]
    env = playback_environment(name, os.devnull)
    env["PATH"] = "/no-runtime-tools"
    images = {}
    with (work / f"{project.stem}-play.log").open("wb") as stream, subprocess.Popen(
            command, cwd=work, env=env, stdout=stream, stderr=subprocess.STDOUT) as player:
        try:
            window = await_title(display, player, "Landscape | Sequence 00:30:02.000", "Paused")
            layout = "Landscape"
            for step in range(1,15):
                key(display, window, 0xff53)  # Paused Right seeks to the next sequence tick.
                label = f"Sequence 00:30:02.{step*40:03d}"
                await_title(display, player, f"{layout} | {label}", "Paused")
                frame = 45050+step
                if frame not in FRAMES:
                    continue
                for switch in (False, True):
                    if switch:
                        key(display, window, ord("l"))
                        layout = "Portrait" if layout=="Landscape" else "Landscape"
                        await_title(display, player, f"{layout} | {label}", "Paused")
                    rgb,width,height = capture_window(display,window,work / f"{project.stem}-{frame}-{layout}.png")
                    images[frame,layout] = (bytes(rgb[:width*(height-72)*3]),width,height-72)
            key(display, window, ord("q"))
            assert player.wait(timeout=5) == 0
        finally:
            if player.poll() is None:
                player.kill()
    return images


def matching_pixels(original, window, layout):
    # Compare visible swatch and X11 pixels at the same image locations. The two
    # previews rescale independently, so use solid marks within each layer.
    rgb,w,h = window
    sw,sh = (144,256) if layout=="Portrait" else (256,144)
    scale=min(w/sw,h/sh)
    regions = {"slide": (84,162,200)} if layout=="Portrait" else {"slide": (20,120,200)}
    if layout=="Portrait":
        regions.update(artwork=(72,75,170),caption=(193,237,235))
    result={}
    for layer,(top,bottom,threshold) in regions.items():
        for y in range(top,bottom):
            for x in range(sw):
                i=3*(y*sw+x)
                color=original[i:i+3]
                if (min(color) if layer=="caption" else max(color))<threshold:
                    continue
                wx=int((w-sw*scale)/2+(x+.5)*scale)
                wy=int((h-sh*scale)/2+(y+.5)*scale)
                # Half-pixel rounding of the independent raster sizes can put a
                # one-pixel artwork rule on either neighboring preview row.
                for py in range(max(0,wy-1),min(h,wy+2)):
                    j=3*(py*w+wx)
                    if max(abs(a-b) for a,b in zip(color,rgb[j:j+3]))<=2:
                        result[layer]={"swatch":[x,y],"window":[wx,py],"rgb":list(color)}
                        break
                if layer in result:
                    break
            if layer in result:
                break
        assert layer in result,(layout,layer)
    return result


def check_mixers(cli, work):
    """Independent patterned, directional oracle for the actual shipped mixer."""
    from test_probe import run as tool
    def call(command, project=None, *args, error=False):
        argv=[cli,"edit",command]
        if project is not None: argv.append(project)
        result=subprocess.run([str(x) for x in [*argv,*args,"--json"]],capture_output=True,timeout=60)
        value=json.loads(result.stdout)
        assert (result.returncode != 0)==error,(argv,value,result.stderr)
        return value
    capabilities=call("capabilities")
    if not any(e["id"]=="builtin:sleid0r_wipe-left" for e in capabilities["effects"]):
        print("SKIP shipped mixer oracle: this provider has no builtin:sleid0r_wipe-left",flush=True)
        return False
    root=work/"mixers";root.mkdir()
    width,height=32,16
    def shot(which,n):
        return b"".join(bytes((160+n*2+x,20+y,30+x)) if which==0 else bytes((10+x,30+y,150+n*2+x))
                        for y in range(height) for x in range(width))
    def q(t):
        t=Fraction(t);return dict(num=t.numerator,den=t.denominator)
    def control(value):return dict(value=value,interpolation="hold",keys=[])
    def wipe(a,b,progress):
        # Source-independent pixel oracle: wipe-left reveals input 2 from the
        # right. Its two-pixel soft edge is k=[0,2] on a denominator of four.
        off=int(34*progress+0.5)-2;bw=2;dbw=0
        if off<0:bw+=off;off=0
        elif width<off+bw:bw=width-off;dbw=2-bw
        out=bytearray()
        for y in range(height):
            for x in range(width):
                i=(y*width+x)*3
                if x<width-off-bw:out.extend(a[i:i+3])
                elif x>=width-off:out.extend(b[i:i+3])
                else:
                    k=(0,2)[x-(width-off-bw)+dbw]
                    out.extend((a[i+c]*(4-k)+b[i+c]*k+2)//4 for c in range(3))
        return bytes(out)
    observations=[]
    for cadence in (Fraction(25),Fraction(30000,1001)):
        tick=1/cadence;tag=str(cadence.numerator)
        for which in range(2):
            raw=root/f"{tag}-{which}.rgb";raw.write_bytes(b"".join(shot(which,n) for n in range(24)))
            tool(["ffmpeg","-v","error","-f","rawvideo","-pixel_format","rgb24","-video_size","32x16",
                  "-framerate",str(cadence),"-i",raw,"-c:v","rawvideo","-threads","1",root/f"{tag}-{which}.mov"])
        audio=root/f"{tag}.wav"
        tool(["ffmpeg","-v","error","-f","lavfi","-i","sine=frequency=311:sample_rate=48000:duration=1",
              "-c:a","pcm_s16le",audio])
        def clip(name,asset,start,end,at,kind="video"):
            return dict(id=name,asset=asset,track="sound" if kind=="audio" else "video",stream=0,at=q(at),
                        range=dict(unit="time",start=q(start),end=q(end)),fade_in=q(0),fade_out=q(0),
                        transform=None if kind=="audio" else dict(fit="fit",rotation=0,crop=None))
        doc=dict(format="freej-edit",version=2,id="project",revision=1,
                 assets=[dict(id="a",path=f"{tag}-0.mov"),dict(id="b",path=f"{tag}-1.mov"),dict(id="pcm",path=audio.name)],
                 tracks=[dict(id="video",kind="video"),dict(id="sound",kind="audio")],
                 clips=[clip("out","a",2*tick,12*tick,0),clip("in","b",6*tick,16*tick,10*tick),
                        clip("audio","pcm",0,20*tick,0,"audio")],canvas=dict(width=width,height=height),
                 cadence=q(cadence),audio=dict(sample_rate=48000,channels=1))
        transition=dict(id="join",outgoing="out",incoming="in",inputs=["out","in"],plugin="builtin:sleid0r_wipe-left",
                        parameters={},progress=dict(parameter="p1",**{"from":0,"to":1}),overlap=q(4*tick),easing="linear")
        path=root/f"{tag}.json"
        def save():path.write_text(json.dumps(doc))
        doc["clips"][2]["fade_in"]=q(2*tick);doc["clips"][2]["fade_out"]=q(3*tick)
        save();baseline=call("audio-tap",path,"--frame",10,"--tap","master")
        baseline_output=root/f"{tag}-baseline.mkv";call("render",path,"-o",baseline_output)
        def pcm(output):return tool(["ffmpeg","-v","error","-i",output,"-map","0:a","-f","f32le","-"]).stdout
        baseline_pcm=pcm(baseline_output)
        for reversed_inputs in (False,True):
            doc["transitions"]=[copy.deepcopy(transition)]
            if reversed_inputs:doc["transitions"][0]["inputs"].reverse()
            save();validated=call("validate",path)
            assert validated["project"]==doc
            m,=validated["resolved"]["mixers"];assert (m["first_frame"],m["last_frame"])==(8,11)
            output=root/f"{tag}-{reversed_inputs}.mkv";rendered=call("render",path,"-o",output)
            assert rendered["frames"]==20
            assert pcm(output)==baseline_pcm,"video transition changed exported audio fades/PCM"
            rgb=tool(["ffmpeg","-v","error","-i",output,"-pix_fmt","rgb24","-fps_mode","passthrough","-f","rawvideo","-"]).stdout
            size=width*height*3
            for frame in (7,8,9,10,11,12):
                if 8<=frame<=11:
                    a,b=shot(0,2+frame),shot(1,6+frame-10)
                    if reversed_inputs:a,b=b,a
                    expected=wipe(a,b,(frame-8)/3)
                else:expected=shot(0,2+frame) if frame<10 else shot(1,6+frame-10)
                actual=rgb[frame*size:(frame+1)*size]
                assert actual==expected,(cadence,reversed_inputs,frame,max(abs(a-b) for a,b in zip(actual,expected)))
                swatch=root/f"{tag}-{reversed_inputs}-{frame}"
                snap=call("swatch",path,"--frame",frame,"-o",swatch)
                pixels=tool(["ffmpeg","-v","error","-i",swatch/"after.bmp","-pix_fmt","rgb24","-f","rawvideo","-"]).stdout
                assert pixels==actual,(cadence,reversed_inputs,frame,"random access differs")
                if 8<=frame<=11:assert snap["explain"]["mixers"][0]["progress_value"]==(frame-8)/3
                observations.append(dict(cadence=str(cadence),reversed_inputs=reversed_inputs,frame=frame,max_error=0))
            assert call("audio-tap",path,"--frame",10,"--tap","master")==baseline
            if not reversed_inputs:
                audition=root/f"{tag}-audition"
                preview=call("preview",path,"--around","in","--context-frames",4,"-o",audition)
                span=preview["media"]
                preview_rgb=tool(["ffmpeg","-v","error","-i",audition/"preview.mkv","-pix_fmt","rgb24",
                                  "-fps_mode","passthrough","-f","rawvideo","-"]).stdout
                assert preview_rgb==rgb[span["first_frame"]*size:span["end_frame"]*size]
        doc["transitions"]=[copy.deepcopy(transition)];doc["transitions"][0]["overlap"]=q(tick);save()
        assert call("explain",path,"--frame",10)["mixers"][0]["progress_value"]==1
        output=root/f"{tag}-one-frame.mkv";call("render",path,"-o",output)
        rgb=tool(["ffmpeg","-v","error","-i",output,"-pix_fmt","rgb24","-f","rawvideo","-"]).stdout
        assert rgb[10*size:11*size]==shot(1,6)
        doc["transitions"]=[copy.deepcopy(transition)];doc["transitions"][0]["easing"]="ease-in-out";save()
        assert abs(call("explain",path,"--frame",9)["mixers"][0]["progress_value"]-7/27)<1e-14
        doc["transitions"][0]["progress"].update({"from":.8,"to":.2});save()
        assert call("explain",path,"--frame",8)["mixers"][0]["progress_value"]==.8
        assert call("explain",path,"--frame",11)["mixers"][0]["progress_value"]==.2
        doc["transitions"][0]["progress"].update({"from":0,"to":1})
        valid=copy.deepcopy(doc)
        invalid=[]
        def reject(label,change):
            nonlocal doc
            doc=copy.deepcopy(valid);change(doc);save();answer=call("validate",path,error=True)
            assert answer["error"]["code"]=="invalid_request",answer
            invalid.append(dict(case=label,error=answer["error"]))
        reject("missing outgoing handle",lambda d:d["clips"][0]["range"].update(start=q(14*tick),end=q(24*tick)))
        reject("missing incoming handle",lambda d:d["clips"][1]["range"].update(start=q(0),end=q(10*tick)))
        reject("gap at cut",lambda d:d["clips"][1].update(at=q(11*tick)))
        reject("ambiguous join",lambda d:d["clips"].append(dict(copy.deepcopy(d["clips"][0]),id="extra")))
        reject("duplicate occurrence",lambda d:d["transitions"][0].update(inputs=["out","out"]))
        reject("invalid progress",lambda d:d["transitions"][0]["progress"].update(parameter="p2"))
        reject("progress outside domain",lambda d:d["transitions"][0]["progress"].update(to=2))
        reject("constant progress",lambda d:d["transitions"][0]["progress"].update(to=0))
        reject("double mapped progress",lambda d:d["transitions"][0]["parameters"].update(p1=control(.5)))
        reject("mixer3 missing third input",lambda d:d["transitions"][0].update(plugin="builtin:RGB"))
        doc=copy.deepcopy(valid)
        doc["clips"][0]["effects"]=[dict(id="outgoing-grade",plugin="builtin:invert0r",bypass=False,parameters={})]
        save();output=root/f"{tag}-graded-join.mkv";call("render",path,"-o",output)
        rgb=tool(["ffmpeg","-v","error","-i",output,"-pix_fmt","rgb24","-f","rawvideo","-"]).stdout
        for frame in (7,8,9,10,11,12):
            outgoing=bytes(255-v for v in shot(0,2+frame))
            if 8<=frame<=11:
                progress=(frame-8)/3;progress=progress*progress*(3-2*progress)
                expected=wipe(outgoing,shot(1,6+frame-10),progress)
            else:expected=outgoing if frame<10 else shot(1,6+frame-10)
            assert rgb[frame*size:(frame+1)*size]==expected,(cadence,frame,"clip filter upstream of mixer")
        graded_swatch=root/f"{tag}-graded-swatch";call("swatch",path,"--frame",9,"-o",graded_swatch)
        assert tool(["ffmpeg","-v","error","-i",graded_swatch/"after.bmp","-pix_fmt","rgb24","-f","rawvideo","-"]).stdout==rgb[9*size:10*size]
        assert pcm(output)==baseline_pcm
        doc=copy.deepcopy(valid);doc.pop("transitions");doc["clips"][1]["at"]=q(0)
        doc["clips"].append(clip("third","a",4*tick,14*tick,0))
        doc["composites"]=[dict(id="rgb",inputs=["out","in","third"],plugin="builtin:RGB",parameters={},at=q(0),duration=q(10*tick))]
        save();call("validate",path);output=root/f"{tag}-rgb.mkv";call("render",path,"-o",output)
        rgb=tool(["ffmpeg","-v","error","-i",output,"-pix_fmt","rgb24","-f","rawvideo","-"]).stdout
        for frame in (0,5,9):
            a,b,c=shot(0,2+frame),shot(1,6+frame),shot(0,4+frame)
            expected=b"".join(bytes((sum(a[i:i+3])//3,sum(b[i:i+3])//3,sum(c[i:i+3])//3)) for i in range(0,size,3))
            assert rgb[frame*size:(frame+1)*size]==expected,(cadence,frame,"three named inputs")
        doc=copy.deepcopy(valid)
        doc["tracks"].insert(0,dict(id="background",kind="video"))
        below=clip("below","b",4*tick,24*tick,0);below["track"]="background"
        doc["clips"].insert(0,below)
        for c in doc["clips"][1:3]:c["transform"]["controls"]=dict(opacity=control(.5),x=control(8))
        save();output=root/f"{tag}-alpha.mkv";call("render",path,"-o",output)
        rgb=tool(["ffmpeg","-v","error","-i",output,"-pix_fmt","rgb24","-f","rawvideo","-"]).stdout
        def shifted(picture):
            return b"".join(bytes(8*3)+picture[(y*width)*3:(y*width+24)*3] for y in range(height))
        for frame in (8,9,10,11):
            progress=(frame-8)/3;progress=progress*progress*(3-2*progress)
            upper=wipe(shifted(shot(0,2+frame)),shifted(shot(1,6+frame-10)),progress)
            lower=shot(1,4+frame);expected=bytearray()
            for i in range(size):
                alpha=0 if (i//3)%width<8 else 128
                expected.append((upper[i]*alpha+lower[i]*(255-alpha)+127)//255)
            assert rgb[frame*size:(frame+1)*size]==expected,(cadence,frame,"alpha above lower track")
        observations.append(dict(cadence=str(cadence),invalid=invalid,one_frame="incoming cut",mixer3="three named inputs",
                                 audio="unchanged including saved fades",pcm_sha256=hashlib.sha256(baseline_pcm).hexdigest()))
    (root/"evidence.json").write_text(json.dumps(observations,indent=2)+"\n")
    print("PASS shipped mixer join: 24 exact patterned frame/seek oracles, 12 graded-join frames, two cadences, reversed inputs; 20 rejections; audition, alpha/lower track, one-frame, easing, mixer3 and unchanged audio",flush=True)
    return True


def check(cli, work, existing):
    check_mixers(cli,work)
    if existing is None:
        fixture = work / "fixture"
        create(fixture, long_form=True)
    else:
        fixture = work / "fixture"
        fixture.mkdir()
        for asset in ("long.mkv","keynote.srt","portrait-layout","DejaVuSans.ttf"):
            (fixture / asset).symlink_to((existing / asset).resolve())
        finish_keynote(fixture, json.loads((existing / "long.json").read_text()))
    finished = json.loads((fixture / "finished.json").read_text())
    baseline = dict(finished)
    del baseline["picture_fade_out"]
    captures = {}
    observations = []
    with x11(work, os.environ.copy()) as name:
        display = xlib["Display"](name)
        try:
            for tag,doc in (("normal",baseline),("fade",finished)):
                path = fixture / f"{tag}.json"
                path.write_text(json.dumps(doc))
                captures[tag] = capture(cli,path,work,display,name)
        finally:
            display.x.XCloseDisplay(display.ptr)
    for layout in ("Landscape","Portrait"):
        for frame,gain in zip(FRAMES,WEIGHTS):
            pairs = []
            for tag,doc in (("normal",baseline),("fade",finished)):
                path = fixture / f"{tag}-{layout}.json"
                path.write_text(json.dumps(dict(doc,default_layout=layout)))
                rgb,report = inspect(cli,path,frame,work / f"swatch-{tag}-{layout}-{frame}")
                pairs.append(rgb)
                assert Fraction(report["time"]["num"],report["time"]["den"])==Fraction(frame,25)
                assert report["explain"]["output"]["frame_count"]==45065
                cue, = report["explain"]["subtitles"]
                assert cue["visible"] == (layout=="Portrait") and cue["cue"]["id"]=="srt-3"
                if tag == "fade":
                    weight = report["explain"]["picture_gain"]
                    assert Fraction(weight["num"],weight["den"])==gain
            original,actual = pairs
            assert actual == original.translate(table(gain)), (layout,frame)
            # Landscape has slide only. Portrait also has a pale rule in the
            # upper artwork and white glyphs in the lower caption region.
            if layout=="Portrait":
                pitch = 144*3
                assert max(original[72*pitch:75*pitch]) >= 170
                assert max(original[84*pitch:162*pitch]) > 200
                assert max(original[193*pitch:237*pitch]) == 255
            else:
                assert max(original) > 200
            normal_window = captures["normal"][frame,layout]
            locations = matching_pixels(original,normal_window,layout)
            expected = normal_window[0].translate(table(gain))
            observed = captures["fade"][frame,layout][0]
            assert len(expected)==len(observed)
            worst = max(abs(a-b) for a,b in zip(expected,observed))
            assert worst <= 2, (layout,frame,worst)
            observations.append(dict(layout=layout,frame=frame,time=str(Fraction(frame,25)),gain=str(gain),
                                     inspector_bytes=len(actual),inspector_max_error=0,window_max_error=worst,visible_layer_pixels=locations))
    def tap(tag):
        result = subprocess.run([cli,"edit","audio-tap",fixture/f"{tag}.json","--tap","master","--frame","45064","--json"],
                                check=True,capture_output=True,timeout=30)
        return json.loads(result.stdout)
    faded,normal = tap("fade"),tap("normal")
    assert faded==normal and faded["end_sample"]==86524800 and faded["first_sample"]==86522880
    p = subprocess.run([cli,"edit","explain",fixture/"fade.json","--frame","45065","--json"],capture_output=True)
    assert p.returncode==2 and json.loads(p.stdout)["error"]["field"]=="/frame"
    validation = subprocess.check_output([cli,"edit","validate",fixture/"fade.json","--json"])
    fade = json.loads(validation)["resolved"]["picture_fade_out"]
    assert fade=={"start":{"num":18021,"den":10},"end":{"num":9013,"den":5},"end_gain":{"num":0,"den":1}}
    result = dict(observations=observations,exclusive_end=str(Fraction(45065,25)),exclusive_end_gain=fade["end_gain"],
                  final_pcm_first=faded["first_sample"],final_pcm_end=faded["end_sample"],final_pcm_sha256=faded["pcm_f32le_sha256"])
    (work / "composite-fade.json").write_text(json.dumps(result,indent=2)+"\n")
    print(json.dumps(result))


if __name__ == "__main__":
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument("cli",type=Path)
    parser.add_argument("--fixture",type=Path)
    parser.add_argument("--output",type=Path)
    parser.add_argument("--mixers-only",action="store_true")
    args=parser.parse_args()
    if args.output:
        args.output.mkdir()
        if args.mixers_only:
            assert check_mixers(args.cli.resolve(),args.output.resolve()), "shipping BUNDLE mixer is required"
        else:check(args.cli.resolve(),args.output.resolve(),args.fixture)
    else:
        with tempfile.TemporaryDirectory() as directory:
            if args.mixers_only:assert check_mixers(args.cli.resolve(),Path(directory)), "shipping BUNDLE mixer is required"
            else:check(args.cli.resolve(),Path(directory),args.fixture)
