"""Shared cue checks reached through reference export and identity fixtures."""
import copy
import hashlib
import json
import os
from pathlib import Path
import subprocess
from geometry_fixture import create, without_cue, save, ORDER
from test_probe import run


def command(cli, root, *args, error=False):
    result=subprocess.run([cli,"edit",*map(str,args),"--json"],cwd=root,
                          env=dict(os.environ,PATH="/no-runtime-tools"),capture_output=True,timeout=40)
    report=json.loads(result.stdout)
    assert (result.returncode!=0) if error else (result.returncode==0 and report["ok"]), (report,result.stderr)
    return report


def check_reference_cues(cli, root, driver, script_test):
    root=root/"geometry-cues"
    project,doc,base,source=create(cli,root)
    plain=without_cue(project,doc)
    baseline=root/"plain.mkv"
    command(cli,root,"render",plain,"-o",baseline)
    pcm=lambda path: run(["ffmpeg","-v","error","-i",path,"-map","0:a:0","-f","f32le","-"]).stdout
    audio=pcm(baseline)
    expected={}
    packed=int.from_bytes(base[:3]+b"\xff","big")
    # Independent live host oracle: constant paper underlay, existing seeded
    # path evaluator, no cue reader, no sequence composition.
    for frame in [0,22,50,68]:
        script=root/f"live-{frame}.js"
        text=source.replace("const scoreFrames = 80;",f"const scoreFrames = {frame+1};")
        for color in ["0xe8dbc4ff","0xc3cbc0ff","0xd4d8c6ff"]:
            text=text.replace(color,hex(packed))
        script.write_text(text)
        pixels=root/f"live-{frame}.bgra"
        subprocess.run([script_test,"sample-frame",script,pixels],cwd=root,
                       env=dict(os.environ,SDL_VIDEODRIVER="dummy"),check=True,timeout=30)
        data=pixels.read_bytes()
        rgb=bytearray()
        for i in range(0,len(data),4): rgb.extend(data[i:i+3][::-1])
        expected[frame+1]=bytes(rgb)
    assert expected[1]==base
    manifests=[]
    for layout,width,height in [("Landscape",320,180),("Portrait",180,320)]:
        doc["default_layout"]=layout
        save(project,doc)
        observed=root/layout
        observed.mkdir()
        subprocess.run([driver,project,layout,observed],input=" ".join(map(str,ORDER)),
                       text=True,check=True,timeout=30)
        output=root/(layout+".mkv")
        command(cli,root,"render",project,"-o",output)
        report=command(cli,root,"verify",project,output,"--target","technical")
        assert report["identity"]["geometry_cues"]["fingerprint"]==doc["geometry_cues"][0]["sha256"]
        decoded=run(["ffmpeg","-v","error","-i",output,"-map","0:v:0","-pix_fmt","rgb24","-f","rawvideo","-"]).stdout
        assert pcm(output)==audio
        def oracle(frame):
            rgb=expected[frame]
            if layout=="Landscape": return rgb
            # Contain 320x180 in 180x320: 180x101, centered at (0,109).
            result=bytearray(base[:3]*(width*height))
            for y in range(101):
                sy=(2*y+1)*180//202
                for x in range(180):
                    sx=(2*x+1)*320//360
                    a=((y+109)*width+x)*3; b=(sy*320+sx)*3
                    result[a:a+3]=rgb[b:b+3]
            return bytes(result)
        for n,frame in enumerate(ORDER):
            current=(observed/f"{n}.rgb").read_bytes()
            assert current==oracle(frame), (layout,frame,"live/source mismatch")
            assert decoded[frame*width*height*3:(frame+1)*width*height*3]==current, (layout,frame,"FFV1 mismatch")
        preview=root/(layout+"-preview.mkv")
        command(cli,root,"preview",project,"-o",preview)
        assert pcm(preview)==audio
        preview_rgb=run(["ffmpeg","-v","error","-i",preview,"-map","0:v:0","-pix_fmt","rgb24","-f","rawvideo","-"]).stdout
        assert preview_rgb==decoded
        manifests.append(dict(layout=layout,rgb_sha256=hashlib.sha256(decoded).hexdigest(),pcm_sha256=hashlib.sha256(audio).hexdigest(),order=ORDER))
    bundle=root/"cut-preview"
    preview=command(cli,root,"preview",project,"--around-end","video-clip","--context-frames",1,"-o",bundle)
    assert preview["geometry_cues"][0]["sha256"]==doc["geometry_cues"][0]["sha256"]
    # Different sequence cadence, nonzero cue in-frame and an offset start:
    # each cue picture holds for two sequence ticks, with exact end exclusion.
    mapped=copy.deepcopy(doc); mapped["default_layout"]="Landscape"; mapped["cadence"]=dict(num=48,den=1)
    mapped["geometry_cues"][0].update(at=dict(num=1,den=48),range=dict(start=22,end=24))
    save(project,mapped)
    mapped_dir=root/"mapped"; mapped_dir.mkdir()
    subprocess.run([driver,project,"Landscape",mapped_dir],input="0 1 2 3 4 5 1",text=True,check=True,timeout=30)
    images=[(mapped_dir/f"{n}.rgb").read_bytes() for n in range(7)]
    assert images[0]==images[5]==base and images[1]==images[2]==images[6]==expected[23]
    assert images[3]==images[4] and images[3]!=images[1]
    assert command(cli,root,"explain",project,"--frame",1)["geometry_cues"][0]["frame"]==22
    assert command(cli,root,"explain",project,"--frame",5)["geometry_cues"]==[]
    save(project,doc)
    # A revised cue must invalidate the old delivery even with unchanged media.
    original=(root/"fingerprint.json").read_bytes()
    revised=json.loads(original)
    for frame in revised["frames"]:
        for c in frame["layers"][1]:
            if c[0]=="stroke": c[-1]=0x00ff00ff
    save(root/"fingerprint.json",revised)
    command(cli,root,"validate",project,error=True) # old pin rejects changed bytes
    doc["geometry_cues"][0]["sha256"]=hashlib.sha256((root/"fingerprint.json").read_bytes()).hexdigest()
    save(project,doc)
    result=command(cli,root,"verify",project,root/"Portrait.mkv",error=True)
    assert result["error"]["field"]=="/output/project_identity",result
    for edit in [lambda c:c.update(path="../fingerprint.json"), lambda c:c.update(layers=[1,1]),
                 lambda c:c.update(range=dict(start=79,end=81)),lambda c:c.update(fit="stretch")]:
        bad=copy.deepcopy(doc); edit(bad["geometry_cues"][0]); save(project,bad)
        command(cli,root,"validate",project,error=True)
    (root/"fingerprint.json").write_bytes(original)
    doc["geometry_cues"][0]["sha256"]=hashlib.sha256(original).hexdigest()
    save(project,doc)
    rejected=command(cli,root,"render",project,"-o",root/"fingerprint.json",error=True)
    assert rejected["error"]["field"]=="/output" and (root/"fingerprint.json").read_bytes()==original
    (root/"observations.json").write_text(json.dumps(manifests,indent=2)+"\n")
    # Analytical oracle, independent of both native paths: straight-alpha clear,
    # a five-pixel horizontal stroke, then one filled tip on a higher layer.
    simple=dict(format="freej-geometry-cue",version=1,canvas=dict(width=8,height=8),
                alpha="straight-rgba8",cadence=dict(num=24,den=1),seed=0,
                paths=[[["M",1,2],["L",5,2]]],layers=["stroke","tip"],
                frames=[dict(controls={},layers=[[["clear",0xff000080],["stroke",0,1,0,0,0x00ff00ff]],
                                                 [["clear",0],["circle_fill",3,2,0,0x0000ffff]]])])
    simple_path=root/"simple.json"; save(simple_path,simple)
    analytic=copy.deepcopy(doc); analytic["default_layout"]="Landscape"
    analytic["geometry_cues"][0].update(path=simple_path.name,sha256=hashlib.sha256(simple_path.read_bytes()).hexdigest(),
                                        at=dict(num=0,den=1),range=dict(start=0,end=1),layers=[0,1])
    save(project,analytic)
    folder=root/"analytic"; folder.mkdir()
    subprocess.run([driver,project,"Landscape",folder],input="0 1 0",text=True,check=True,timeout=30)
    image=bytearray(base)
    mixed=bytes((r*128+b*127+127)//255 for r,b in zip((255,0,0),base[:3]))
    for y in range(180):
        sy=(2*y+1)*8//360
        for x in range(180):
            sx=(2*x+1)*8//360
            color=b"\x00\x00\xff" if (sx,sy)==(3,2) else b"\x00\xff\x00" if sy==2 and 1<=sx<=5 else mixed
            at=(y*320+x+70)*3; image[at:at+3]=color
    assert (folder/"0.rgb").read_bytes()==bytes(image)
    assert (folder/"1.rgb").read_bytes()==base
    assert (folder/"2.rgb").read_bytes()==bytes(image)
    print("PASS independent alpha/layer-order/line/tip/contain oracle and half-open cue timing")
    print("PASS geometry cue live/source/FFV1/preview parity, both layouts, backward/repeated seeks, pinned identity and unchanged PCM")


def check_cue_identity(driver, root, watch):
    cli=driver.parent.parent/"src/freej"
    project,doc,_,_=create(cli,root/"geometry-cues")
    path=project.parent/"fingerprint.json"
    with watch(driver,project,frame=23) as display:
        first=display("Landscape")
        assert "identity" in first,first
        assert display("Landscape")["identity"]==first["identity"]
        revised=json.loads(path.read_bytes())
        for frame in revised["frames"]:
            for c in frame["layers"][1]:
                if c[0]=="stroke": c[-1]=0x00ff00ff
        save(path,revised)
        assert display("Landscape")["code"]=="changed_review_input"
        doc["geometry_cues"][0]["sha256"]=hashlib.sha256(path.read_bytes()).hexdigest()
        doc["revision"]+=1; save(project,doc)
        with watch(driver,project,frame=23) as fresh:
            second=fresh("Landscape")
            assert second["identity"]!=first["identity"] and second["picture"]!=first["picture"]
            assert second["pcm"]==first["pcm"]
    print("PASS watched geometry cue identity binds consumed bytes and changes on revised cue; PCM unchanged")
