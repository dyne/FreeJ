"""Check the fade over the completed keynote raster in the inspector and live player."""
import argparse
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


def check(cli, work, existing):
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
    args=parser.parse_args()
    if args.output:
        args.output.mkdir()
        check(args.cli.resolve(),args.output.resolve(),args.fixture)
    else:
        with tempfile.TemporaryDirectory() as directory:
            check(args.cli.resolve(),Path(directory),args.fixture)
