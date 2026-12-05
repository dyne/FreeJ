#!/usr/bin/env python3
"""Exercise the installed interview recipe and independently compare media."""
from array import array
import copy
from fractions import Fraction
import hashlib
import json
import math
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys
import tempfile

sys.dont_write_bytecode = True
from test_probe import run


def fraction(value):
    return Fraction(value["num"], value["den"])


def main():
    build=Path(sys.argv[1]).resolve()
    profile=sys.argv[2]
    ffmpeg=shutil.which("ffmpeg")
    ffprobe=shutil.which("ffprobe")
    assert ffmpeg and ffprobe
    parent=build/"tests/edit-demo-evidence"
    parent.mkdir(exist_ok=True)
    evidence=Path(tempfile.mkdtemp(prefix="run-",dir=parent))
    print(f"Review evidence: {evidence}",flush=True)
    count=0

    def passed(name,details=""):
        nonlocal count
        count+=1
        print(f"PASS {name} {details}".rstrip(),flush=True)

    def decoded(path):
        args=[ffmpeg,"-v","error","-nostdin","-i",path]
        rgb=run([*args,"-map","0:v:0","-c:v","rawvideo","-pix_fmt","rgb24","-threads","1","-f","hash","-"]).stdout.decode().strip()
        pcm=run([*args,"-map","0:a:0","-c:a","pcm_f32le","-f","hash","-"]).stdout.decode().strip()
        assert rgb.startswith("SHA256=") and pcm.startswith("SHA256=")
        return {"rgb24":rgb.removeprefix("SHA256="),"pcm_f32le":pcm.removeprefix("SHA256=")}

    def pcm(path):
        return run([ffmpeg,"-v","error","-nostdin","-i",path,"-map","0:a:0","-c:a","pcm_f32le","-f","f32le","-"]).stdout

    def opening_roughness(data):
        # 20 ms of left-channel PCM. A sustained high-frequency onset has
        # much larger adjacent sample changes relative to its RMS level.
        samples=array("f",data[:960*8])
        if sys.byteorder!="little":
            samples.byteswap()
        left=samples[::2]
        assert len(left)==960
        signal=sum(value*value for value in left)/len(left)
        change=sum((b-a)**2 for a,b in zip(left,left[1:]))/(len(left)-1)
        return math.sqrt(change/signal)

    with tempfile.TemporaryDirectory(prefix="edit-demo-package-",dir=build/"tests") as scratch:
        scratch=Path(scratch)
        prefix=scratch/"installed"
        run(["cmake","--install",build,"--prefix",prefix])
        packaged=prefix/"share/doc/freej/editor/demo"
        recipe=packaged/"interview.py"
        alternate=scratch/"somewhere else"
        alternate.mkdir()
        env=dict(os.environ,PATH="/no-runtime-tools")
        runtime_path=str(prefix/"lib")+":"+env.get("LD_LIBRARY_PATH","")
        env["LD_LIBRARY_PATH"]=runtime_path
        for key in ("DISPLAY","WAYLAND_DISPLAY","PIPEWIRE_REMOTE","PULSE_SERVER","JACK_DEFAULT_SERVER"):
            env.pop(key,None)

        def recipe_run(name,cwd,*extra):
            output=evidence/name
            home=scratch/(name+"-home")
            home.mkdir()
            command=[sys.executable,str(recipe),"--output",str(output),*map(str,extra)]
            process=subprocess.run(command,cwd=cwd,env={**env,"HOME":str(home)},capture_output=True,timeout=420)
            (evidence/(name+"-stdout.txt")).write_bytes(process.stdout)
            (evidence/(name+"-stderr.txt")).write_bytes(process.stderr)
            assert process.returncode==0,(command,process.returncode,process.stderr.decode()[-2200:])
            return output,json.loads((output/"review.json").read_bytes())

        cache=evidence/"cache"
        cold,cold_report=recipe_run("cold",scratch,"--cache",cache)
        onsets=[]
        for index,exit_frame in enumerate((64,66),1):
            reference_pcm=pcm(cold/f"revision-{index}.mkv")
            for join,cut,context in (("exit",exit_frame,6),("return",136,10)):
                directory=cold/f"revision-{index}-{join}"
                info=json.loads((directory/"join.json").read_bytes())
                first,last=info["first_frame"],info["end_frame"]
                assert (first,last)==(cut-context,cut+context+1),(index,join,first,last)
                window=pcm(directory/"preview.mkv")
                assert window==reference_pcm[first*1920*8:last*1920*8],(index,join)
                if join=="exit":
                    old_start=(cut-10)*1920*8
                    old=opening_roughness(reference_pcm[old_start:])
                    corrected=opening_roughness(window)
                    assert old>0.65 and corrected<0.10,(index,old,corrected)
                    onsets.append((old,corrected))
        (evidence/"excerpt-opening.json").write_text(json.dumps({"metric":"20 ms left-channel RMS step / RMS signal",
             "revision_1_2":{"former":[a for a,_ in onsets],"current":[b for _,b in onsets]}},indent=2)+"\n")
        passed("quiet-exit-lead-in-and-exact-preview-pcm",
               ", ".join(f"{old:.3f} to {current:.3f}" for old,current in onsets))
        warm,warm_report=recipe_run("warm",alternate,"--cache",cache,
                                     "--interview",packaged/"interview.mov","--music",packaged/"river-bed.wav")
        clean,clean_report=recipe_run("clean",alternate,"--clean")
        assert cold_report["runtime"]["profile"]==profile
        assert len(cold_report["assets"])==3 and cold_report["assets"]==warm_report["assets"]==clean_report["assets"]
        for report in (cold_report,warm_report,clean_report):
            assert all(x["argv"][0]==str(prefix/"bin/freej") and x["exit"]==0 for x in report["commands"])
            assert {x["argv"][2] for x in report["commands"]} >= {"capabilities","patch","suggest-cuts","validate","render","verify","analyze"}
        passed("installed-headless-recipe-and-relocated-assets",f"profile {profile}, alternative cwd with spaces")

        one=json.loads((cold/"revision-1.json").read_bytes())
        two=json.loads((cold/"revision-2.json").read_bytes())
        expected=copy.deepcopy(one)
        expected["revision"]+=1
        outgoing=next(item for item in expected["clips"] if item["id"]=="outgoing")
        increase=fraction(next(item for item in two["clips"] if item["id"]=="outgoing")["range"]["end"])-fraction(outgoing["range"]["end"])
        assert increase==Fraction(2,25)
        outgoing["range"]["end"]=next(item for item in two["clips"] if item["id"]=="outgoing")["range"]["end"]
        expected["audio_reactions"][0]["gain"]=two["audio_reactions"][0]["gain"]
        assert expected==two and expected["audio_reactions"][0]["gain"]>one["audio_reactions"][0]["gain"]
        assert json.loads((cold/"decisions/revision-difference.json").read_bytes())["round_trip"]
        for index in (1,2):
            suggestion=json.loads((cold/f"decisions/revision-{index}-suggestion.json").read_bytes())["candidates"][0]
            assert any(item["signal"]=="quiet" for item in suggestion["evidence"])
            assert suggestion["scores"]["dialogue_transient"]==0
        passed("strict-two-field-revision-and-reversible-acoustic-gap")

        curve=[]
        for index in (1,2):
            resolved=json.loads((cold/f"decisions/revision-{index}-resolved.json").read_bytes())["resolved"]
            curve.append([point["value"] for point in resolved["audio_reactions"][0]["curve"]])
            assert resolved["picture_indexes"]=={"built":1,"reused":2},resolved["picture_indexes"]
        assert max(curve[1])>max(curve[0])>0.5
        assert curve[0][126:147]==curve[1][126:147]==[0.5]*21
        passed("bass-reactivity-and-shared-decoded-index",f"peak Brightness {max(curve[0]):.4f} to {max(curve[1]):.4f}; 1 video index built, 2 uses reused per load")

        def preview_events(report):
            return {item["job"]:item for item in report["cache"] if item["kind"]=="preview"}

        initial=preview_events(cold_report)
        assert [x["job"] for x in initial.values() if x["hit"]]==["revision-2-return"],initial
        assert initial["revision-1-return"]["key"]==initial["revision-2-return"]["key"]
        assert initial["revision-1-exit"]["key"]!=initial["revision-2-exit"]["key"]
        assert all(item["hit"] for item in warm_report["cache"]),warm_report["cache"]
        assert not any(item["hit"] for item in clean_report["cache"])
        assert sum(x["argv"][2]=="preview" for x in cold_report["commands"])==3
        assert sum(x["argv"][2]=="preview" for x in warm_report["commands"])==0
        assert sum(x["argv"][2]=="preview" for x in clean_report["commands"])==4
        assert cold_report["native_analysis_cache"]["hit"] and not clean_report["native_analysis_cache"]["hit"]
        passed("dependency-local-cache-invalidation", "cold 3 renders/1 reuse; warm 0 renders/4 reuse; clean 4 renders/0 reuse")

        comparisons={}
        for index in (1,2):
            name=f"revision-{index}"
            expected_media=decoded(cold/(name+".mkv"))
            assert decoded(warm/(name+".mkv"))==decoded(clean/(name+".mkv"))==expected_media
            comparisons[name]=expected_media
            for join in ("exit","return"):
                media=Path(f"{name}-{join}")/"preview.mkv"
                expected_clip=decoded(cold/media)
                assert decoded(warm/media)==decoded(clean/media)==expected_clip
                comparisons[str(media)]=expected_clip
        assert comparisons["revision-1-return/preview.mkv"]==comparisons["revision-2-return/preview.mkv"]
        assert comparisons["revision-1-exit/preview.mkv"]!=comparisons["revision-2-exit/preview.mkv"]
        assert comparisons["revision-1"]["pcm_f32le"]==comparisons["revision-2"]["pcm_f32le"]
        (evidence/"independent-decoded-identities.json").write_text(json.dumps(comparisons,indent=2)+"\n")
        passed("independent-decoded-reference-and-preview-parity","both revisions and all four A/V windows")

        for delivery in cold_report["deliveries"]:
            artifact=cold/delivery["delivery"]
            streams=json.loads(run([ffprobe,"-v","error","-show_entries","stream=codec_name,width,height,sample_rate,channels",
                                    "-of","json",artifact]).stdout)["streams"]
            assert artifact.is_file() and delivery["sha256"]==hashlib.sha256(artifact.read_bytes()).hexdigest()
            assert tuple(st["codec_name"] for st in streams)==(("vp9","opus") if profile=="compatibility" else ("ffv1","pcm_f32le"))
            assert (streams[0]["width"],streams[0]["height"])==(640,360)
            assert delivery["qa"]["video"]["decoded_frames"]==225 and delivery["qa"]["audio"]["decoded_samples"]==432000
            assert delivery["qa"]["audio"]["stream"]["channels"]==2
            assert delivery["qa"]["ok"]
            if profile=="compatibility":
                independent=run([ffmpeg,"-v","info","-nostdin","-i",artifact,"-vn","-af","ebur128=peak=true","-f","null","-"]).stderr.decode()
                integrated=float(re.findall(r"^\s*I:\s*([\-\d.]+) LUFS",independent,re.M)[-1])
                peak=float(re.findall(r"^\s*Peak:\s*([\-\d.]+) dBFS",independent,re.M)[-1])
                assert -18<=integrated<=-14 and peak<=-1,(integrated,peak)
                (evidence/(artifact.stem+"-independent-meter.txt")).write_text(independent)
        assert (cold/"contact-sheet.html").read_text().count("A/V window")==4

        # A normal-size title and previews of both joins are kept for inspection.
        original=cold/cold_report["deliveries"][0]["delivery"]
        run([ffmpeg,"-nostdin","-v","error","-ss","1","-i",original,"-frames:v","1",evidence/"title-640x360.png"])
        for name,path in (("exit",cold/"revision-1-exit/preview.mkv"),("return",cold/"revision-1-return/preview.mkv")):
            run([ffmpeg,"-nostdin","-v","error","-i",path,"-map","0:a:0","-c:a","pcm_s16le",evidence/(name+".wav")])
        passed("installed-dual-delivery-with-independent-qa-and-inspection-artifacts")
        print(f"timing first cut preview cold {cold_report['timing']['first_preview_wall_seconds']:.3f}s, "
              f"warm {warm_report['timing']['first_preview_wall_seconds']:.3f}s",flush=True)
        print(f"{count} executed, 0 failed, 0 skipped",flush=True)


if __name__=="__main__":
    main()
